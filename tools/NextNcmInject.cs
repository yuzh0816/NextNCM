// Fast in-process bootstrap injector for the NextNCM launcher.
//
// Compiled once into %LOCALAPPDATA%\NextNCM\NextNcmInject.dll by
// tools\launch-nextncm.ps1 (Add-Type -OutputAssembly) so that a normal
// launch only has to load the assembly (~50 ms) instead of running the
// C# compiler (~2.5 s under Windows PowerShell 5.1).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

namespace NextNcm
{
    public static class Native
    {
        const uint PROCESS_ALL_ACCESS = 0x001FFFFF;

        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern IntPtr VirtualAllocEx(IntPtr proc, IntPtr addr, UIntPtr size, uint type, uint protect);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool VirtualFreeEx(IntPtr proc, IntPtr addr, UIntPtr size, uint type);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool WriteProcessMemory(IntPtr proc, IntPtr addr, byte[] buffer, UIntPtr size, out UIntPtr written);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern IntPtr CreateRemoteThread(IntPtr proc, IntPtr attrs, UIntPtr stack, IntPtr start, IntPtr param, uint flags, out uint tid);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern uint WaitForSingleObject(IntPtr handle, uint ms);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool GetExitCodeThread(IntPtr thread, out uint code);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool CloseHandle(IntPtr handle);
        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        static extern IntPtr GetModuleHandle(string name);
        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Ansi)]
        static extern IntPtr GetProcAddress(IntPtr module, string name);

        [DllImport("user32.dll")]
        static extern bool ShowWindow(IntPtr hwnd, int cmd);
        [DllImport("user32.dll")]
        static extern bool SetForegroundWindow(IntPtr hwnd);
        [DllImport("user32.dll")]
        static extern bool IsIconic(IntPtr hwnd);

        const uint MEM_COMMIT = 0x1000;
        const uint MEM_RESERVE = 0x2000;
        const uint MEM_RELEASE = 0x8000;
        const uint PAGE_READWRITE = 0x04;

        public static string LogPath = null;
        static readonly object logLock = new object();

        public static void Log(string message)
        {
            if (String.IsNullOrEmpty(LogPath)) return;
            try
            {
                lock (logLock)
                {
                    File.AppendAllText(LogPath,
                        "[" + DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff") + "] " + message + "\r\n",
                        new UTF8Encoding(true));
                }
            }
            catch { }
        }

        public static int Inject(int pid, string dllPath)
        {
            IntPtr proc = OpenProcess(PROCESS_ALL_ACCESS, false, pid);
            if (proc == IntPtr.Zero) proc = OpenProcess(0x0A1 | 0x020 | 0x008 | 0x010, false, pid); // fallback mask
            if (proc == IntPtr.Zero)
            {
                Log("inject: OpenProcess(" + pid + ") failed, error=" + Marshal.GetLastWin32Error());
                return -1;
            }

            IntPtr remote = IntPtr.Zero;
            try
            {
                byte[] bytes = Encoding.Unicode.GetBytes(dllPath + "\0");
                UIntPtr size = (UIntPtr)(uint)bytes.Length;
                remote = VirtualAllocEx(proc, IntPtr.Zero, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                if (remote == IntPtr.Zero)
                {
                    Log("inject: VirtualAllocEx failed, error=" + Marshal.GetLastWin32Error());
                    return -1;
                }
                UIntPtr written;
                if (!WriteProcessMemory(proc, remote, bytes, size, out written))
                {
                    Log("inject: WriteProcessMemory failed, error=" + Marshal.GetLastWin32Error());
                    return -1;
                }

                IntPtr loadLibrary = GetProcAddress(GetModuleHandle("kernel32.dll"), "LoadLibraryW");
                uint tid;
                IntPtr thread = CreateRemoteThread(proc, IntPtr.Zero, UIntPtr.Zero, loadLibrary, remote, 0, out tid);
                if (thread == IntPtr.Zero)
                {
                    Log("inject: CreateRemoteThread failed, error=" + Marshal.GetLastWin32Error());
                    return -1;
                }
                try
                {
                    WaitForSingleObject(thread, 10000);
                    uint exitCode;
                    GetExitCodeThread(thread, out exitCode);
                    if (exitCode == 0)
                    {
                        Log("inject: LoadLibraryW returned 0 in pid " + pid);
                        return -1;
                    }
                }
                finally { CloseHandle(thread); }
                return pid;
            }
            finally
            {
                if (remote != IntPtr.Zero) VirtualFreeEx(proc, remote, UIntPtr.Zero, MEM_RELEASE);
                CloseHandle(proc);
            }
        }

        public static List<int> ClientPids()
        {
            var list = new List<int>();
            foreach (var p in Process.GetProcessesByName("cloudmusic"))
            {
                list.Add(p.Id);
                p.Dispose();
            }
            return list;
        }

        public static bool IsInjected(int pid)
        {
            try
            {
                using (var p = Process.GetProcessById(pid))
                {
                    foreach (ProcessModule m in p.Modules)
                    {
                        if (String.Equals(m.ModuleName, "BetterNCMII.dll", StringComparison.OrdinalIgnoreCase)) return true;
                    }
                }
            }
            catch { }
            return false;
        }

        // ---- background watcher -------------------------------------------
        static HashSet<int> baseline = new HashSet<int>();
        static volatile int resultPid;
        static volatile bool finished;

        public static int ResultPid { get { return resultPid; } }
        public static bool Finished { get { return finished; } }

        public static void SnapshotBaseline()
        {
            resultPid = 0;
            finished = false;
            baseline = new HashSet<int>(ClientPids());
        }

        public static void WatchStart(string dllPath, int timeoutMs)
        {
            string dll = dllPath;
            int timeout = timeoutMs;
            var seen = new HashSet<int>(baseline);
            var thread = new Thread(delegate()
            {
                var sw = Stopwatch.StartNew();
                Log("watcher: armed, waiting for a new cloudmusic process");
                while (sw.ElapsedMilliseconds < timeout)
                {
                    if (resultPid > 0) return;
                    foreach (int pid in ClientPids())
                    {
                        if (seen.Contains(pid)) continue;
                        seen.Add(pid);
                        Log("watcher: new client pid " + pid + " after " + sw.ElapsedMilliseconds + " ms");

                        for (int attempt = 0; attempt < 200; attempt++)
                        {
                            int injected = Inject(pid, dll);
                            if (injected > 0)
                            {
                                resultPid = pid;
                                finished = true;
                                Log("watcher: injected pid " + pid + " (" + sw.ElapsedMilliseconds + " ms)");
                                return;
                            }
                            Thread.Sleep(10);
                        }
                        Log("watcher: gave up on pid " + pid);
                    }
                    Thread.Sleep(15);
                }
                finished = true;
                Log("watcher: timed out after " + timeoutMs + " ms");
            });
            thread.IsBackground = true;
            thread.Start();
        }

        public static bool FocusProcess(int pid)
        {
            try
            {
                using (var p = Process.GetProcessById(pid))
                {
                    IntPtr hwnd = p.MainWindowHandle;
                    if (hwnd == IntPtr.Zero) return false;
                    if (IsIconic(hwnd)) ShowWindow(hwnd, 9 /* SW_RESTORE */);
                    ShowWindow(hwnd, 5 /* SW_SHOW */);
                    SetForegroundWindow(hwnd);
                    return true;
                }
            }
            catch { }
            return false;
        }

        // ---- activation broker --------------------------------------------
        [ComImport]
        [Guid("2e941141-7f97-4756-ba1d-9decde894a3d")]
        [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IApplicationActivationManager
        {
            [PreserveSig]
            int ActivateApplication(
                [MarshalAs(UnmanagedType.LPWStr)] string appUserModelId,
                [MarshalAs(UnmanagedType.LPWStr)] string arguments,
                int options,
                out uint processId);
            [PreserveSig]
            int ActivateForFile([MarshalAs(UnmanagedType.LPWStr)] string appUserModelId, IntPtr itemArray, [MarshalAs(UnmanagedType.LPWStr)] string verb, out uint processId);
            [PreserveSig]
            int ActivateForProtocol([MarshalAs(UnmanagedType.LPWStr)] string appUserModelId, IntPtr itemArray, out uint processId);
        }

        [ComImport]
        [Guid("45BA127D-10A8-46EA-8AB7-56EA9078943C")]
        class ApplicationActivationManager
        {
        }

        // Returns the activated pid, or 0. hr receives the COM result.
        public static int Activate(string aumid, out int hr)
        {
            uint pid = 0;
            hr = 0;
            try
            {
                var aam = (IApplicationActivationManager)new ApplicationActivationManager();
                hr = aam.ActivateApplication(aumid, null, 0, out pid);
                if (hr != 0) { Log("activate: hr=0x" + hr.ToString("X8")); return 0; }
                return (int)pid;
            }
            catch (Exception ex)
            {
                hr = Marshal.GetHRForException(ex);
                Log("activate: " + ex.GetType().Name + " hr=0x" + hr.ToString("X8") + " " + ex.Message);
                return 0;
            }
        }
    }
}
