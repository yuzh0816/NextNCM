// NextNCM launcher & DLL injector for the Microsoft Store (MSIX) NCM client.
//
// Validated against NetEase Cloud Music 3.1.23.204814 (MSIX x64, CEF
// 91.0.4472.169 / Chromium 91) on Windows 11. The 3.1.x Store packaging is
// stable, so the same code applies to newer 3.1.x builds.
//
// The current NetEase Cloud Music client ships as an MSIX full-trust package
// under C:\Program Files\WindowsApps. That directory is read-only for the
// user, so the historic BetterNCM trick of dropping a proxy msimg32.dll into
// the app folder no longer works (the running client resolves MSIMG32.dll
// from C:\Windows\System32 instead). This launcher activates the package
// through the app model (IApplicationActivationManager) and injects into the
// resulting processes while they are still starting up.
//
// Two injection modes are supported:
//
//   bootstrap mode (`--bootstrap <BnBootstrap.dll>`) 鈥?recommended
//     Every client process gets BnBootstrap.dll, which is tiny and only
//     rewrites the client's own import of cef_execute_process. The payload
//     (BetterNCMII.dll) is then loaded from that thunk, on the process main
//     thread, right before CEF starts. This is the closest reproduction of
//     the old msimg32 timing that can be achieved from outside an MSIX
//     package, and it keeps running payload code out of DllMain.
//
//   direct mode (`--injectee <payload.dll>`)
//     Loads the payload itself through the main-thread hijack. Kept for
//     simple injectees (e.g. chromatic-injectee.dll) that do not need to run
//     before CEF initializes.
//
// Injection runs DllMain on the target's own first thread (SuspendThread,
// rewrite RIP to a small stub that calls LoadLibraryW, restore the saved
// CONTEXT). Payloads that make CEF/V8 calls from DllMain (BetterNCM) trigger
// a fail-fast when they run on a CreateRemoteThread helper thread instead, so
// the main-thread path is the default; a remote thread is only used when the
// main thread is already suspended by its parent, and for the bootstrap DLL
// (which does nothing but patch an import slot).
//
// Expected layout next to this executable:
//   nextncm-launcher.exe
//   BnBootstrap.dll         (bootstrap mode)
//   BetterNCMII.dll         (payload, loaded by the bootstrap)
//
// Usage:
//   nextncm-launcher --bootstrap BnBootstrap.dll
//   nextncm-launcher --attach --bootstrap BnBootstrap.dll
//   nextncm-launcher --status        # what is injected right now
//   nextncm-launcher --detect        # print the detected client path
//
// The bootstrap is injected into the browser (main) process and every
// renderer child. The GPU/utility processes are skipped: they host no web
// content and a renderer-side payload there only adds crash surface.
// Renderers must be injected the moment they are created (before CEF calls
// cef_execute_process), which is why the launcher watches for new processes by
// default.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <objbase.h>
#include <shobjidl.h>

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr wchar_t kClientExe[] = L"cloudmusic.exe";

// 鈹€鈹€鈹€ small utilities 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€

fs::path launcher_dir() {
  wchar_t buf[MAX_PATH];
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    return fs::current_path();
  }
  return fs::path(buf).parent_path();
}

std::wstring env_path(const wchar_t *name) {
  DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
  if (n == 0) {
    return {};
  }
  std::wstring value(n, L'\0');
  DWORD got = GetEnvironmentVariableW(name, value.data(), n);
  value.resize(got);
  return value;
}

bool is_real_client(const fs::path &exe) {
  std::error_code ec;
  auto size = fs::file_size(exe, ec);
  // The Store package's cloudmusic.exe is ~2.6 MB; reject tiny stubs/launchers.
  return !ec && size > 1'000'000;
}

// 鈹€鈹€鈹€ client discovery 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€

// Parses "3.1.23.0" out of a package dir like
// "1F8B0F94.122165AE053F_3.1.23.0_x64__j2p0p5q0044a6".
std::vector<int> parse_package_version(const std::wstring &name) {
  std::vector<int> parts;
  size_t us1 = name.find(L'_');
  if (us1 == std::wstring::npos) {
    return parts;
  }
  size_t us2 = name.find(L'_', us1 + 1);
  if (us2 == std::wstring::npos) {
    return parts;
  }
  std::wstring ver = name.substr(us1 + 1, us2 - us1 - 1);
  size_t start = 0;
  while (start <= ver.size()) {
    size_t dot = ver.find(L'.', start);
    std::wstring piece = ver.substr(start, dot - start);
    if (piece.empty()) {
      break;
    }
    // A package name is not guaranteed to be numeric; stoi throws on anything
    // else and an exception here would abort the whole launcher.
    try {
      parts.push_back(std::stoi(piece));
    } catch (const std::exception &) {
      break;
    }
    if (dot == std::wstring::npos) {
      break;
    }
    start = dot + 1;
  }
  return parts;
}

fs::path find_msix_ncm() {
  fs::path best;
  std::vector<int> best_ver;

  // The WindowsApps directory itself is not enumerable by the user, but the
  // per-user package repository is. Each package key carries a
  // PackageRootFolder value pointing at the (read-only) install directory.
  const wchar_t *repo = L"Software\\Classes\\Local Settings\\Software\\"
                        L"Microsoft\\Windows\\CurrentVersion\\AppModel\\"
                        L"Repository\\Packages";
  HKEY repo_key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, repo, 0, KEY_READ, &repo_key) !=
      ERROR_SUCCESS) {
    return best;
  }

  wchar_t name[512];
  for (DWORD index = 0;; ++index) {
    DWORD name_len = sizeof(name) / sizeof(name[0]);
    LONG r = RegEnumKeyExW(repo_key, index, name, &name_len, nullptr, nullptr,
                           nullptr, nullptr);
    if (r == ERROR_NO_MORE_ITEMS) {
      break;
    }
    if (r != ERROR_SUCCESS) {
      continue;
    }

    HKEY pkg_key = nullptr;
    if (RegOpenKeyExW(repo_key, name, 0, KEY_READ, &pkg_key) != ERROR_SUCCESS) {
      continue;
    }
    wchar_t root[1024];
    DWORD type = 0;
    DWORD size = sizeof(root);
    LONG vr = RegQueryValueExW(pkg_key, L"PackageRootFolder", nullptr, &type,
                               reinterpret_cast<BYTE *>(root), &size);
    RegCloseKey(pkg_key);
    if (vr != ERROR_SUCCESS || type != REG_SZ || size == 0) {
      continue;
    }
    root[(sizeof(root) / sizeof(root[0])) - 1] = L'\0';

    fs::path exe = fs::path(root) / L"VFS" / L"ProgramFilesX86" / L"Netease" /
                   L"CloudMusic" / kClientExe;
    if (!is_real_client(exe)) {
      continue;
    }
    std::vector<int> ver = parse_package_version(name);
    if (best.empty() || ver > best_ver) {
      best = exe;
      best_ver = ver;
    }
  }
  RegCloseKey(repo_key);
  return best;
}

fs::path find_classic_ncm() {
  for (const wchar_t *var : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
    std::wstring base = env_path(var);
    if (base.empty()) {
      continue;
    }
    fs::path exe =
        fs::path(base) / L"NetEase" / L"CloudMusic" / kClientExe;
    if (is_real_client(exe)) {
      return exe;
    }
  }
  return {};
}

fs::path find_ncm() {
  if (auto p = find_msix_ncm(); !p.empty()) {
    return p;
  }
  return find_classic_ncm();
}

// 鈹€鈹€鈹€ process enumeration 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€

std::vector<DWORD> find_pids(const wchar_t *exe_name) {
  std::vector<DWORD> pids;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
      do {
        if (_wcsicmp(pe.szExeFile, exe_name) == 0) {
          pids.push_back(pe.th32ProcessID);
        }
      } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
  }
  if (!pids.empty()) {
    return pids;
  }

  // Some hardened Windows configurations return an empty process snapshot to
  // Toolhelp while EnumProcesses still works. Keep the launcher usable there.
  std::vector<DWORD> ids(4096);
  DWORD needed = 0;
  if (!EnumProcesses(ids.data(), static_cast<DWORD>(ids.size() * sizeof(DWORD)),
                     &needed)) {
    return pids;
  }
  const size_t count = needed / sizeof(DWORD);
  for (size_t i = 0; i < count && i < ids.size(); ++i) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ids[i]);
    if (!process) {
      continue;
    }
    wchar_t path[32768];
    DWORD length = 32768;
    if (QueryFullProcessImageNameW(process, 0, path, &length)) {
      std::wstring name(path, length);
      const size_t slash = name.find_last_of(L"\\/");
      if (slash != std::wstring::npos) {
        name.erase(0, slash + 1);
      }
      if (_wcsicmp(name.c_str(), exe_name) == 0) {
        pids.push_back(ids[i]);
      }
    }
    CloseHandle(process);
  }
  return pids;
}

// 鈹€鈹€鈹€ process classification 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€

// The renderer-side hooks of the CEF payload (and the legacy BetterNCM native
// module) have to be installed before CEF calls cef_initialize in that child.
// They are useless in the GPU/utility children, so those are left alone.
enum class ProcessKind { Unknown, Browser, Renderer, Gpu, Utility, Other };

struct ProcessCommandLine {
  USHORT Length;
  USHORT MaximumLength;
  PWSTR Buffer;
};

ProcessKind classify_command_line(const std::wstring &cmd) {
  auto has = [&](const wchar_t *needle) {
    return cmd.find(needle) != std::wstring::npos;
  };
  if (cmd.empty()) {
    return ProcessKind::Unknown;
  }
  if (has(L"--type=renderer")) {
    return ProcessKind::Renderer;
  }
  if (has(L"--type=gpu-process")) {
    return ProcessKind::Gpu;
  }
  if (has(L"--type=utility")) {
    return ProcessKind::Utility;
  }
  if (has(L"--type=")) {
    return ProcessKind::Other;
  }
  return ProcessKind::Browser;
}

std::wstring process_command_line(DWORD pid) {
  using NtQueryInformationProcessFn = LONG(NTAPI *)(HANDLE, ULONG, PVOID, ULONG,
                                                   PULONG);
  static auto query =
      reinterpret_cast<NtQueryInformationProcessFn>(GetProcAddress(
          GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
  if (!query) {
    return {};
  }
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) {
    return {};
  }
  // ProcessCommandLineInformation = 60: a UNICODE_STRING header followed by
  // the command line itself. `Buffer` in that header is an address in the
  // *target* process, so the string has to be read from right behind the header
  // in our own copy - dereferencing the pointer took the launcher down.
  std::vector<BYTE> buffer(0x8000);
  ULONG needed = 0;
  LONG status =
      query(proc, 60, buffer.data(), static_cast<ULONG>(buffer.size()), &needed);
  if (status < 0 && needed > buffer.size()) {
    buffer.resize(needed);
    status = query(proc, 60, buffer.data(),
                   static_cast<ULONG>(buffer.size()), &needed);
  }
  CloseHandle(proc);
  if (status < 0) {
    return {};
  }
  auto *header = reinterpret_cast<ProcessCommandLine *>(buffer.data());
  if (!header->Buffer || header->Length == 0 ||
      header->Length > buffer.size() - sizeof(ProcessCommandLine)) {
    return {};
  }
  return std::wstring(
      reinterpret_cast<const wchar_t *>(buffer.data() + sizeof(ProcessCommandLine)),
      header->Length / sizeof(wchar_t));
}

const wchar_t *kind_name(ProcessKind kind) {
  switch (kind) {
  case ProcessKind::Browser:
    return L"browser";
  case ProcessKind::Renderer:
    return L"renderer";
  case ProcessKind::Gpu:
    return L"gpu";
  case ProcessKind::Utility:
    return L"utility";
  case ProcessKind::Other:
    return L"other";
  default:
    return L"unknown";
  }
}

// 鈹€鈹€鈹€ inspection 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€

// Module file names loaded in `pid` (lowercase basenames).
std::vector<std::wstring> process_modules(DWORD pid) {
  std::vector<std::wstring> names;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                         pid);
  if (snap == INVALID_HANDLE_VALUE) {
    return names;
  }
  MODULEENTRY32W entry;
  entry.dwSize = sizeof(entry);
  if (Module32FirstW(snap, &entry)) {
    do {
      std::wstring name = entry.szModule;
      std::transform(name.begin(), name.end(), name.begin(), towlower);
      names.push_back(name);
    } while (Module32NextW(snap, &entry));
  }
  CloseHandle(snap);
  return names;
}

bool has_module(const std::vector<std::wstring> &modules,
                const wchar_t *name) {
  std::wstring needle = name;
  std::transform(needle.begin(), needle.end(), needle.begin(), towlower);
  return std::find(modules.begin(), modules.end(), needle) != modules.end();
}

// Reports which client processes exist and whether the bootstrap and the
// payload are mapped into each of them. This is the acceptance check: it does
// not need screenshots, and it is the same information a user would gather by
// hand with a module viewer.
int print_status() {
  std::vector<DWORD> pids = find_pids(kClientExe);
  uint32_t injected = 0;
  uint32_t renderers = 0;
  std::printf("[nextncm] %zu client process(es)\n", pids.size());
  for (DWORD pid : pids) {
    const ProcessKind kind = classify_command_line(process_command_line(pid));
    const std::vector<std::wstring> modules = process_modules(pid);
    const bool bootstrap = has_module(modules, L"BnBootstrap.dll");
    const bool payload = has_module(modules, L"BetterNCMII.dll");
    std::printf("[nextncm] pid %-6lu %-9ls bootstrap=%-3ls payload=%-3ls\n", pid,
                kind_name(kind), bootstrap ? L"yes" : L"no",
                payload ? L"yes" : L"no");
    if (kind == ProcessKind::Renderer) {
      ++renderers;
    }
    if (bootstrap) {
      ++injected;
    }
  }
  if (pids.empty()) {
    std::printf("[nextncm] client is not running\n");
    return 1;
  }
  std::printf("[nextncm] %u/%zu process(es) have the bootstrap loaded\n", injected,
              pids.size());
  (void)renderers;
  return injected == 0 ? 1 : 0;
}

// 鈹€鈹€鈹€ injection 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€

// Pids whose main thread was left spinning inside the hijack stub after a
// timeout. Hijacking them again would capture the stub's context as their
// "original" state, so they must never be retried.
std::set<DWORD> g_hijack_stuck;

std::vector<DWORD> find_threads(DWORD pid) {
  std::vector<DWORD> tids;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap == INVALID_HANDLE_VALUE) {
    return tids;
  }
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  if (Thread32First(snap, &entry)) {
    do {
      if (entry.th32OwnerProcessID == pid) {
        tids.push_back(entry.th32ThreadID);
      }
    } while (Thread32Next(snap, &entry));
  }
  CloseHandle(snap);
  std::sort(tids.begin(), tids.end());
  return tids;
}

// x64 stub executed on the target's main thread. It calls LoadLibraryW, stores
// the HMODULE in a flag slot and then spins until the launcher restores the
// thread context. All registers it touches are restored wholesale from the
// saved CONTEXT, so the interrupted code resumes exactly where it stopped.
//
//   mov rbx, rsp
//   and rsp, -16
//   sub rsp, 0x20
//   mov rcx, <path>
//   mov rax, <LoadLibraryW>
//   call rax
//   mov rbx, rax
//   mov rax, <flag>
//   mov [rax], rbx
//   jmp $
const unsigned char kHijackStub[] = {
    0x48, 0x89, 0xE3,                   // mov rbx, rsp
    0x48, 0x83, 0xE4, 0xF0,             // and rsp, -16
    0x48, 0x83, 0xEC, 0x20,             // sub rsp, 0x20
    0x48, 0xB9, 0, 0, 0, 0, 0, 0, 0, 0, // mov rcx, path
    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, // mov rax, LoadLibraryW
    0xFF, 0xD0,                         // call rax
    0x48, 0x89, 0xC3,                   // mov rbx, rax
    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, // mov rax, flag
    0x48, 0x89, 0x18,                   // mov [rax], rbx
    0xEB, 0xFE                          // jmp $
};
constexpr size_t kStubPathOff = 13;
constexpr size_t kStubLoadOff = 23;
constexpr size_t kStubFlagOff = 38;

constexpr size_t kPageSize = 0x1000;
constexpr size_t kPathSlot = 0x100;
constexpr size_t kFlagSlot = 0xC00;

// Runs `dll`'s DllMain on the target's first (main) thread. Some payloads
// (BetterNCM) make CEF/V8 calls from DllMain that fail-fast unless they run on
// the process main thread; CreateRemoteThread is not good enough for those.
bool inject_dll_main_thread(DWORD pid, const fs::path &dll, std::wstring *err) {
  auto tids = find_threads(pid);
  if (tids.empty()) {
    if (err) {
      *err = L"no threads found";
    }
    return false;
  }

  HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                                PROCESS_VM_WRITE | PROCESS_VM_READ,
                            FALSE, pid);
  if (!proc) {
    if (err) {
      *err = L"OpenProcess failed (error " + std::to_wstring(GetLastError()) +
             L")";
    }
    return false;
  }

  HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                 THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION,
                             FALSE, tids.front());
  if (!thread) {
    if (err) {
      *err = L"OpenThread failed (error " + std::to_wstring(GetLastError()) +
             L")";
    }
    CloseHandle(proc);
    return false;
  }

  bool ok = false;
  DWORD prev = SuspendThread(thread);
  CONTEXT saved{};
  saved.ContextFlags = CONTEXT_FULL;
  if (prev == static_cast<DWORD>(-1)) {
    if (err) {
      *err = L"SuspendThread failed (error " +
             std::to_wstring(GetLastError()) + L")";
    }
  } else if (prev > 0) {
    // Someone else (usually the parent) holds the thread suspended. Resuming
    // it to run our stub would break their startup sequence; use the remote
    // thread instead and restore the suspend count.
    ResumeThread(thread);
    if (err) {
      *err = L"thread already suspended";
    }
  } else if (!GetThreadContext(thread, &saved)) {
    ResumeThread(thread);
    if (err) {
      *err = L"GetThreadContext failed (error " +
             std::to_wstring(GetLastError()) + L")";
    }
  } else {
    const std::wstring dll_w = dll.wstring();
    const SIZE_T path_bytes = (dll_w.size() + 1) * sizeof(wchar_t);
    auto load_library = reinterpret_cast<ULONG_PTR>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));

    void *remote = nullptr;
    if (path_bytes > kFlagSlot - kPathSlot) {
      if (err) {
        *err = L"dll path too long";
      }
    } else if (!load_library) {
      if (err) {
        *err = L"could not resolve LoadLibraryW";
      }
    } else {
      remote = VirtualAllocEx(proc, nullptr, kPageSize,
                              MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
      if (!remote && err) {
        *err = L"VirtualAllocEx failed (error " +
               std::to_wstring(GetLastError()) + L")";
      }
    }

    bool restored = false;
    bool thread_hijacked = false;
    if (remote) {
      std::vector<unsigned char> page(kPageSize, 0);
      std::memcpy(page.data(), kHijackStub, sizeof(kHijackStub));
      const ULONG_PTR base = reinterpret_cast<ULONG_PTR>(remote);
      const ULONG_PTR path_addr = base + kPathSlot;
      const ULONG_PTR flag_addr = base + kFlagSlot;
      std::memcpy(page.data() + kStubPathOff, &path_addr, sizeof(path_addr));
      std::memcpy(page.data() + kStubLoadOff, &load_library,
                  sizeof(load_library));
      std::memcpy(page.data() + kStubFlagOff, &flag_addr, sizeof(flag_addr));
      std::memcpy(page.data() + kPathSlot, dll_w.c_str(), path_bytes);
      const ULONG64 sentinel = ~0ull;
      std::memcpy(page.data() + kFlagSlot, &sentinel, sizeof(sentinel));

      if (!WriteProcessMemory(proc, remote, page.data(), page.size(),
                              nullptr)) {
        if (err) {
          *err = L"WriteProcessMemory failed (error " +
                 std::to_wstring(GetLastError()) + L")";
        }
        ResumeThread(thread);
      } else {
        CONTEXT hijacked = saved;
        hijacked.Rip = static_cast<DWORD64>(base);
        if (!SetThreadContext(thread, &hijacked)) {
          if (err) {
            *err = L"SetThreadContext failed (error " +
                   std::to_wstring(GetLastError()) + L")";
          }
          ResumeThread(thread);
        } else {
          thread_hijacked = true;
          ResumeThread(thread);

          // The stub spins until we take the thread back, so a timeout leaves
          // it hijacked. Never free its page in that case.
          ULONG64 result = sentinel;
          bool finished = false;
          DWORD deadline = GetTickCount() + 10000;
          while (static_cast<LONG>(deadline - GetTickCount()) > 0) {
            SIZE_T got = 0;
            if (!ReadProcessMemory(proc, reinterpret_cast<void *>(flag_addr),
                                   &result, sizeof(result), &got)) {
              if (err) {
                *err = L"process exited during hijack";
              }
              break;
            }
            if (got == sizeof(result) && result != sentinel) {
              finished = true;
              break;
            }
            Sleep(2);
          }

          if (finished) {
            SuspendThread(thread);
            restored = SetThreadContext(thread, &saved) != 0;
            ResumeThread(thread);
            if (!restored) {
              if (err) {
                *err = L"failed to restore main thread context";
              }
            } else if (result == 0) {
              if (err) {
                *err = L"LoadLibraryW returned null in target";
              }
            } else {
              ok = true;
            }
          } else {
            g_hijack_stuck.insert(pid);
            if (err) {
              *err = L"main-thread hijack timed out";
            }
          }
        }
      }

      if (remote && (!thread_hijacked || restored)) {
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
      }
    } else {
      ResumeThread(thread);
    }
  }

  CloseHandle(thread);
  CloseHandle(proc);
  return ok;
}

bool inject_dll_remote_thread(DWORD pid, const fs::path &dll,
                              std::wstring *err, DWORD timeout_ms = 15000) {
  HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                                PROCESS_VM_READ,
                            FALSE, pid);
  if (!proc) {
    if (err) {
      *err = L"OpenProcess failed (error " + std::to_wstring(GetLastError()) +
             L")";
    }
    return false;
  }

  const std::wstring dll_w = dll.wstring();
  const SIZE_T bytes = (dll_w.size() + 1) * sizeof(wchar_t);

  void *remote = VirtualAllocEx(proc, nullptr, bytes,
                                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!remote) {
    if (err) {
      *err = L"VirtualAllocEx failed (error " +
             std::to_wstring(GetLastError()) + L")";
    }
    CloseHandle(proc);
    return false;
  }

  bool ok = false;
  SIZE_T written = 0;
  if (!WriteProcessMemory(proc, remote, dll_w.c_str(), bytes, &written)) {
    if (err) {
      *err = L"WriteProcessMemory failed (error " +
             std::to_wstring(GetLastError()) + L")";
    }
  } else {
    auto load_library = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    if (!load_library) {
      if (err) {
        *err = L"could not resolve LoadLibraryW";
      }
    } else {
      HANDLE thread =
          CreateRemoteThread(proc, nullptr, 0, load_library, remote, 0, nullptr);
      if (!thread) {
        if (err) {
          *err = L"CreateRemoteThread failed (error " +
                 std::to_wstring(GetLastError()) + L")";
        }
      } else {
        WaitForSingleObject(thread, timeout_ms);
        DWORD code = 0;
        GetExitCodeThread(thread, &code);
        // LoadLibraryW returns the module base; STILL_ACTIVE means it hung.
        if (code == 0 || code == STILL_ACTIVE) {
          // A hung thread still owns the path buffer, so leaking it is the only
          // safe option.
          if (code == STILL_ACTIVE) {
            remote = nullptr;
          }
          if (err) {
            *err = L"remote LoadLibraryW failed (code " +
                   std::to_wstring(code) + L")";
          }
        } else {
          ok = true;
        }
        CloseHandle(thread);
      }
    }
  }

  if (remote) {
    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
  }
  CloseHandle(proc);
  return ok;
}

// Prefer running DllMain on the main thread; fall back to a remote thread only
// when the main thread is held suspended by its parent, since resuming it early
// would race Chromium's own startup handshake.
bool inject_dll(DWORD pid, const fs::path &dll, std::wstring *err) {
  if (g_hijack_stuck.count(pid)) {
    if (err) {
      *err = L"main thread stuck in an earlier hijack";
    }
    return false;
  }
  std::wstring hijack_err;
  if (inject_dll_main_thread(pid, dll, &hijack_err)) {
    return true;
  }
  if (hijack_err == L"thread already suspended") {
    return inject_dll_remote_thread(pid, dll, err);
  }
  if (err) {
    *err = hijack_err;
  }
  return false;
}

// Client processes may still be suspended or executing the loader when we
// first see them. The bootstrap DLL is happy on any thread, so a remote-thread
// load is both safer (no deadlock on the loader lock) and enough; the payload
// itself is later loaded from the main thread by the bootstrap.
bool inject_bootstrap(DWORD pid, const fs::path &dll, std::wstring *err) {
  return inject_dll_remote_thread(pid, dll, err, 5000);
}

// 鈹€鈹€鈹€ MSIX activation 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€

bool is_msix_path(const fs::path &exe) {
  for (const auto &part : exe) {
    if (_wcsicmp(part.wstring().c_str(), L"WindowsApps") == 0) {
      return true;
    }
  }
  return false;
}

// Full name is Name_Version_Arch_ResourceId_PublisherId, e.g.
// 1F8B0F94.122165AE053F_3.1.23.0_x64__j2p0p5q0044a6
std::wstring package_full_name_from_path(const fs::path &exe) {
  std::vector<std::wstring> parts;
  for (const auto &part : exe) {
    parts.push_back(part.wstring());
  }
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    if (_wcsicmp(parts[i].c_str(), L"WindowsApps") == 0) {
      return parts[i + 1];
    }
  }
  return {};
}

// PackageFamilyName = IdentityName_PublisherId; AUMID = Family!AppId.
std::wstring aumid_from_full_name(const std::wstring &full_name,
                                 const wchar_t *app_id) {
  size_t first = full_name.find(L'_');
  size_t last = full_name.rfind(L'_');
  if (first == std::wstring::npos || last == std::wstring::npos ||
      first == last) {
    return {};
  }
  std::wstring family =
      full_name.substr(0, first) + L"_" + full_name.substr(last + 1);
  return family + L"!" + app_id;
}

// Activate a packaged app by AUMID. Returns the new process id, or 0.
// Unlike CreateProcess on a WindowsApps exe (which fails with access denied),
// activation goes through the app model and runs with package identity.
DWORD activate_aumid(const std::wstring &aumid, const std::wstring &arguments,
                     std::wstring *err) {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const bool did_init = SUCCEEDED(hr);

  IApplicationActivationManager *manager = nullptr;
  hr = CoCreateInstance(CLSID_ApplicationActivationManager, nullptr,
                        CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&manager));
  if (FAILED(hr) || !manager) {
    if (err) {
      *err = L"CoCreateInstance(ApplicationActivationManager) failed";
    }
    if (did_init) {
      CoUninitialize();
    }
    return 0;
  }

  DWORD pid = 0;
  hr = manager->ActivateApplication(
      aumid.c_str(), arguments.empty() ? nullptr : arguments.c_str(), AO_NONE,
      &pid);
  manager->Release();
  if (did_init) {
    CoUninitialize();
  }
  if (FAILED(hr)) {
    if (err) {
      *err = L"ActivateApplication failed (hr=" + std::to_wstring(hr) + L")";
    }
    return 0;
  }
  return pid;
}

bool inject_with_retry(DWORD pid, const fs::path &dll, int attempts,
                       DWORD delay_ms, std::wstring *err) {
  for (int i = 0; i < attempts; ++i) {
    if (inject_dll(pid, dll, err)) {
      return true;
    }
    Sleep(delay_ms);
  }
  return false;
}

// Inject into the browser process and into every renderer child. With a
// bootstrap DLL every process gets the bootstrap through a remote thread; it
// then loads the payload itself from cef_execute_process, which runs on the
// process main thread at the only moment that makes the CEF hooks effective.
// Without one, the payload is injected directly (legacy path).
std::set<DWORD> run_follow(const std::set<DWORD> &already_done,
                           const fs::path &browser_injectee,
                           const fs::path &renderer_injectee,
                           bool use_bootstrap, bool skip_renderers,
                           int seconds) {
  std::set<DWORD> done = already_done;
  if (seconds <= 0) {
    return done;
  }
  std::set<DWORD> skipped;
  std::map<DWORD, int> failures;
  DWORD deadline = GetTickCount() + static_cast<DWORD>(seconds) * 1000;

  std::printf("[nextncm] watching client processes for %d s\n", seconds);
  while (static_cast<LONG>(deadline - GetTickCount()) > 0) {
    for (DWORD pid : find_pids(kClientExe)) {
      if (done.count(pid) || skipped.count(pid)) {
        continue;
      }
      ProcessKind kind = classify_command_line(process_command_line(pid));
      if (kind == ProcessKind::Unknown) {
        continue; // still starting up, retry on the next tick
      }
      if (kind != ProcessKind::Browser && kind != ProcessKind::Renderer) {
        skipped.insert(pid);
        std::printf("[nextncm] skipping %ls process %lu\n", kind_name(kind),
                    pid);
        continue;
      }
      if (kind == ProcessKind::Renderer && skip_renderers) {
        skipped.insert(pid);
        std::printf("[nextncm] skipping renderer process %lu (--browser-only)\n",
                    pid);
        continue;
      }
      const fs::path &dll = kind == ProcessKind::Renderer ? renderer_injectee
                                                          : browser_injectee;
      std::wstring err;
      const bool ok = use_bootstrap ? inject_bootstrap(pid, dll, &err)
                                    : inject_dll(pid, dll, &err);
      if (ok) {
        std::printf("[nextncm] injected %ls into %ls pid %lu\n",
                    use_bootstrap ? L"bootstrap" : L"payload", kind_name(kind),
                    pid);
        done.insert(pid);
        failures.erase(pid);
      } else {
        int attempt = ++failures[pid];
        if (attempt == 1 || attempt % 100 == 0) {
          std::printf("[nextncm] waiting to inject %ls pid %lu: %ls\n",
                      kind_name(kind), pid, err.c_str());
        }
      }
    }
    Sleep(10);
  }
  std::printf("[nextncm] stopped watching client processes\n");
  return done;
}

// 鈹€鈹€鈹€ launch 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€

struct Launched {
  PROCESS_INFORMATION pi{};
  bool ok = false;
};

Launched launch_suspended(const fs::path &exe, HANDLE std_handle,
                          std::wstring *err) {
  Launched result;

  STARTUPINFOW si;
  ZeroMemory(&si, sizeof(si));
  si.cb = sizeof(si);
  if (std_handle) {
    si.dwFlags |= STARTF_USESTDHANDLES;
    si.hStdOutput = std_handle;
    si.hStdError = std_handle;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  }

  std::wstring cmd = L"\"" + exe.wstring() + L"\"";
  DWORD flags = CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT;
  BOOL inherit = std_handle ? TRUE : FALSE;

  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, inherit, flags,
                      nullptr, exe.parent_path().c_str(), &si,
                      &result.pi)) {
    if (err) {
      *err = L"CreateProcessW failed (error " +
             std::to_wstring(GetLastError()) + L")";
    }
    return result;
  }
  result.ok = true;
  return result;
}

HANDLE open_log(const std::wstring &path) {
  if (path.empty()) {
    return nullptr;
  }
  SECURITY_ATTRIBUTES sa;
  sa.nLength = sizeof(sa);
  sa.lpSecurityDescriptor = nullptr;
  sa.bInheritHandle = TRUE;
  return CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, &sa,
                     CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void print_usage() {
  std::printf(
      "NextNCM launcher\n"
      "  --bootstrap <path>  inject this bootstrap DLL into every client\n"
      "                      process (loads the payload beside it before CEF\n"
      "                      starts); recommended\n"
      "  --attach            inject into already-running cloudmusic processes\n"
      "  --status            print per-process bootstrap/payload state and exit\n"
      "  --detect            print detected client path and exit\n"
      "  --follow [sec]      watch for new renderer/browser processes\n"
      "                      (default 30 s on launch, 0 with --attach)\n"
      "  --no-follow         do not watch for new processes\n"
      "  --log <file>        capture client stdout/stderr\n"
      "  --ncm <path>        override detected cloudmusic.exe\n"
      "  --injectee <path>   payload to inject directly when no bootstrap is\n"
      "                      given (default: chromatic-injectee.dll next to\n"
      "                      this exe)\n"
      "  --browser-only      inject the browser process only (default)\n"
      "  --renderers         also inject renderers (the payload's renderer\n"
      "                      init currently terminates the client, so this\n"
      "                      is opt-in)\n"
      "  --renderer-injectee <path>\n"
      "                      use a different DLL for renderer children than for\n"
      "                      the browser process\n"
      "  --js <path>         override the chromatic.js passed to the injectee\n"
      "  --aumid <id>        override the MSIX application id used to activate\n"
      "  --app-args <args>   extra command-line arguments for the activated "
      "client\n");
}

} // namespace

// The windowed build has no console: send stdout/stderr to a log file so the
// launcher still leaves a trace when started from a shortcut.
//
// _wfreopen_s closes the stream before it reopens it, so a failed open - which is
// exactly what a second launcher gets while the first one holds the log - leaves
// stdout/stderr closed, and the next printf trips the CRT invalid-parameter
// handler. That handler fail-fasts the process (0xC0000409) with no dialog, which
// is what a double-clicked shortcut looked like: nothing at all. Every open is
// therefore retried on a per-pid file and finally on NUL, so the standard streams
// are always valid.
static bool redirect_stream(FILE *target, const std::wstring &path) {
  FILE *stream = nullptr;
  if (_wfreopen_s(&stream, path.c_str(), L"a", target) == 0 && stream) {
    // freopen resets the buffering mode; a launcher that stays alive would
    // otherwise keep its log empty until it exits.
    std::setvbuf(target, nullptr, _IONBF, 0);
    return true;
  }
  return false;
}

void ensure_output_target() {
  if (GetConsoleWindow() != nullptr) {
    return;
  }
  wchar_t temp[MAX_PATH] = {};
  if (!GetTempPathW(MAX_PATH, temp)) {
    return;
  }
  const std::wstring prefix = std::wstring(temp) + L"nextncm-launcher";
  const std::wstring shared = prefix + L".log";
  const std::wstring own = prefix + L"-" +
                           std::to_wstring(GetCurrentProcessId()) + L".log";
  // A windowed process has no console, so send the usual printf traffic to a
  // log file instead of letting it disappear. Prefer the shared file; when a
  // second instance already holds it, fall back to a per-pid file, and finally
  // to NUL - a closed stdout must never be left behind.
  std::wstring used;
  if (redirect_stream(stdout, shared)) {
    used = shared;
  } else if (redirect_stream(stdout, own)) {
    used = own;
  } else {
    FILE *nul = nullptr;
    _wfreopen_s(&nul, L"NUL", L"w", stdout);
  }
  if (!used.empty()) {
    redirect_stream(stderr, used);
  } else {
    FILE *nul = nullptr;
    _wfreopen_s(&nul, L"NUL", L"w", stderr);
  }
}

// Brings the already-running client to the foreground, so the shortcut behaves
// like "open the app" even when it is minimised or behind other windows.
void focus_client_window() {
  struct Context {
    DWORD pid;
    HWND hwnd;
  } context{0, nullptr};

  for (DWORD pid : find_pids(kClientExe)) {
    if (classify_command_line(process_command_line(pid)) !=
        ProcessKind::Browser) {
      continue;
    }
    context.pid = pid;
    context.hwnd = nullptr;
    EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
          auto *ctx = reinterpret_cast<Context *>(param);
          DWORD owner = 0;
          GetWindowThreadProcessId(hwnd, &owner);
          if (owner != ctx->pid || !IsWindowVisible(hwnd) ||
              GetWindow(hwnd, GW_OWNER) != nullptr) {
            return TRUE;
          }
          ctx->hwnd = hwnd;
          return FALSE;
        },
        reinterpret_cast<LPARAM>(&context));
    if (!context.hwnd) {
      continue;
    }
    if (IsIconic(context.hwnd)) {
      ShowWindow(context.hwnd, SW_RESTORE);
    }
    SetForegroundWindow(context.hwnd);
    return;
  }
}

int run(int argc, wchar_t **argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  fs::path ncm_override;
  // The payload's renderer-side init currently terminates the renderer, which
  // makes the client show its crash dialog, so renderers are skipped unless
  // --renderers is passed explicitly.
  bool skip_renderers = true;
  fs::path injectee_override;
  fs::path renderer_injectee_override;
  fs::path bootstrap_override;
  std::wstring js_override;
  std::wstring aumid_override;
  std::wstring app_args;
  std::wstring log_path;
  bool attach = false;
  bool detect_only = false;
  bool status_only = false;
  bool no_follow = false;
  bool follow_explicit = false;
  int follow_seconds = 0;

  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    auto need = [&](fs::path *out) -> bool {
      if (i + 1 >= argc) {
        std::printf("missing value for %ls\n", a.c_str());
        return false;
      }
      *out = argv[++i];
      return true;
    };
    if (a == L"--attach") {
      attach = true;
    } else if (a == L"--status") {
      status_only = true;
    } else if (a == L"--bootstrap") {
      if (!need(&bootstrap_override)) return 2;
    } else if (a == L"--detect") {
      detect_only = true;
    } else if (a == L"--no-follow") {
      no_follow = true;
    } else if (a == L"--ncm") {
      if (!need(&ncm_override)) return 2;
    } else if (a == L"--injectee") {
      if (!need(&injectee_override)) return 2;
    } else if (a == L"--browser-only") {
      skip_renderers = true;
    } else if (a == L"--renderers") {
      skip_renderers = false;
    } else if (a == L"--renderer-injectee") {
      if (!need(&renderer_injectee_override)) return 2;
    } else if (a == L"--log") {
      fs::path p;
      if (!need(&p)) return 2;
      log_path = p.wstring();
    } else if (a == L"--js") {
      fs::path p;
      if (!need(&p)) return 2;
      js_override = p.wstring();
    } else if (a == L"--aumid") {
      fs::path p;
      if (!need(&p)) return 2;
      aumid_override = p.wstring();
    } else if (a == L"--app-args") {
      fs::path p;
      if (!need(&p)) return 2;
      app_args = p.wstring();
    } else if (a == L"--follow") {
      // The value is optional: "--follow" alone uses the default window.
      int seconds = 30;
      if (i + 1 < argc) {
        wchar_t *end = nullptr;
        long parsed = wcstol(argv[i + 1], &end, 10);
        if (end && *end == L'\0' && parsed >= 0) {
          seconds = static_cast<int>(parsed);
          ++i;
        }
      }
      follow_seconds = seconds;
      follow_explicit = true;
    } else if (a == L"-h" || a == L"--help") {
      print_usage();
      return 0;
    } else {
      std::printf("unknown argument: %ls\n", a.c_str());
      print_usage();
      return 2;
    }
  }
  if (no_follow) {
    follow_seconds = 0;
  } else if (!follow_explicit) {
    follow_seconds = attach ? 0 : 30;
  }

  if (status_only) {
    return print_status();
  }

  // --bootstrap is sugar for "use this DLL everywhere, in bootstrap mode".
  if (!bootstrap_override.empty()) {
    injectee_override = bootstrap_override;
    renderer_injectee_override = bootstrap_override;
  }

  // Resolve the client executable.
  fs::path ncm = ncm_override.empty() ? find_ncm() : ncm_override;
  if (detect_only) {
    if (ncm.empty()) {
      std::printf("[nextncm] client not found\n");
      return 1;
    }
    std::printf("%ls\n", ncm.wstring().c_str());
    return 0;
  }
  if (ncm.empty()) {
    std::printf("[nextncm] could not locate cloudmusic.exe\n");
    return 1;
  }

  // Resolve injectee DLL. It must be absolute: the remote LoadLibraryW runs
  // with the target process's working directory, not ours.
  fs::path browser_injectee =
      injectee_override.empty() ? launcher_dir() / L"chromatic-injectee.dll"
                                : injectee_override;
  browser_injectee = fs::absolute(browser_injectee).lexically_normal();
  if (!fs::exists(browser_injectee)) {
    std::printf("[nextncm] injectee not found: %ls\n",
                browser_injectee.wstring().c_str());
    return 1;
  }

  // With a bootstrap DLL the payload no longer has to be injected directly:
  // each client process gets the bootstrap, which loads the payload from
  // cef_execute_process on the main thread. Renderers may use a different
  // bootstrap instance (e.g. one without the payload beside it).
  const bool use_bootstrap = !renderer_injectee_override.empty();
  fs::path renderer_injectee =
      use_bootstrap
          ? fs::absolute(renderer_injectee_override).lexically_normal()
          : browser_injectee;
  if (!fs::exists(renderer_injectee)) {
    std::printf("[nextncm] renderer injectee not found: %ls\n",
                renderer_injectee.wstring().c_str());
    return 1;
  }
  if (use_bootstrap) {
    // The bootstrap loads the payload from its own directory; saying which
    // file that is up front turns "nothing happened" into a one-line fix.
    const fs::path payload = browser_injectee.parent_path() / L"BetterNCMII.dll";
    std::printf("[nextncm] bootstrap %ls\n", browser_injectee.wstring().c_str());
    if (fs::exists(payload)) {
      std::printf("[nextncm] payload %ls\n", payload.wstring().c_str());
    } else {
      std::printf(
          "[nextncm] WARNING: %ls is missing; the bootstrap will run but no "
          "payload will be loaded\n",
          payload.wstring().c_str());
    }
  }

  // A custom script is published through the sidecar file the injectee already
  // looks for. MSIX activation does not inherit our environment, so copying
  // the file next to the injectee is the only reliable channel.
  if (!js_override.empty()) {
    std::error_code ec;
    fs::path js = fs::absolute(js_override, ec);
    fs::path sidecar = browser_injectee.parent_path() / L"chromatic.js";
    if (!ec && !fs::exists(js)) {
      std::printf("[nextncm] script not found: %ls\n", js.wstring().c_str());
      return 1;
    }
    if (!ec && !(fs::exists(sidecar) && fs::equivalent(js, sidecar, ec))) {
      if (!CopyFileW(js.c_str(), sidecar.c_str(), FALSE)) {
        std::printf("[nextncm] could not install script as %ls (error %lu)\n",
                    sidecar.wstring().c_str(), GetLastError());
        return 1;
      }
      std::printf("[nextncm] script installed as %ls\n",
                  sidecar.wstring().c_str());
    }
    SetEnvironmentVariableW(L"CHROMATIC_JS", sidecar.c_str());
  }

  // If the client is already running (it is single-instance), inject into the
  // existing process(es) instead of trying to start another instance.
  std::vector<DWORD> existing = find_pids(kClientExe);
  if (attach || !existing.empty()) {
    if (existing.empty()) {
      std::printf("[nextncm] no running cloudmusic.exe to attach to\n");
      return 1;
    }
    if (!attach) {
      std::printf(
          "[nextncm] client already running; attaching (launch it through "
          "this launcher for early hooks)\n");
    }
    std::printf("[nextncm] injecting into running process(es)\n");
    int injected = 0;
    std::set<DWORD> done;
    for (DWORD pid : existing) {
      std::wstring cmd = process_command_line(pid);
      ProcessKind kind = classify_command_line(cmd);
      if (kind == ProcessKind::Renderer && skip_renderers) {
        continue;
      }
      if (kind != ProcessKind::Browser && kind != ProcessKind::Renderer) {
        continue;
      }
      const fs::path &dll = kind == ProcessKind::Renderer ? renderer_injectee
                                                          : browser_injectee;
      std::wstring err;
      const bool ok = use_bootstrap ? inject_bootstrap(pid, dll, &err)
                                    : inject_dll(pid, dll, &err);
      if (ok) {
        std::printf("[nextncm] injected %ls into %ls pid %lu\n",
                    use_bootstrap ? L"bootstrap" : L"payload", kind_name(kind),
                    pid);
        done.insert(pid);
        ++injected;
      } else {
        std::printf("[nextncm] failed to inject %ls pid %lu: %ls\n",
                    kind_name(kind), pid, err.c_str());
      }
    }
    if (injected == 0) {
      return 1;
    }
    focus_client_window();
    run_follow(done, browser_injectee, renderer_injectee, use_bootstrap,
               skip_renderers, follow_seconds);
    return 0;
  }

  // MSIX / Microsoft Store build: the package exe is not directly executable
  // (CreateProcess returns ACCESS_DENIED), so activate through the app model
  // and inject into the resulting process. The watcher runs while activation
  // is in flight so renderers are caught as soon as they appear.
  if (is_msix_path(ncm)) {
    std::wstring aumid = aumid_override;
    if (aumid.empty()) {
      std::wstring full = package_full_name_from_path(ncm);
      aumid = aumid_from_full_name(full, L"CLOUDMUSIC");
    }
    if (aumid.empty()) {
      std::printf("[nextncm] could not derive AUMID; pass --aumid\n");
      return 1;
    }

    std::set<DWORD> done;
    std::thread watcher;
    if (follow_seconds > 0) {
      watcher = std::thread(
          [&] {
            // An exception escaping a thread is std::terminate, i.e. another silent
            // 0xC0000409. The watcher is best effort, so swallow and carry on.
            try {
              done = run_follow({}, browser_injectee, renderer_injectee, use_bootstrap, skip_renderers,
                                follow_seconds);
            } catch (const std::exception &error) {
              std::printf("[nextncm] watcher failed: %s\n", error.what());
            } catch (...) {
              std::printf("[nextncm] watcher failed: unknown exception\n");
            }
          });
    }

    std::printf("[nextncm] activating %ls\n", aumid.c_str());
    std::wstring aerr;
    DWORD pid = activate_aumid(aumid, app_args, &aerr);
    if (!pid) {
      std::printf("[nextncm] activation failed: %ls\n", aerr.c_str());
      if (watcher.joinable()) {
        watcher.join();
      }
      return 1;
    }
    std::printf("[nextncm] activated pid %lu\n", pid);

    if (watcher.joinable()) {
      watcher.join();
    } else {
      std::wstring ierr;
      if (!inject_with_retry(pid, browser_injectee, 100, 100, &ierr)) {
        std::printf("[nextncm] injection failed: %ls\n", ierr.c_str());
        return 1;
      }
      std::printf("[nextncm] injected injectee into pid %lu\n", pid);
      done.insert(pid);
    }

    if (done.empty()) {
      std::printf("[nextncm] no client process was injected\n");
      return 1;
    }
    return 0;
  }

  // Classic install: launch suspended, inject, then resume.
  HANDLE log = open_log(log_path);
  std::wstring err;
  Launched launched = launch_suspended(ncm, log, &err);
  if (log) {
    CloseHandle(log);
  }
  if (!launched.ok) {
    std::printf("[nextncm] %ls\n", err.c_str());
    return 1;
  }

  const DWORD pid = launched.pi.dwProcessId;
  std::printf("[nextncm] launched %ls (pid %lu)\n", ncm.wstring().c_str(), pid);

  if (!inject_dll(pid, browser_injectee, &err)) {
    std::printf("[nextncm] injection failed: %ls\n", err.c_str());
    TerminateProcess(launched.pi.hProcess, 1);
    CloseHandle(launched.pi.hThread);
    CloseHandle(launched.pi.hProcess);
    return 1;
  }
  std::printf("[nextncm] injected injectee into pid %lu\n", pid);

  ResumeThread(launched.pi.hThread);
  std::printf("[nextncm] resumed client\n");

  run_follow({pid}, browser_injectee, renderer_injectee, use_bootstrap, skip_renderers,
             follow_seconds);

  CloseHandle(launched.pi.hThread);
  CloseHandle(launched.pi.hProcess);
  return 0;
}






int wmain(int argc, wchar_t **argv) {
  ensure_output_target();
  const bool headless = GetConsoleWindow() == nullptr;
  // Nothing may escape from here: an unhandled C++ exception turns into abort() and
  // the windowed build dies with 0xC0000409 and no message at all, which is exactly
  // what a double-clicked shortcut looks like when it "does nothing".
  int rc = 1;
  try {
    rc = run(argc, argv);
  } catch (const std::exception &error) {
    std::printf("[nextncm] launcher failed: %s\n", error.what());
    rc = 1;
  } catch (...) {
    std::printf("[nextncm] launcher failed: unknown exception\n");
    rc = 1;
  }
  if (rc != 0 && headless) {
    wchar_t note[MAX_PATH] = {};
    wchar_t temp[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, temp)) {
      swprintf_s(note, L"%snextncm-launcher.log", temp);
    }
    std::wstring message =
        L"网易云音乐启动或注入失败。\n\n日志：";
    message += note[0] ? note : L"(不可用)";
    MessageBoxW(nullptr, message.c_str(), L"NextNCM 启动器",
                MB_ICONERROR | MB_OK);
  }
  return rc;
}
