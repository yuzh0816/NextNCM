// Minimal debugger used to observe the injected client.
//
// Attaches to a cloudmusic.exe pid, prints OutputDebugString traffic (Chromium
// only emits it while a debugger is attached, which is exactly how we read its
// CHECK/FATAL text), and prints a module+offset stack trace whenever an
// exception is reported to the debugger.
//
// Build:
//   cl /std:c++17 /EHsc /O2 /DUNICODE /D_UNICODE /utf-8 tools\ncm-debug.cc \
//      /Fe:build\tools\ncm-debug.exe /link dbghelp.lib psapi.lib
//
// Usage:
//   ncm-debug.exe <pid>        attach to an existing process
//   ncm-debug.exe --wait 40    wait for a new cloudmusic.exe, then attach

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <set>
#include <string>

namespace {

std::set<DWORD> cloudmusic_pids() {
  std::set<DWORD> pids;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) {
    return pids;
  }
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (Process32FirstW(snap, &entry)) {
    do {
      if (_wcsicmp(entry.szExeFile, L"cloudmusic.exe") == 0) {
        pids.insert(entry.th32ProcessID);
      }
    } while (Process32NextW(snap, &entry));
  }
  CloseHandle(snap);
  return pids;
}

void describe(HANDLE proc, DWORD64 address, char *out, size_t out_len) {
  out[0] = '\0';
  IMAGEHLP_MODULE64 info{};
  info.SizeOfStruct = sizeof(info);
  if (SymGetModuleInfo64(proc, address, &info)) {
    const char *name = info.ModuleName;
    const char *slash = strrchr(name, '\\');
    std::snprintf(out, out_len, "%s+0x%llx", slash ? slash + 1 : name,
                  static_cast<unsigned long long>(address - info.BaseOfImage));
  } else {
    std::snprintf(out, out_len, "0x%llx", static_cast<unsigned long long>(address));
  }
}

void print_stack(HANDLE proc, HANDLE thread, CONTEXT *context) {
  STACKFRAME64 frame{};
  frame.AddrPC.Offset = context->Rip;
  frame.AddrPC.Mode = AddrModeFlat;
  frame.AddrFrame.Offset = context->Rbp;
  frame.AddrFrame.Mode = AddrModeFlat;
  frame.AddrStack.Offset = context->Rsp;
  frame.AddrStack.Mode = AddrModeFlat;
  for (int i = 0; i < 24; ++i) {
    if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, thread, &frame, context,
                     nullptr, SymFunctionTableAccess64, SymGetModuleBase64,
                     nullptr)) {
      break;
    }
    if (!frame.AddrPC.Offset) {
      break;
    }
    char where[320];
    describe(proc, frame.AddrPC.Offset, where, sizeof(where));
    std::printf("    #%02d %s\n", i, where);
  }
}

} // namespace

int wmain(int argc, wchar_t **argv) {
  DWORD pid = 0;
  int wait_seconds = 0;
  bool all_processes = false;
  for (int i = 1; i < argc; ++i) {
    if (_wcsicmp(argv[i], L"--wait") == 0 && i + 1 < argc) {
      wait_seconds = _wtoi(argv[++i]);
    } else if (_wcsicmp(argv[i], L"--all") == 0) {
      all_processes = true;
    } else if (pid == 0) {
      pid = _wtoi(argv[i]);
    }
  }
  // Attach to every new cloudmusic.exe (browser, renderers, ...) so a crash in
  // any of them is reported with its stack.
  std::set<DWORD> known = cloudmusic_pids();
  std::set<DWORD> live;
  if (pid != 0) {
    known.erase(pid);
  }
  auto attach_new = [&]() {
    for (DWORD candidate : cloudmusic_pids()) {
      if (known.count(candidate)) {
        continue;
      }
      known.insert(candidate);
      if (DebugActiveProcess(candidate)) {
        DebugSetProcessKillOnExit(FALSE);
        live.insert(candidate);
        std::printf("[dbg] attached to pid %lu\n", candidate);
      } else {
        std::printf("[dbg] attach to pid %lu failed: %lu\n", candidate,
                    GetLastError());
      }
    }
  };

  const ULONGLONG deadline =
      GetTickCount64() + static_cast<ULONGLONG>(wait_seconds) * 1000;
  if (pid == 0) {
    std::printf("[dbg] watching for new cloudmusic.exe for %d s\n",
                wait_seconds);
    while (GetTickCount64() < deadline && live.empty()) {
      attach_new();
      if (live.empty()) {
        Sleep(80);
      }
    }
  } else {
    known.insert(pid);
    if (!DebugActiveProcess(pid)) {
      std::printf("[dbg] DebugActiveProcess failed: %lu\n", GetLastError());
      return 3;
    }
    DebugSetProcessKillOnExit(FALSE);
    live.insert(pid);
    std::printf("[dbg] attached to pid %lu\n", pid);
  }

  std::map<DWORD, HANDLE> procs;
  auto handle_for = [&](DWORD target) -> HANDLE {
    auto it = procs.find(target);
    if (it != procs.end()) {
      return it->second;
    }
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE,
                           target);
    if (h) {
      SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
      if (SymInitialize(h, nullptr, FALSE)) {
        SymRefreshModuleList(h);
      }
    }
    procs[target] = h;
    return h;
  };
  bool saw_exception = false;
  DEBUG_EVENT event{};
  for (;;) {
    const bool timed_out = !WaitForDebugEvent(&event, 150);
    if (timed_out) {
      if (all_processes) {
        attach_new();
      }
      if (live.empty()) {
        if (GetTickCount64() >= deadline || !all_processes) {
          break;
        }
      }
      continue;
    }
    const DWORD event_pid = event.dwProcessId;
    HANDLE proc = live.count(event_pid) ? handle_for(event_pid) : nullptr;    switch (event.dwDebugEventCode) {
    case OUTPUT_DEBUG_STRING_EVENT: {
      const auto &info = event.u.DebugString;
      std::string text(info.nDebugStringLength > 0 ? info.nDebugStringLength : 1,
                       '\0');
      SIZE_T read = 0;
      if (proc && ReadProcessMemory(proc, info.lpDebugStringData, text.data(),
                                    text.size(), &read) &&
          read > 0) {
        text.resize(read);
        while (!text.empty() && (text.back() == '\0' || text.back() == '\n' ||
                                 text.back() == '\r')) {
          text.pop_back();
        }
        std::printf("[ods %lu] %s\n", event_pid, text.c_str());
      }
      break;
    }
    case EXCEPTION_DEBUG_EVENT: {
      const auto &record = event.u.Exception.ExceptionRecord;
      const DWORD code = record.ExceptionCode;
      if (code == 0x406D1388 || code == DBG_PRINTEXCEPTION_C ||
          code == DBG_PRINTEXCEPTION_WIDE_C) {
        break; // thread names / debug prints: ignore entirely
      }
      static std::map<DWORD, int> exception_counts;
      if (++exception_counts[event_pid] > 10) {
        break;
      }
      char where[320];
      describe(proc, reinterpret_cast<DWORD64>(record.ExceptionAddress), where,
               sizeof(where));
      std::printf("[dbg %lu] exception 0x%08lx first=%d at %s\n", event_pid,
                  record.ExceptionCode, event.u.Exception.dwFirstChance, where);
      if (record.ExceptionCode == 0xE06D7363 && record.NumberParameters >= 2) {
        // MSVC C++ throw: dump the thrown object so its message is visible.
        const ULONG_PTR object = record.ExceptionInformation[1];
        unsigned char raw[0x100] = {0};
        SIZE_T got = 0;
        if (proc && ReadProcessMemory(proc, (LPCVOID)object, raw, sizeof(raw),
                                      &got)) {
          std::printf("[dbg %lu] throw object at 0x%llx\n", event_pid,
                      (unsigned long long)object);
          std::string printable;
          for (size_t i = 0; i < got; ++i) {
            const unsigned char ch = raw[i];
            if (ch >= 0x20 && ch < 0x7f) {
              printable.push_back((char)ch);
            } else {
              if (printable.size() >= 4) {
                std::printf("    text@%zu: \"%s\"\n", i - printable.size(),
                            printable.c_str());
              }
              printable.clear();
            }
          }
          // Also follow the first few pointers (heap strings).
          for (int slot = 0; slot < 4; ++slot) {
            ULONG_PTR ptr = 0;
            memcpy(&ptr, raw + 8 * slot, sizeof(ptr));
            char text[256] = {0};
            SIZE_T read = 0;
            if (ptr > 0x10000 && ReadProcessMemory(proc, (LPCVOID)ptr, text,
                                                   sizeof(text) - 1, &read) &&
                read > 3) {
              bool ok = true;
              for (SIZE_T i = 0; i < read; ++i) {
                if (text[i] && (text[i] < 0x20 || text[i] >= 0x7f)) { ok = false; break; }
              }
              if (ok) std::printf("    ptr[%d] -> \"%s\"\n", slot, text);
            }
          }
        }
      }
      HANDLE thread = OpenThread(THREAD_ALL_ACCESS, FALSE, event.dwThreadId);
      CONTEXT context{};
      context.ContextFlags = CONTEXT_FULL;
      if (proc && thread && GetThreadContext(thread, &context)) {
        print_stack(proc, thread, &context);
      }
      if (thread) {
        CloseHandle(thread);
      }
      if (record.ExceptionCode != 0x406D1388 &&
          record.ExceptionCode != DBG_PRINTEXCEPTION_C) {
        saw_exception = true;
      }
      break;
    }
    case EXIT_PROCESS_DEBUG_EVENT:
      std::printf("[dbg %lu] exited with 0x%lx\n", event_pid,
                  event.u.ExitProcess.dwExitCode);
      live.erase(event_pid);
      if (live.empty() && !all_processes) {
        ContinueDebugEvent(event.dwProcessId, event.dwThreadId, DBG_CONTINUE);
        return saw_exception ? 1 : 0;
      }
      break;
    case LOAD_DLL_DEBUG_EVENT:
      if (event.u.LoadDll.hFile) {
        CloseHandle(event.u.LoadDll.hFile);
      }
      break;
    default:
      break;
    }
    ContinueDebugEvent(event.dwProcessId, event.dwThreadId, DBG_CONTINUE);
    if (live.empty() && (!all_processes || GetTickCount64() >= deadline)) {
      break;
    }
  }

  std::printf("[dbg] done\n");
  return saw_exception ? 1 : 0;
}





