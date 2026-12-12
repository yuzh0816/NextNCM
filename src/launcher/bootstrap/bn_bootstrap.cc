// Bootstrap injected into the NCM client (browser and renderer) processes.
//
// Why this DLL exists
// -------------------
// The BetterNCM native payload installs its CEF hooks from DllMain and expects
// to be loaded *before* the client calls cef_execute_process. Since the MSIX
// client lives in a read-only package directory, the historic msimg32.dll
// proxy drop no longer works, so the launcher has to inject us instead of the
// payload: renderer children are created by Chromium and we only reach them a
// little after process start, which is often too late for the payload's own
// DllMain to be effective.
//
// This DLL closes that race:
//   1. it is injected by the launcher as early as possible,
//   2. it redirects cloudmusic.dll's import of cef_execute_process to a thunk,
//   3. the thunk loads the payload on the calling (main) thread and then
//      forwards to the real libcef export.
//
// Timing is handled by two independent mechanisms:
//   * a load sweep for modules that are already mapped when we attach,
//   * an LdrDllNotification callback (plus a LoadLibraryExW hook on
//     cloudmusic.exe as a fallback) for cloudmusic.dll loading later.
//
// Design rules learned from the 3.1.23 bring-up
// ---------------------------------------------
//   * Only application modules are patched. Rewriting IAT slots of system
//     DLLs (kernel32, ucrtbase, ...) is both pointless and dangerous.
//   * No termination APIs are hooked. An earlier revision hooked
//     ExitProcess/TerminateProcess/TerminateJobObject so it could log the
//     shutdown path; because kernel32's implementations jump through their own
//     IAT slot, the "real" pointer resolved by GetProcAddress ended up being
//     the hooked stub, so every TerminateProcess call recursed until the stack
//     was exhausted. That turned a normal renderer exit into a "music process
//     crashed" dialog. Diagnostics must never change control flow like that.
//   * Nothing is loaded from DllMain (the loader lock is held there). The
//     payload is loaded from cef_execute_process instead, i.e. on the main
//     thread, with no loader lock held by us.
//   * Failures stay visible: every step logs, and a failed payload load is
//     retried instead of latching a "done" flag.
//
// Diagnostics are appended to <NextNCM data directory>\bootstrap.log (or
// %TEMP%\nextncm-bootstrap.log when that directory is not writable). Set
// NEXTNCM_BOOTSTRAP_LOG=0 to keep only errors.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../../../payload/src/NextNCMConfig.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <intrin.h>
#include <string>

extern "C" {
BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved);
}

namespace {

// 閳光偓閳光偓閳光偓 logging 閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓

constexpr wchar_t kPayloadName[] = L"BetterNCMII.dll";

// Use the exact same full NextNCM override/default mapping as the payload.
// Bootstrap and payload are deployed together after data migration. Directory
// presence cannot select compatibility: their BnCompat lookup and extraction
// lock must always refer to the same root, including in renderer processes.
std::wstring data_path() {
  return nextncm_config::current_data_path();
}

wchar_t g_log_path[MAX_PATH * 2]{};
bool g_log_enabled = true;
// Set when the BnBootstrap.capture marker exists: turns on the heavier
// diagnostics (stderr redirection, thrown-object dumps).
bool g_capture_diagnostics = false;

void init_log_path(HMODULE self) {
  // Keep diagnostics beside NextNCM data, with a per-user temporary fallback.
  wchar_t data_log[MAX_PATH * 2]{};
  const std::wstring preferred = data_path() + L"\\bootstrap.log";
  if (preferred.size() < MAX_PATH * 2) {
    wcscpy_s(data_log, preferred.c_str());
  }
  const wchar_t *candidates[] = {data_log, nullptr};
  wchar_t temp_path[MAX_PATH * 2]{};
  DWORD n = GetTempPathW(static_cast<DWORD>(sizeof(temp_path) / sizeof(wchar_t)),
                         temp_path);
  if (n > 0 && n < sizeof(temp_path) / sizeof(wchar_t)) {
    wcscat_s(temp_path, L"nextncm-bootstrap.log");
    candidates[1] = temp_path;
  }
  for (const wchar_t *candidate : candidates) {
    if (!candidate) {
      continue;
    }
    HANDLE file = CreateFileW(candidate, FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
      CloseHandle(file);
      wcscpy_s(g_log_path, candidate);
      return;
    }
  }
  (void)self;
}

void log_string(const char *text) {
  if (!g_log_enabled || !g_log_path[0] || !text) {
    return;
  }
  HANDLE file = CreateFileW(g_log_path, FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return;
  }
  DWORD written = 0;
  WriteFile(file, text, static_cast<DWORD>(strlen(text)), &written, nullptr);
  CloseHandle(file);
}

void log_line(const char *fmt, ...);

// Optional stderr capture.
//
// When a marker file (BnBootstrap.capture) sits next to this DLL, the client's
// standard error is pointed at %TEMP%\nextncm-stderr-<pid>.log. Our DllMain
// runs before libcef.dll is mapped, so libcef's statically linked CRT picks up
// the redirected handle during its own initialization, which makes Chromium's
// LOG(FATAL)/CHECK text readable. This is a diagnostic switch, not a feature:
// it is off unless the marker file exists.
void maybe_capture_stderr(HMODULE self) {
  wchar_t flag[MAX_PATH * 2]{};
  DWORD len = GetModuleFileNameW(self, flag, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return;
  }
  wchar_t *slash = wcsrchr(flag, L'\\');
  if (!slash) {
    return;
  }
  slash[1] = L'\0';
  wcscat_s(flag, L"BnBootstrap.capture");
  if (GetFileAttributesW(flag) == INVALID_FILE_ATTRIBUTES) {
    return;
  }
  g_capture_diagnostics = true;
  wchar_t temp[MAX_PATH * 2]{};
  DWORD n = GetTempPathW(static_cast<DWORD>(sizeof(temp) / sizeof(wchar_t)), temp);
  if (n == 0 || n >= sizeof(temp) / sizeof(wchar_t)) {
    return;
  }
  wchar_t path[MAX_PATH * 2]{};
  swprintf_s(path, L"%lsnextncm-stderr-%lu.log", temp, GetCurrentProcessId());
  HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    log_line("stderr capture requested but %ls cannot be created (%lu)", path,
             GetLastError());
    return;
  }
  SetStdHandle(STD_ERROR_HANDLE, file);
  SetStdHandle(STD_OUTPUT_HANDLE, file);
  log_line("stderr captured to %ls", path);
}

void log_line(const char *fmt, ...) {
  if (!g_log_enabled) {
    return;
  }
  char buf[1024];
  SYSTEMTIME st{};
  GetLocalTime(&st);
  int n = std::snprintf(buf, sizeof(buf),
                        "[%02u:%02u:%02u.%03u pid=%lu] ", st.wHour, st.wMinute,
                        st.wSecond, st.wMilliseconds, GetCurrentProcessId());
  if (n < 0 || n >= static_cast<int>(sizeof(buf))) {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  int m = std::vsnprintf(buf + n, sizeof(buf) - static_cast<size_t>(n), fmt, ap);
  va_end(ap);
  if (m < 0) {
    return;
  }
  n += m;
  if (n > static_cast<int>(sizeof(buf)) - 3) {
    n = static_cast<int>(sizeof(buf)) - 3;
  }
  buf[n++] = '\r';
  buf[n++] = '\n';
  buf[n] = '\0';
  log_string(buf);
}

// 閳光偓閳光偓閳光偓 module helpers 閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓

// Name of the module containing `address`, or "?" when it cannot be resolved.
// Uses GetModuleHandleEx rather than walking the PEB so it is safe to call from
// a crash handler.
void describe_address(const void *address, wchar_t *out, size_t out_len) {
  if (!out || out_len == 0) {
    return;
  }
  out[0] = L'\0';
  HMODULE module = nullptr;
  if (!address ||
      !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(address), &module) ||
      !module) {
    wcscpy_s(out, out_len, L"?");
    return;
  }
  wchar_t path[MAX_PATH]{};
  DWORD n = GetModuleFileNameW(module, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    wcscpy_s(out, out_len, L"?");
    return;
  }
  const wchar_t *base = wcsrchr(path, L'\\');
  base = base ? base + 1 : path;
  const auto offset = reinterpret_cast<ULONG_PTR>(address) -
                      reinterpret_cast<ULONG_PTR>(module);
  swprintf_s(out, out_len, L"%ls+0x%llx", base,
             static_cast<unsigned long long>(offset));
}

// Application modules whose imports we are willing to rewrite. System DLLs are
// deliberately excluded: patching them has no benefit and can break unrelated
// code paths (see the file header).
bool is_app_module(const wchar_t *name) {
  if (!name || !*name) {
    return false;
  }
  return _wcsicmp(name, L"cloudmusic.exe") == 0 ||
         _wcsicmp(name, L"cloudmusic.dll") == 0 ||
         _wcsicmp(name, kPayloadName) == 0;
}

// 閳光偓閳光偓閳光偓 import patching 閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓

struct PatchedModule {
  HMODULE base;
};

constexpr int kMaxPatchedModules = 8;
PatchedModule g_patched[kMaxPatchedModules]{};
volatile LONG g_patched_count = 0;
volatile LONG g_redirect_hits = 0;

bool already_patched(HMODULE module) {
  const LONG count = g_patched_count;
  for (LONG i = 0; i < count && i < kMaxPatchedModules; ++i) {
    if (g_patched[i].base == module) {
      return true;
    }
  }
  return false;
}

void remember_patched(HMODULE module) {
  const LONG slot = InterlockedIncrement(&g_patched_count) - 1;
  if (slot < kMaxPatchedModules) {
    g_patched[slot].base = module;
  }
}

bool patch_slot(void **slot, void *replacement) {
  if (!slot || *slot == replacement) {
    return false;
  }
  DWORD old_protect = 0;
  if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old_protect)) {
    log_line("VirtualProtect(%p) failed: %lu", slot, GetLastError());
    return false;
  }
  *slot = replacement;
  DWORD ignored = 0;
  VirtualProtect(slot, sizeof(void *), old_protect, &ignored);
  return true;
}

// Returns the number of redirects installed.
// ---------------------------------------------------------------------------
// cef_browser_host_create_browser: the payload only hooks the *_sync export, so
// a client created through the asynchronous API never gets its load handler
// wrapped and the framework is therefore never injected. Redirect that import
// as well (logging which API the client uses), and optionally route it through
// the hooked synchronous entry point (marker: BnBootstrap.syncshim).
// ---------------------------------------------------------------------------
bool module_directory_marker_exists(const wchar_t *name);
int patch_cef_execute_process(HMODULE module, const wchar_t *module_name);

typedef int (*create_browser_async_fn)(const void *, void *, const void *,
                                       const void *, void *, void *);
typedef void *(*create_browser_sync_fn)(const void *, void *, const void *,
                                        const void *, void *, void *);

create_browser_async_fn g_real_create_browser_async = nullptr;
volatile LONG g_create_browser_hits = 0;

// cef_browser_t begins with cef_base_ref_counted_t: size, add_ref, release.
void release_cef_ref(void *object) {
  if (!object) {
    return;
  }
  auto **vtable = *reinterpret_cast<void ***>(object);
  using release_fn = void (*)(void *);
  auto release = reinterpret_cast<release_fn>(vtable[2]);
  if (release) {
    release(object);
  }
}

extern "C" int bn_cef_create_browser_async(const void *window_info, void *client,
                                           const void *url, const void *settings,
                                           void *extra_info,
                                           void *request_context) {
  const LONG hit = InterlockedIncrement(&g_create_browser_hits);
  if (hit <= 4) {
    log_line("cef_browser_host_create_browser(async) hit=%ld client=%p", hit,
             client);
  }
  const bool shim = module_directory_marker_exists(L"BnBootstrap.syncshim");
  HMODULE libcef = GetModuleHandleW(L"libcef.dll");
  auto sync = (shim && libcef)
                  ? reinterpret_cast<create_browser_sync_fn>(GetProcAddress(
                        libcef, "cef_browser_host_create_browser_sync"))
                  : nullptr;
  if (!sync) {
    return g_real_create_browser_async
               ? g_real_create_browser_async(window_info, client, url, settings,
                                             extra_info, request_context)
               : 0;
  }
  void *browser =
      sync(window_info, client, url, settings, extra_info, request_context);
  log_line("sync shim: cef_browser_host_create_browser_sync -> %p", browser);
  release_cef_ref(browser);
  return browser ? 1 : 0;
}

// Finds the IAT slot of dll_name!import_name inside `module`.
void *find_import_slot(HMODULE module, const char *dll_name,
                       const char *import_name) {
  if (!module || !dll_name || !import_name) {
    return nullptr;
  }
  auto *base = reinterpret_cast<BYTE *>(module);
  const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return nullptr;
  }
  const auto *nt =
      reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) {
    return nullptr;
  }
  const auto &dir =
      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress || !dir.Size) {
    return nullptr;
  }
  const auto *desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(
      base + dir.VirtualAddress);
  for (; desc->Name; ++desc) {
    const char *name = reinterpret_cast<const char *>(base + desc->Name);
    if (_stricmp(name, dll_name) != 0) {
      continue;
    }
    const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(
        base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk
                                         : desc->FirstThunk));
    auto *iat = reinterpret_cast<IMAGE_THUNK_DATA *>(base + desc->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++iat) {
      if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG) {
        continue;
      }
      const auto *hint = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(
          base + names->u1.AddressOfData);
      if (strcmp(reinterpret_cast<const char *>(hint->Name), import_name) == 0) {
        return &iat->u1.Function;
      }
    }
  }
  return nullptr;
}

int patch_import(HMODULE module, const char *dll_name, const char *import_name,
                 void *replacement) {
  void *slot = find_import_slot(module, dll_name, import_name);
  if (!slot) {
    return 0;
  }
  return patch_slot(reinterpret_cast<void **>(slot), replacement) ? 1 : 0;
}

int patch_libcef_import(HMODULE module, const char *import_name,
                        void *replacement) {
  return patch_import(module, "libcef.dll", import_name, replacement);
}

int patch_libcef_import_legacy(HMODULE module, const char *import_name,
                               void *replacement) {
  if (!module || !import_name || !replacement) {
    return 0;
  }
  auto *base = reinterpret_cast<BYTE *>(module);
  const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return 0;
  }
  const auto *nt =
      reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) {
    return 0;
  }
  const auto &dir =
      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress || !dir.Size) {
    return 0;
  }
  int patched = 0;
  const auto *desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(
      base + dir.VirtualAddress);
  for (; desc->Name; ++desc) {
    const char *dll_name = reinterpret_cast<const char *>(base + desc->Name);
    if (_stricmp(dll_name, "libcef.dll") != 0) {
      continue;
    }
    const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(
        base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk
                                         : desc->FirstThunk));
    auto *iat = reinterpret_cast<IMAGE_THUNK_DATA *>(base + desc->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++iat) {
      if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG) {
        continue;
      }
      const auto *hint = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(
          base + names->u1.AddressOfData);
      if (strcmp(reinterpret_cast<const char *>(hint->Name), import_name) != 0) {
        continue;
      }
      auto **slot = reinterpret_cast<void **>(&iat->u1.Function);
      if (patch_slot(slot, replacement)) {
        ++patched;
      }
    }
  }
  return patched;
}

// Entry point used by every "module appeared" path: install all import
// redirects this process needs.
void probe_cef_hooks(const char *stage);

int patch_all_cef_imports(HMODULE module, const wchar_t *module_name) {
  int patched = patch_cef_execute_process(module, module_name);
  if (patched) {
    probe_cef_hooks("before-load");
  }
  const int created = patch_libcef_import(
      module, "cef_browser_host_create_browser",
      reinterpret_cast<void *>(&bn_cef_create_browser_async));
  if (created && g_real_create_browser_async == nullptr) {
    HMODULE libcef = GetModuleHandleW(L"libcef.dll");
    if (libcef) {
      g_real_create_browser_async = reinterpret_cast<create_browser_async_fn>(
          GetProcAddress(libcef, "cef_browser_host_create_browser"));
    }
    log_line("cef_browser_host_create_browser redirected in %ls (%d slot(s))",
             module_name, created);
  }
  return patched + created;
}

// ---------------------------------------------------------------------------
// Renderer children.
//
// The payload installs its V8 bridge (window.betterncm_native) from the render
// process handler, so it has to be loaded in *every* CEF child, not only in the
// browser process. Chromium spawns those children itself, so the only place we
// can add ourselves is the CreateProcessW call inside libcef.dll: we start the
// child suspended, inject this DLL into it (the child then hooks its own
// cef_execute_process before main() reaches it) and resume it.
//
// Marker: BnBootstrap.rendererinject.
// ---------------------------------------------------------------------------
typedef BOOL(WINAPI *create_process_w_fn)(
    LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
    LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);

create_process_w_fn g_real_create_process_w = nullptr;
volatile LONG g_child_injections = 0;
volatile LONG g_child_failures = 0;

std::wstring self_module_path() {
  HMODULE self = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&self_module_path), &self) ||
      !self) {
    return {};
  }
  wchar_t path[MAX_PATH * 2]{};
  const DWORD len = GetModuleFileNameW(self, path, MAX_PATH * 2);
  if (len == 0 || len >= MAX_PATH * 2) {
    return {};
  }
  return std::wstring(path, len);
}

bool inject_into_suspended_child(HANDLE process, const std::wstring &dll) {
  if (!process || dll.empty()) {
    return false;
  }
  const SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
  void *remote = VirtualAllocEx(process, nullptr, bytes,
                                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!remote) {
    log_line("child inject: VirtualAllocEx failed (%lu)", GetLastError());
    return false;
  }
  bool ok = false;
  SIZE_T written = 0;
  if (!WriteProcessMemory(process, remote, dll.c_str(), bytes, &written)) {
    log_line("child inject: WriteProcessMemory failed (%lu)", GetLastError());
  } else {
    auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    if (!load) {
      log_line("child inject: no LoadLibraryW");
    } else {
      HANDLE thread =
          CreateRemoteThread(process, nullptr, 0, load, remote, 0, nullptr);
      if (!thread) {
        log_line("child inject: CreateRemoteThread failed (%lu)",
                 GetLastError());
      } else {
        WaitForSingleObject(thread, 15000);
        DWORD code = 0;
        GetExitCodeThread(thread, &code);
        ok = code != 0 && code != STILL_ACTIVE;
        if (!ok) {
          log_line("child inject: LoadLibraryW returned %lu", code);
        }
        CloseHandle(thread);
      }
    }
  }
  if (ok) {
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
  }
  return ok;
}

extern "C" BOOL WINAPI bn_create_process_w(
    LPCWSTR application, LPWSTR command_line, LPSECURITY_ATTRIBUTES process_attr,
    LPSECURITY_ATTRIBUTES thread_attr, BOOL inherit_handles, DWORD flags,
    LPVOID environment, LPCWSTR current_directory, LPSTARTUPINFOW startup_info,
    LPPROCESS_INFORMATION process_info) {
  if (!g_real_create_process_w) {
    return FALSE;
  }
  const bool wanted =
      command_line && wcsstr(command_line, L"--type=renderer") != nullptr &&
      module_directory_marker_exists(L"BnBootstrap.rendererinject");
  if (!wanted) {
    return g_real_create_process_w(application, command_line, process_attr,
                                   thread_attr, inherit_handles, flags,
                                   environment, current_directory, startup_info,
                                   process_info);
  }

  const BOOL caller_suspended = (flags & CREATE_SUSPENDED) != 0;
  const BOOL ok = g_real_create_process_w(
      application, command_line, process_attr, thread_attr, inherit_handles,
      flags | CREATE_SUSPENDED, environment, current_directory, startup_info,
      process_info);
  if (!ok || !process_info) {
    return ok;
  }

  const std::wstring dll = self_module_path();
  const bool injected = inject_into_suspended_child(process_info->hProcess, dll);
  const LONG count = InterlockedIncrement(&g_child_injections);
  if (!injected) {
    InterlockedIncrement(&g_child_failures);
  }
  if (count <= 8 || !injected) {
    log_line("renderer child pid=%lu injected=%d (%ld total, %ld failed)",
             process_info->dwProcessId, injected ? 1 : 0, count,
             g_child_failures);
  }
  if (!caller_suspended) {
    ResumeThread(process_info->hThread);
  }
  return TRUE;
}

// Installs the CreateProcessW redirect in `module`. libcef.dll is included on
// purpose: it is the component that actually spawns the renderer children.
int patch_process_creation(HMODULE module, const wchar_t *module_name) {
  if (!module) {
    return 0;
  }
  const bool app = is_app_module(module_name);
  const bool cef = module_name && _wcsicmp(module_name, L"libcef.dll") == 0;
  if (!app && !cef) {
    return 0;
  }
  auto **slot = reinterpret_cast<void **>(
      find_import_slot(module, "kernel32.dll", "CreateProcessW"));
  if (!slot) {
    return 0;
  }
  if (!g_real_create_process_w) {
    g_real_create_process_w = reinterpret_cast<create_process_w_fn>(*slot);
  }
  if (!patch_slot(slot, reinterpret_cast<void *>(&bn_create_process_w))) {
    return 0;
  }
  log_line("CreateProcessW hooked in %ls", module_name);
  return 1;
}

int patch_cef_execute_process(HMODULE module, const wchar_t *module_name);

// 閳光偓閳光偓閳光偓 payload loading 閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓

wchar_t g_payload[MAX_PATH * 2]{};
volatile LONG g_payload_state = 0; // 0=idle, 1=loading, 2=loaded
HMODULE g_payload_handle = nullptr;

// Loads the payload on the current thread. Must be called from a context that
// is allowed to load DLLs (i.e. not from DllMain / under the loader lock).
HMODULE ensure_payload_loaded() {
  if (g_payload_handle) {
    return g_payload_handle;
  }
  if (InterlockedCompareExchange(&g_payload_state, 1, 0) != 0) {
    return g_payload_handle;
  }
  if (!g_payload[0]) {
    log_line("payload path is empty, cannot load");
    InterlockedExchange(&g_payload_state, 0);
    return nullptr;
  }
  // A previous attempt (e.g. from another code path) may have loaded it.
  HMODULE existing = GetModuleHandleW(kPayloadName);
  if (existing) {
    g_payload_handle = existing;
    InterlockedExchange(&g_payload_state, 2);
    log_line("payload already present at %p", existing);
    return existing;
  }
  SetLastError(0);
  HMODULE payload = LoadLibraryW(g_payload);
  const DWORD error = GetLastError();
  if (!payload) {
    log_line("payload load FAILED (%ls) error=%lu", g_payload, error);
    InterlockedExchange(&g_payload_state, 0); // allow a later retry
    return nullptr;
  }
  g_payload_handle = payload;
  InterlockedExchange(&g_payload_state, 2);
  log_line("payload loaded at %p (error=%lu)", payload, error);
  // The payload may itself import cef_execute_process; make sure our redirect
  // wins there as well.
  patch_all_cef_imports(payload, kPayloadName);
  return payload;
}

// True when <directory of this DLL>\<name> exists.
bool module_directory_marker_exists(const wchar_t *name) {
  HMODULE self = nullptr;
  if (!GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
          reinterpret_cast<LPCWSTR>(&module_directory_marker_exists), &self) ||
      !self) {
    return false;
  }
  wchar_t path[MAX_PATH * 2]{};
  if (GetModuleFileNameW(self, path, MAX_PATH) == 0) {
    return false;
  }
  wchar_t *slash = wcsrchr(path, L'\\');
  if (!slash) {
    return false;
  }
  slash[1] = L'\0';
  if (wcscat_s(path, name) != 0) {
    return false;
  }
  return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

// Diagnostic switch: with a "BnBootstrap.slowrenderer" marker next to the
// bootstrap, renderer processes wait before the payload is loaded. Used while
// investigating the payload's renderer-side plugin scan, which fails when it
// runs while the browser process is still extracting plugin resources.
void maybe_delay_renderer() {
  if (!module_directory_marker_exists(L"BnBootstrap.slowrenderer")) {
    return;
  }
  const wchar_t *command = GetCommandLineW();
  if (!command || !wcsstr(command, L"--type=renderer")) {
    return;
  }
  const DWORD delay = 2500;
  log_line("renderer detected, delaying payload load by %lu ms", delay);
  Sleep(delay);
}

// ---------------------------------------------------------------------------
// Plugin extraction serialization.
//
// Every process that loads the payload runs App::Init(), and the very first
// thing Init does is PluginManager::extractPackedPlugins(): it walks
// plugins_runtime with a *throwing* fs::directory_iterator and removes every
// entry it finds, then re-extracts each packed plugin. The browser process does
// that while the first renderer is being spawned, and the renderer does it at
// the very same moment. Whichever process loses the race has its iterator
// increment fail (the other process just deleted the entry it was sitting on),
// which throws std::filesystem::filesystem_error from operator++ — outside the
// try/catch that only wraps the loop body. That escapes the init thread,
// std::terminate runs, and the CRT raises __fastfail: exit code 0xC0000409 and
// the client's "云音乐进程崩溃" dialog.
//
// The payload is a closed binary, so the missing try/catch cannot be added.
// What can be removed is the race: the payload creates
// <datapath>\PLUGIN_EXTRACTING_LOCK.lock for the whole duration of its
// extraction, so one process can wait for another one to finish. Helpers below
// implement that, keyed on the browser process (the only process without a
// --type= switch): it publishes a named event once its own extraction is over,
// and every child waits for that event before touching the shared directory.
// A mutex serializes the remaining overlap between sibling processes.
bool is_child_process() {
  const wchar_t *command = GetCommandLineW();
  return command && wcsstr(command, L"--type=") != nullptr;
}

std::wstring plugin_lock_path() {
  return data_path() + L"\\PLUGIN_EXTRACTING_LOCK.lock";
}


// Blocks until this process' own extraction is over. The payload creates the
// lock file at the start and deletes it at the end; when the file never shows
// up the extraction was already done (or failed before writing it), so the call
// gives up after a short grace period instead of waiting for the full timeout.
//
// Only the browser process ever extracts (App::App) and a child process is
// spawned after the browser finished that work, so the lock practically never
// appears here. The grace period only covers a child that starts while another
// process is just beginning its extraction - file-system latency, not the
// 1.5 s this used to burn on every renderer/GPU start-up.
void wait_for_own_extraction(DWORD timeout_ms) {
  const std::wstring lock = plugin_lock_path();
  if (lock.empty()) {
    return;
  }
  const DWORD start = GetTickCount();
  const DWORD grace_ms = 150;
  bool seen = false;
  while (GetTickCount() - start < timeout_ms) {
    if (GetFileAttributesW(lock.c_str()) != INVALID_FILE_ATTRIBUTES) {
      seen = true;
    } else if (seen || GetTickCount() - start > grace_ms) {
      return;
    }
    Sleep(15);
  }
  log_line("extraction lock still present after %lu ms, continuing", timeout_ms);
}

// Whether the payload may be loaded in this process.
//
// The renderer side is only safe while BN Compat is installed: its startup
// script disables betterncm_native.app.auto_update, whose renderer-side plugin
// update thread otherwise terminates the process with __fastfail (see the
// comment above load_payload_serialized). Without that guard a renderer payload
// would crash the client within seconds, so skip it instead of letting it die.
bool payload_allowed_here() {
  if (!is_child_process()) {
    return true;
  }
  const std::wstring path = data_path() + L"\\plugins\\BnCompat.plugin";
  if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
    return true;
  }
  log_line("BN Compat is not installed, keeping the payload out of child processes");
  return false;
}

void load_payload_serialized() {
  static bool done = false;
  if (done) {
    return;
  }
  done = true;
  const bool child = is_child_process();
  const DWORD started = GetTickCount();
  if (!child) {
    // The browser owns the first extraction; waiting here would only delay CEF
    // startup. Children synchronise with it through the lock file instead.
    ensure_payload_loaded();
    log_line("payload loaded in %lu ms", GetTickCount() - started);
    return;
  }
  // Children wait until nobody is extracting: the payload creates the lock file
  // at the start of extractPackedPlugins() and deletes it at the end, so "absent"
  // means the shared directory is quiet. This has to happen outside the mutex,
  // otherwise the browser could never finish its own extraction.
  const std::wstring lock = plugin_lock_path();
  const DWORD deadline = GetTickCount() + 15000;
  if (!lock.empty()) {
    while (GetFileAttributesW(lock.c_str()) != INVALID_FILE_ATTRIBUTES &&
           GetTickCount() < deadline) {
      Sleep(15);
    }
  }
  log_line("child waited %lu ms for the shared plugins_runtime",
           GetTickCount() - started);
  HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\NextNCM.PluginExtractLock");
  if (mutex) {
    WaitForSingleObject(mutex, 30000);
  }
  ensure_payload_loaded();
  // Sibling renderers and the GPU process serialise here: one process' plugin
  // extraction has to finish before the next one deletes entries underneath it.
  wait_for_own_extraction(20000);
  // loadAll() keeps reading manifests for a moment after the lock file is gone,
  // so do not let the next process start deleting immediately. The payload only
  // re-extracts when the packed plugins actually changed, which makes a short
  // settle time enough - this used to be a fixed 300 ms on every child start.
  Sleep(50);
  log_line("payload load serialized in %lu ms", GetTickCount() - started);
  if (mutex) {
    ReleaseMutex(mutex);
    CloseHandle(mutex);
  }
}

// Logs the first bytes of the libcef exports the payload is expected to hook.
// A leading E9/FF25 means Detours (or an equivalent) owns the entry point; a
// plain compiler prologue means the export was left untouched.
bool address_in_module(HMODULE module, const void *address) {
  if (!module || !address) {
    return false;
  }
  const auto *base = reinterpret_cast<const unsigned char *>(module);
  const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return false;
  }
  const auto *nt =
      reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) {
    return false;
  }
  const auto *probe = reinterpret_cast<const unsigned char *>(address);
  return probe >= base && probe < base + nt->OptionalHeader.SizeOfImage;
}

// Current value of a libcef import slot in `module`, i.e. what the client will
// actually call for that symbol.
void *libcef_iat_slot(HMODULE module, const char *import_name) {
  if (!module || !import_name) {
    return nullptr;
  }
  auto *base = reinterpret_cast<BYTE *>(module);
  const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return nullptr;
  }
  const auto *nt =
      reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
  const auto &dir =
      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress || !dir.Size) {
    return nullptr;
  }
  const auto *desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(
      base + dir.VirtualAddress);
  for (; desc->Name; ++desc) {
    if (_stricmp(reinterpret_cast<const char *>(base + desc->Name),
                 "libcef.dll") != 0) {
      continue;
    }
    const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(
        base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk
                                         : desc->FirstThunk));
    auto *iat = reinterpret_cast<IMAGE_THUNK_DATA *>(base + desc->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++iat) {
      if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG) {
        continue;
      }
      const auto *hint = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(
          base + names->u1.AddressOfData);
      if (strcmp(reinterpret_cast<const char *>(hint->Name), import_name) == 0) {
        return reinterpret_cast<void *>(iat->u1.Function);
      }
    }
  }
  return nullptr;
}

void probe_cef_hooks(const char *stage) {
  if (!module_directory_marker_exists(L"BnBootstrap.probe")) {
    return;
  }
  HMODULE libcef = GetModuleHandleW(L"libcef.dll");
  if (!libcef) {
    log_line("probe[%s]: libcef not loaded", stage);
    return;
  }
  const char *names[] = {"cef_initialize",
                         "cef_execute_process",
                         "cef_browser_host_create_browser",
                         "cef_browser_host_create_browser_sync",
                         "cef_register_scheme_handler_factory",
                         "cef_string_utf8_to_utf16"};
  for (const char *name : names) {
    FARPROC address = GetProcAddress(libcef, name);
    if (!address) {
      log_line("probe[%s]: %s not found", stage, name);
      continue;
    }
    const auto *bytes = reinterpret_cast<const unsigned char *>(address);
    // A leading E9 is a five byte relative jump: decode the destination so the
    // log states whether the payload (or another hook) owns the export.
    const unsigned char *target = nullptr;
    if (bytes[0] == 0xE9) {
      int32_t delta = 0;
      memcpy(&delta, bytes + 1, sizeof(delta));
      target = reinterpret_cast<const unsigned char *>(address) + 5 + delta;
    }
    bool in_payload = false;
    bool in_libcef = false;
    if (target) {
      const auto *base = reinterpret_cast<const unsigned char *>(g_payload_handle);
      if (g_payload_handle) {
        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        const auto *nt =
            reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
        in_payload = target >= base &&
                     target < base + nt->OptionalHeader.SizeOfImage;
      }
      const auto *cef_base = reinterpret_cast<const unsigned char *>(libcef);
      const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(cef_base);
      const auto *nt =
          reinterpret_cast<const IMAGE_NT_HEADERS *>(cef_base + dos->e_lfanew);
      in_libcef = target >= cef_base &&
                  target < cef_base + nt->OptionalHeader.SizeOfImage;
    }
    log_line("probe[%s]: %s %02x %02x %02x %02x %02x -> %p payload=%d libcef=%d",
             stage, name, bytes[0], bytes[1], bytes[2], bytes[3], bytes[4],
             target, in_payload ? 1 : 0, in_libcef ? 1 : 0);
    HMODULE ncm = GetModuleHandleW(L"cloudmusic.dll");
    if (ncm) {
      void *slot = libcef_iat_slot(ncm, name);
      log_line("probe[%s]: iat %s -> %p payload=%d", stage, name, slot,
               address_in_module(g_payload_handle, slot) ? 1 : 0);
    }
  }
}

extern "C" int bn_cef_execute_process(const void *args, void *app,
                                      void *sandbox) {
  // Re-entrancy guard: if the payload's own hook ever forwards back into this
  // import slot we must not recurse.
  static thread_local bool inside = false;
  if (inside) {
    HMODULE libcef = GetModuleHandleW(L"libcef.dll");
    auto forward = libcef
                       ? reinterpret_cast<int (*)(const void *, void *, void *)>(
                             GetProcAddress(libcef, "cef_execute_process"))
                       : nullptr;
    return forward ? forward(args, app, sandbox) : -1;
  }
  inside = true;
  const LONG hit = InterlockedIncrement(&g_redirect_hits);
  if (hit <= 4) {
    log_line("cef_execute_process intercepted (#%ld)", hit);
  }
  maybe_delay_renderer();
  // Serialized: see load_payload_serialized() for why the browser and the
  // renderer must not run the payload's plugin extraction at the same time.
  if (payload_allowed_here()) {
    load_payload_serialized();
  }
  // Re-resolve after loading: the payload installs a Detours hook on the
  // libcef export, so this pointer now reaches the payload's trampoline.
  HMODULE libcef = GetModuleHandleW(L"libcef.dll");
  auto forward = libcef ? reinterpret_cast<int (*)(const void *, void *, void *)>(
                              GetProcAddress(libcef, "cef_execute_process"))
                        : nullptr;
  if (hit <= 4) {
    log_line("forwarding cef_execute_process to %p", forward);
  }
  probe_cef_hooks("after-load");
  const int result = forward ? forward(args, app, sandbox) : -1;
  probe_cef_hooks("after-forward");

  // The payload installs its CEF hooks from a worker thread after App::Init,
  // so the state right after load is not conclusive: probe again later.
  static volatile LONG probe_scheduled = 0;
  if (InterlockedCompareExchange(&probe_scheduled, 1, 0) == 0) {
    HANDLE thread = CreateThread(
        nullptr, 0,
        [](void *) -> DWORD {
          Sleep(4000);
          probe_cef_hooks("after-4s");
          return 0;
        },
        nullptr, 0, nullptr);
    if (thread) {
      CloseHandle(thread);
    }
  }
  inside = false;
  return result;
}

int patch_cef_execute_process(HMODULE module, const wchar_t *module_name) {
  if (!module || already_patched(module)) {
    return 0;
  }
  auto *base = reinterpret_cast<BYTE *>(module);
  const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return 0;
  }
  const auto *nt =
      reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) {
    return 0;
  }
  const auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress || !dir.Size) {
    return 0;
  }
  int patched = 0;
  const auto *desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(
      base + dir.VirtualAddress);
  for (; desc->Name; ++desc) {
    const char *dll_name = reinterpret_cast<const char *>(base + desc->Name);
    if (_stricmp(dll_name, "libcef.dll") != 0) {
      continue;
    }
    const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(
        base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk
                                         : desc->FirstThunk));
    auto *iat = reinterpret_cast<IMAGE_THUNK_DATA *>(base + desc->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++iat) {
      if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG) {
        continue;
      }
      const auto *hint = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(
          base + names->u1.AddressOfData);
      if (strcmp(reinterpret_cast<const char *>(hint->Name),
                 "cef_execute_process") != 0) {
        continue;
      }
      auto **slot = reinterpret_cast<void **>(&iat->u1.Function);
      if (patch_slot(slot, reinterpret_cast<void *>(&bn_cef_execute_process))) {
        ++patched;
      }
    }
  }
  if (patched > 0) {
    remember_patched(module);
    log_line("cef_execute_process redirected in %ls (%d slot(s))", module_name,
             patched);
  }
  return patched;
}

// 閳光偓閳光偓閳光偓 LoadLibraryExW fallback 閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓

// Only cloudmusic.exe is hooked, and only to catch cloudmusic.dll arriving
// before the DLL notification callback is registered (or when registration is
// unavailable). It never loads anything: loading the payload belongs to
// cef_execute_process, where no loader lock is held.
HMODULE(WINAPI *g_real_load_library_ex_w)(LPCWSTR, HANDLE, DWORD) = nullptr;

HMODULE ensure_payload_loaded();
bool module_directory_marker_exists(const wchar_t *name);
int patch_cef_execute_process(HMODULE module, const wchar_t *module_name);

HMODULE WINAPI hooked_load_library_ex_w(LPCWSTR name, HANDLE file,
                                        DWORD flags) {
  if (!g_real_load_library_ex_w) {
    return LoadLibraryExW(name, file, flags);
  }
  HMODULE result = g_real_load_library_ex_w(name, file, flags);
  if (result && name) {
    const wchar_t *base = wcsrchr(name, L'\\');
    const wchar_t *leaf = base ? base + 1 : name;
    if (_wcsicmp(leaf, L"cloudmusic.dll") == 0) {
      patch_all_cef_imports(result, leaf);
    } else if (_wcsicmp(leaf, L"libcef.dll") == 0) {
      patch_process_creation(result, leaf);
      if (module_directory_marker_exists(L"BnBootstrap.earlyload")) {
        // Experimental: load the payload the moment libcef is mapped, i.e.
        // before cloudmusic.dll calls cef_initialize. Chromium's loader lock is
        // held by this thread, so a recursive LoadLibrary on the same thread is
        // legal here.
        static volatile LONG once = 0;
        if (InterlockedCompareExchange(&once, 1, 0) == 0) {
          log_line("libcef mapped, loading payload early");
          ensure_payload_loaded();
        }
      }
    }
  }
  return result;
}

void hook_load_library_ex_w(HMODULE module, const wchar_t *module_name) {
  if (_wcsicmp(module_name, L"cloudmusic.exe") != 0) {
    return;
  }
  auto *base = reinterpret_cast<BYTE *>(module);
  const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return;
  }
  const auto *nt =
      reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) {
    return;
  }
  const auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress || !dir.Size) {
    return;
  }
  const auto *desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(
      base + dir.VirtualAddress);
  for (; desc->Name; ++desc) {
    const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(
        base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk
                                         : desc->FirstThunk));
    auto *iat = reinterpret_cast<IMAGE_THUNK_DATA *>(base + desc->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++iat) {
      if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG) {
        continue;
      }
      const auto *hint = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(
          base + names->u1.AddressOfData);
      if (strcmp(reinterpret_cast<const char *>(hint->Name),
                 "LoadLibraryExW") != 0) {
        continue;
      }
      auto **slot = reinterpret_cast<void **>(&iat->u1.Function);
      if (!g_real_load_library_ex_w) {
        g_real_load_library_ex_w =
            reinterpret_cast<decltype(g_real_load_library_ex_w)>(*slot);
      }
      if (patch_slot(slot, reinterpret_cast<void *>(&hooked_load_library_ex_w))) {
        log_line("LoadLibraryExW hooked in %ls (fallback)", module_name);
      }
    }
  }
}

// 閳光偓閳光偓閳光偓 DLL notification 閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓

struct UnicodeString {
  USHORT Length;
  USHORT MaximumLength;
  wchar_t *Buffer;
};

struct DllNotificationData {
  ULONG Flags;
  const UnicodeString *FullDllName;
  const UnicodeString *BaseDllName;
  PVOID DllBase;
  ULONG SizeOfImage;
};

using DllNotificationCallback =
    void(NTAPI *)(ULONG reason, const DllNotificationData *data, PVOID context);
using RegisterDllNotification =
    LONG(NTAPI *)(ULONG flags, DllNotificationCallback callback, PVOID context,
                  PVOID *cookie);

constexpr ULONG kDllNotificationLoaded = 1;

void NTAPI on_dll_notification(ULONG reason, const DllNotificationData *data,
                               PVOID) {
  if (reason != kDllNotificationLoaded || !data || !data->DllBase) {
    return;
  }
  const wchar_t *name =
      data->BaseDllName && data->BaseDllName->Buffer ? data->BaseDllName->Buffer
                                                     : L"";
  if (_wcsicmp(name, L"libcef.dll") == 0) {
    patch_process_creation(reinterpret_cast<HMODULE>(data->DllBase), name);
    return;
  }
  if (!is_app_module(name)) {
    return;
  }
  patch_cef_execute_process(reinterpret_cast<HMODULE>(data->DllBase), name);
  patch_process_creation(reinterpret_cast<HMODULE>(data->DllBase), name);
}

// 閳光偓閳光偓閳光偓 module enumeration 閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓

// Partial copy of the loader's module entry; the leading fields are stable
// across Windows versions and enough to walk the load-order list.
struct LdrEntry {
  LIST_ENTRY InLoadOrderLinks;
  LIST_ENTRY InMemoryOrderLinks;
  LIST_ENTRY InInitializationOrderLinks;
  PVOID DllBase;
  PVOID EntryPoint;
  ULONG SizeOfImage;
  UnicodeString FullDllName;
  UnicodeString BaseDllName;
};

struct PebLdrData {
  ULONG Length;
  BOOLEAN Initialized;
  PVOID SsHandle;
  LIST_ENTRY InLoadOrderModuleList;
};

template <typename Fn>
void for_each_module(Fn &&fn) {
  const auto peb = reinterpret_cast<BYTE *>(__readgsqword(0x60));
  if (!peb) {
    return;
  }
  const auto ldr = *reinterpret_cast<PebLdrData **>(peb + 0x18);
  if (!ldr) {
    return;
  }
  LIST_ENTRY *head = &ldr->InLoadOrderModuleList;
  for (LIST_ENTRY *item = head->Flink; item && item != head; item = item->Flink) {
    const auto *entry = reinterpret_cast<const LdrEntry *>(item);
    if (!entry->DllBase) {
      continue;
    }
    const wchar_t *name =
        entry->BaseDllName.Buffer ? entry->BaseDllName.Buffer : L"";
    fn(reinterpret_cast<HMODULE>(entry->DllBase), name);
  }
}

void install_redirects() {
  for_each_module([](HMODULE module, const wchar_t *name) {
    if (is_app_module(name)) {
      patch_all_cef_imports(module, name);
    }
    patch_process_creation(module, name);
  });
}

// 閳光偓閳光偓閳光偓 crash diagnostics 閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓閳光偓

// A C++ exception that reaches the vectored handler is about to kill the
// process (unhandled), so printing the thrown object and any strings in it is
// usually the only clue we get. Interpreting MSVC's throw object is guesswork;
// dumping every printable run and the first few pointers covers the common
// std::runtime_error / std::string / const char* cases.
void log_address(const char *tag, const void *address) {
  HMODULE module = nullptr;
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(address), &module) &&
      module) {
    wchar_t path[MAX_PATH * 2]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    const wchar_t *base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    char narrow[MAX_PATH]{};
    WideCharToMultiByte(CP_ACP, 0, base, -1, narrow, sizeof(narrow), nullptr,
                        nullptr);
    log_line("%s %s+0x%llx", tag, narrow,
             static_cast<unsigned long long>(
                 reinterpret_cast<const unsigned char *>(address) -
                 reinterpret_cast<const unsigned char *>(module)));
  } else {
    log_line("%s %p", tag, address);
  }
}

void log_backtrace(const char *why) {
  void *frames[20]{};
  const USHORT count = RtlCaptureStackBackTrace(0, 20, frames, nullptr);
  log_line("%s: %u frame(s)", why, static_cast<unsigned>(count));
  for (USHORT i = 0; i < count; ++i) {
    log_address("  at", frames[i]);
  }
}

// Logs printable UTF-16LE runs found in `data`, both alignments. Used to make
// the wide paths inside a thrown std::filesystem error readable.
void log_wide_runs(const char *tag, const unsigned char *data, size_t size) {
  if (!data || size < 12) {
    return;
  }
  for (size_t offset = 0; offset < 2; ++offset) {
    char text[160]{};
    size_t used = 0;
    for (size_t i = offset; i + 1 < size; i += 2) {
      const wchar_t ch = static_cast<wchar_t>(
          static_cast<unsigned>(data[i]) | (static_cast<unsigned>(data[i + 1]) << 8));
      if (ch >= 0x20 && ch < 0x7f) {
        if (used + 1 < sizeof(text)) {
          text[used++] = static_cast<char>(ch);
        }
      } else {
        if (used >= 6) {
          text[used] = '\0';
          log_line("%s \"%s\"", tag, text);
        }
        used = 0;
      }
    }
    if (used >= 6) {
      text[used] = '\0';
      log_line("%s \"%s\"", tag, text);
    }
  }
}

void dump_thrown_object(const void *object) {
  if (!object) {
    return;
  }
  unsigned char raw[0x200]{};
  SIZE_T got = 0;
  if (!ReadProcessMemory(GetCurrentProcess(), object, raw, sizeof(raw), &got) ||
      got == 0) {
    log_line("throw object %p unreadable", object);
    return;
  }
  log_line("throw object at %p", object);
  for (int i = 0; i + 8 <= static_cast<int>(got); i += 8) {
    ULONG_PTR qword = 0;
    memcpy(&qword, raw + i, sizeof(qword));
    log_line("  +0x%02x = 0x%llx", i, (unsigned long long)qword);
  }
  char printable[128]{};
  size_t used = 0;
  for (SIZE_T i = 0; i < got; ++i) {
    const unsigned char ch = raw[i];
    if (ch >= 0x20 && ch != 0x7f) {
      if (used + 2 < sizeof(printable)) {
        printable[used++] = static_cast<char>(ch);
      }
    } else {
      if (used >= 4) {
        printable[used] = '\0';
        log_line("  inline \"%s\"", printable);
      }
      used = 0;
    }
  }
  for (int slot = 0; slot < 24; ++slot) {
    ULONG_PTR pointer = 0;
    memcpy(&pointer, raw + 8 * slot, sizeof(pointer));
    if (pointer < 0x10000) {
      continue;
    }
    char text[256]{};
    SIZE_T read = 0;
    if (ReadProcessMemory(GetCurrentProcess(),
                          reinterpret_cast<const void *>(pointer), text,
                          sizeof(text) - 1, &read) &&
        read > 3) {
      text[read] = '\0';
      bool clean = true;
      for (SIZE_T i = 0; i < read; ++i) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (ch == 0 || ch < 0x20) {
          clean = false;
          break;
        }
      }
      if (clean) {
        log_line("  [%d] -> \"%s\"", slot, text);
      }
    }
  }
  // std::filesystem's errors keep their paths in std::wstring members, so the
  // interesting text is UTF-16 and the ASCII scan above sees only NULs. Look for
  // printable UTF-16 runs both inside the object and behind each pointer.
  log_wide_runs("  w-inline", raw, got);
  for (int slot = 0; slot < 24; ++slot) {
    ULONG_PTR pointer = 0;
    memcpy(&pointer, raw + 8 * slot, sizeof(pointer));
    if (pointer < 0x10000) {
      continue;
    }
    unsigned char buffer[512]{};
    SIZE_T read = 0;
    if (ReadProcessMemory(GetCurrentProcess(),
                          reinterpret_cast<const void *>(pointer), buffer,
                          sizeof(buffer), &read) &&
        read > 8) {
      char tag[32]{};
      wsprintfA(tag, "  w[%d]", slot);
      log_wide_runs(tag, buffer, read);
    }
  }
}

LONG CALLBACK on_exception(EXCEPTION_POINTERS *info) {
  if (!info || !info->ExceptionRecord) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  const auto *record = info->ExceptionRecord;
  const DWORD code = record->ExceptionCode;
  // Routine/expected codes: OutputDebugString, thread names, control-C. Never
  // log them, they are part of normal operation. C++ exceptions are only
  // interesting because an unhandled one is about to terminate the process, so
  // they are reported below instead of being ignored.
  if (code == DBG_PRINTEXCEPTION_C || code == DBG_PRINTEXCEPTION_WIDE_C ||
      code == 0x406D1388 || code == DBG_CONTROL_C) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (code == 0xE06D7363 && record->NumberParameters >= 2 &&
      g_capture_diagnostics) {
    log_backtrace("c++ exception");
    dump_thrown_object(
        reinterpret_cast<const void *>(record->ExceptionInformation[1]));
    return EXCEPTION_CONTINUE_SEARCH;
  }
  static volatile LONG seen = 0;
  if (InterlockedIncrement(&seen) > 20) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  wchar_t where[192] = L"?";
  describe_address(record->ExceptionAddress, where, 192);
  if (code == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
    log_line("exception 0x%08lx %ls of 0x%llx at %ls (thread %lu)", code,
             record->ExceptionInformation[0] ? L"write" : L"read",
             static_cast<unsigned long long>(record->ExceptionInformation[1]),
             where, GetCurrentThreadId());
  } else {
    log_line("exception 0x%08lx at %ls (thread %lu)", code, where,
             GetCurrentThreadId());
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
  if (reason != DLL_PROCESS_ATTACH) {
    return TRUE;
  }

  DisableThreadLibraryCalls(self);

  // Defense in depth: if the launcher ever injects us twice, the second load
  // returns the already-mapped module and DllMain must not redo any work.
  static volatile LONG attached = 0;
  if (InterlockedCompareExchange(&attached, 1, 0) != 0) {
    return TRUE;
  }

  if (const char *env = std::getenv("NEXTNCM_BOOTSTRAP_LOG")) {
    g_log_enabled = !(env[0] == '0' && env[1] == '\0');
  }
  init_log_path(self);
  maybe_capture_stderr(self);

  // Payload lives next to this DLL: the launcher deploys both into one folder.
  DWORD len = GetModuleFileNameW(self, g_payload, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    g_payload[0] = L'\0';
  } else if (wchar_t *slash = wcsrchr(g_payload, L'\\')) {
    slash[1] = L'\0';
    constexpr size_t kPayloadCapacity = sizeof(g_payload) / sizeof(wchar_t);
    if (wcslen(g_payload) + sizeof(kPayloadName) / sizeof(wchar_t) <
        kPayloadCapacity) {
      wcscat_s(g_payload, kPayloadName);
    } else {
      g_payload[0] = L'\0';
    }
  }

  log_line("bootstrap attached (libcef=%p, cloudmusic=%p, payload=%ls)",
           GetModuleHandleW(L"libcef.dll"), GetModuleHandleW(L"cloudmusic.dll"),
           g_payload[0] ? g_payload : L"(none)");

  AddVectoredExceptionHandler(1, &on_exception);

  install_redirects();
  for_each_module([](HMODULE module, const wchar_t *name) {
    hook_load_library_ex_w(module, name);
  });

  // Registered last: any cloudmusic.dll load after this point is covered by the
  // notification, and the fallback hook covers loads that raced the
  // registration.
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  auto register_fn = ntdll ? reinterpret_cast<RegisterDllNotification>(
                                 GetProcAddress(ntdll, "LdrRegisterDllNotification"))
                           : nullptr;
  if (register_fn) {
    PVOID cookie = nullptr;
    LONG status = register_fn(0, &on_dll_notification, nullptr, &cookie);
    log_line("LdrRegisterDllNotification -> 0x%lx", status);
  } else {
    log_line("LdrRegisterDllNotification unavailable, relying on fallback");
  }
  return TRUE;
}











