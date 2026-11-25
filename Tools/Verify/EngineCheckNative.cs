// EngineCheckNative.cs
//
// Invoke-EngineCheck.ps1 の Win32 部分。Windows PowerShell 5.1 の Add-Type (C# 5) でコンパイルされるので、
// 文字列補間や out var など C# 6 以降の構文は使わないこと。
//
// - CreateProcess を CREATE_SUSPENDED + SW_HIDE + STARTF_FORCEOFFFEEDBACK で呼び、
//   Job Object に入れてから再開する (子プロセスも含めて Job の制限下に置く)。
// - Job: メモリ上限 (JOB_MEMORY)、優先度 BelowNormal 固定、Job を閉じたら全部終了、未処理例外で即終了 (WERダイアログ無し)。
// - 監視: WinEvent フック (表示 / 前面化をイベントで捕捉) + EnumWindows / GetForegroundWindow のポーリング。
// - メモリ: Job 内全プロセスの Working Set / Private Bytes をサンプリングし、Job の PeakJobMemoryUsed も取る。
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace GameEngineVerify
{
    public class RunOptions
    {
        public string Exe;
        public string Arguments;
        public string WorkingDirectory;
        public string LogPath;
        public long MemoryLimitBytes;
        public int TimeoutMs;
        public int SampleIntervalMs = 100;
        public bool AllowVisible;
        // 表示違反を見つけたら即座に Job ごと終了する (ダイアログを画面に残さない)。AllowVisible 時は無効。
        public bool KillOnViolation = true;
    }

    public class RunResult
    {
        public int ProcessId;
        public long EngineExitCode;
        public bool TimedOut;
        public bool MemoryLimitHit;
        public string MemoryLimitSource = "";
        public double MemoryLimitSeconds = -1;
        public bool FocusViolation;
        public bool VisibleWindow;
        public List<string> Violations = new List<string>();
        public long PeakWorkingSet;
        public long PeakPrivate;
        public long JobPeakCommit;
        public double CpuSeconds;
        public int TotalProcesses;
        public int Samples;
        public double RunSeconds;
        public double FirstWindowSeconds = -1;
        public string PriorityClass = "";
        public bool KilledForViolation;
    }

    public static class Runner
    {
        // ---- constants ----
        const uint CREATE_SUSPENDED = 0x00000004;
        const uint CREATE_UNICODE_ENVIRONMENT = 0x00000400;
        const uint BELOW_NORMAL_PRIORITY_CLASS = 0x00004000;
        const uint CREATE_NO_WINDOW = 0x08000000;
        const uint STARTF_USESHOWWINDOW = 0x00000001;
        const uint STARTF_FORCEOFFFEEDBACK = 0x00000080;
        const uint STARTF_USESTDHANDLES = 0x00000100;
        const short SW_HIDE = 0;

        const uint JOB_OBJECT_LIMIT_PRIORITY_CLASS = 0x00000020;
        const uint JOB_OBJECT_LIMIT_JOB_MEMORY = 0x00000200;
        const uint JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION = 0x00000400;
        const uint JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x00002000;
        const int JobObjectBasicAccountingInformation = 1;
        const int JobObjectBasicProcessIdList = 3;
        const int JobObjectAssociateCompletionPortInformation = 7;
        const int JobObjectExtendedLimitInformation = 9;
        const uint JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT = 9;
        const uint JOB_OBJECT_MSG_JOB_MEMORY_LIMIT = 10;

        const uint WAIT_OBJECT_0 = 0;
        const uint QS_ALLINPUT = 0x04FF;
        const uint PM_REMOVE = 1;
        const uint EVENT_SYSTEM_FOREGROUND = 0x0003;
        const uint EVENT_OBJECT_SHOW = 0x8002;
        const uint WINEVENT_OUTOFCONTEXT = 0;
        const uint GA_ROOT = 2;
        const uint PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;
        const uint MEMORY_LIMIT_EXIT_CODE = 0xE0EC0001;
        const uint TIMEOUT_EXIT_CODE = 124;
        const uint VIOLATION_EXIT_CODE = 0xE0EC0002;

        // ---- structs ----
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct STARTUPINFO
        {
            public int cb; public string lpReserved; public string lpDesktop; public string lpTitle;
            public uint dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
            public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
        }
        [StructLayout(LayoutKind.Sequential)]
        struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public uint dwProcessId, dwThreadId; }
        [StructLayout(LayoutKind.Sequential)]
        struct SECURITY_ATTRIBUTES { public int nLength; public IntPtr lpSecurityDescriptor; public int bInheritHandle; }
        [StructLayout(LayoutKind.Sequential)]
        struct JOBOBJECT_BASIC_LIMIT_INFORMATION
        {
            public long PerProcessUserTimeLimit, PerJobUserTimeLimit; public uint LimitFlags;
            public UIntPtr MinimumWorkingSetSize, MaximumWorkingSetSize; public uint ActiveProcessLimit;
            public UIntPtr Affinity; public uint PriorityClass, SchedulingClass;
        }
        [StructLayout(LayoutKind.Sequential)]
        struct IO_COUNTERS { public ulong a, b, c, d, e, f; }
        [StructLayout(LayoutKind.Sequential)]
        struct JOBOBJECT_EXTENDED_LIMIT_INFORMATION
        {
            public JOBOBJECT_BASIC_LIMIT_INFORMATION BasicLimitInformation; public IO_COUNTERS IoInfo;
            public UIntPtr ProcessMemoryLimit, JobMemoryLimit, PeakProcessMemoryUsed, PeakJobMemoryUsed;
        }
        [StructLayout(LayoutKind.Sequential)]
        struct JOBOBJECT_BASIC_ACCOUNTING_INFORMATION
        {
            public long TotalUserTime, TotalKernelTime, ThisPeriodTotalUserTime, ThisPeriodTotalKernelTime;
            public uint TotalPageFaultCount, TotalProcesses, ActiveProcesses, TotalTerminatedProcesses;
        }
        [StructLayout(LayoutKind.Sequential)]
        struct JOBOBJECT_ASSOCIATE_COMPLETION_PORT { public IntPtr CompletionKey, CompletionPort; }
        [StructLayout(LayoutKind.Sequential)]
        struct PROCESS_MEMORY_COUNTERS_EX
        {
            public uint cb, PageFaultCount; public UIntPtr PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage,
            QuotaPagedPoolUsage, QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage, PrivateUsage;
        }
        [StructLayout(LayoutKind.Sequential)]
        struct MSG { public IntPtr hwnd; public uint message; public UIntPtr wParam; public IntPtr lParam; public uint time; public int x, y; }

        delegate bool EnumWindowsProc(IntPtr hwnd, IntPtr lParam);
        delegate void WinEventProc(IntPtr hook, uint evt, IntPtr hwnd, int idObject, int idChild, uint thread, uint time);

        // ---- imports ----
        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
        static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags,
            IntPtr env, string cwd, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
        static extern IntPtr CreateFileW(string name, uint access, uint share, ref SECURITY_ATTRIBUTES sa, uint disposition, uint flags, IntPtr template);
        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
        static extern IntPtr CreateJobObjectW(IntPtr sa, string name);
        [DllImport("kernel32", SetLastError = true)]
        static extern bool SetInformationJobObject(IntPtr job, int cls, IntPtr info, uint size);
        [DllImport("kernel32", SetLastError = true)]
        static extern bool QueryInformationJobObject(IntPtr job, int cls, IntPtr info, uint size, IntPtr returned);
        [DllImport("kernel32", SetLastError = true)]
        static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
        [DllImport("kernel32", SetLastError = true)]
        static extern bool TerminateJobObject(IntPtr job, uint exitCode);
        [DllImport("kernel32", SetLastError = true)]
        static extern IntPtr CreateIoCompletionPort(IntPtr file, IntPtr existing, UIntPtr key, uint threads);
        [DllImport("kernel32", SetLastError = true)]
        static extern bool GetQueuedCompletionStatus(IntPtr port, out uint bytes, out UIntPtr key, out IntPtr overlapped, uint ms);
        [DllImport("kernel32", SetLastError = true)]
        static extern uint ResumeThread(IntPtr thread);
        [DllImport("kernel32", SetLastError = true)]
        static extern bool GetExitCodeProcess(IntPtr process, out uint code);
        [DllImport("kernel32", SetLastError = true)]
        static extern uint GetPriorityClass(IntPtr process);
        [DllImport("kernel32", SetLastError = true)]
        static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
        [DllImport("kernel32")]
        static extern bool CloseHandle(IntPtr h);
        [DllImport("kernel32", EntryPoint = "K32GetProcessMemoryInfo")]
        static extern bool GetProcessMemoryInfo(IntPtr process, out PROCESS_MEMORY_COUNTERS_EX counters, uint cb);

        [DllImport("user32")]
        static extern uint MsgWaitForMultipleObjects(uint count, IntPtr[] handles, bool waitAll, uint ms, uint mask);
        [DllImport("user32")]
        static extern bool PeekMessageW(out MSG msg, IntPtr hwnd, uint min, uint max, uint remove);
        [DllImport("user32")]
        static extern bool TranslateMessage(ref MSG msg);
        [DllImport("user32")]
        static extern IntPtr DispatchMessageW(ref MSG msg);
        [DllImport("user32")]
        static extern IntPtr SetWinEventHook(uint min, uint max, IntPtr module, WinEventProc proc, uint pid, uint tid, uint flags);
        [DllImport("user32")]
        static extern bool UnhookWinEvent(IntPtr hook);
        [DllImport("user32")]
        static extern bool EnumWindows(EnumWindowsProc proc, IntPtr lParam);
        [DllImport("user32")]
        static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
        [DllImport("user32")]
        static extern bool IsWindowVisible(IntPtr hwnd);
        [DllImport("user32")]
        static extern IntPtr GetForegroundWindow();
        [DllImport("user32")]
        static extern IntPtr GetAncestor(IntPtr hwnd, uint flags);
        [DllImport("user32", CharSet = CharSet.Unicode)]
        static extern int GetWindowTextW(IntPtr hwnd, StringBuilder text, int max);
        [DllImport("user32", CharSet = CharSet.Unicode)]
        static extern int GetClassNameW(IntPtr hwnd, StringBuilder text, int max);

        // ---- monitor state (single run at a time; the script is serialized by the queue mutex) ----
        static RunResult s_result;
        static RunOptions s_options;
        static Stopwatch s_clock;
        static HashSet<uint> s_pids = new HashSet<uint>();
        static HashSet<string> s_reported = new HashSet<string>();
        static WinEventProc s_winEventProc; // keep the delegate alive while hooked
        static EnumWindowsProc s_enumProc;

        static string Describe(IntPtr hwnd)
        {
            StringBuilder cls = new StringBuilder(256), title = new StringBuilder(256);
            GetClassNameW(hwnd, cls, cls.Capacity);
            GetWindowTextW(hwnd, title, title.Capacity);
            return "class='" + cls + "' title='" + title + "'";
        }

        static void Report(string kind, IntPtr hwnd)
        {
            string key = kind + ":" + hwnd.ToInt64();
            if (!s_reported.Add(key)) return;
            if (s_result.Violations.Count < 32)
                s_result.Violations.Add(string.Format("{0} at {1:F2}s hwnd=0x{2:X} {3}", kind, s_clock.Elapsed.TotalSeconds, hwnd.ToInt64(), Describe(hwnd)));
        }

        static bool Owned(IntPtr hwnd)
        {
            uint pid;
            GetWindowThreadProcessId(hwnd, out pid);
            return pid != 0 && s_pids.Contains(pid);
        }

        static void CheckForeground()
        {
            IntPtr fg = GetForegroundWindow();
            if (fg != IntPtr.Zero && Owned(fg))
            {
                s_result.FocusViolation = true;
                Report("focus", fg);
            }
        }

        static void CheckVisible(IntPtr hwnd)
        {
            IntPtr root = GetAncestor(hwnd, GA_ROOT);
            if (root == IntPtr.Zero) root = hwnd;
            if (!Owned(root)) return;
            if (s_result.FirstWindowSeconds < 0) s_result.FirstWindowSeconds = Math.Round(s_clock.Elapsed.TotalSeconds, 2);
            if (!IsWindowVisible(root)) return;
            s_result.VisibleWindow = true;
            if (!s_options.AllowVisible) Report("visible", root);
        }

        static void OnWinEvent(IntPtr hook, uint evt, IntPtr hwnd, int idObject, int idChild, uint thread, uint time)
        {
            if (hwnd == IntPtr.Zero) return;
            if (evt == EVENT_SYSTEM_FOREGROUND) { CheckForeground(); return; }
            if (evt == EVENT_OBJECT_SHOW && idObject == 0) CheckVisible(hwnd);
        }

        static bool OnEnumWindow(IntPtr hwnd, IntPtr lParam)
        {
            if (Owned(hwnd)) CheckVisible(hwnd);
            return true;
        }

        static void RefreshJobPids(IntPtr job)
        {
            const int capacity = 256;
            int size = 8 + IntPtr.Size * capacity;
            IntPtr buffer = Marshal.AllocHGlobal(size);
            try
            {
                if (!QueryInformationJobObject(job, JobObjectBasicProcessIdList, buffer, (uint)size, IntPtr.Zero)) return;
                int listed = Marshal.ReadInt32(buffer, 4);
                for (int i = 0; i < listed && i < capacity; ++i)
                    s_pids.Add((uint)Marshal.ReadIntPtr(buffer, 8 + i * IntPtr.Size).ToInt64());
            }
            finally { Marshal.FreeHGlobal(buffer); }
        }

        static void SampleMemory(IntPtr job, IntPtr mainProcess)
        {
            long ws = 0, priv = 0;
            foreach (uint pid in s_pids)
            {
                IntPtr h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
                if (h == IntPtr.Zero) continue;
                PROCESS_MEMORY_COUNTERS_EX c;
                if (GetProcessMemoryInfo(h, out c, (uint)Marshal.SizeOf(typeof(PROCESS_MEMORY_COUNTERS_EX))))
                {
                    ws += (long)c.WorkingSetSize.ToUInt64();
                    priv += (long)c.PrivateUsage.ToUInt64();
                }
                CloseHandle(h);
            }
            if (ws > s_result.PeakWorkingSet) s_result.PeakWorkingSet = ws;
            if (priv > s_result.PeakPrivate) s_result.PeakPrivate = priv;
            s_result.Samples++;
        }

        static T Query<T>(IntPtr job, int cls) where T : struct
        {
            int size = Marshal.SizeOf(typeof(T));
            IntPtr buffer = Marshal.AllocHGlobal(size);
            try
            {
                if (!QueryInformationJobObject(job, cls, buffer, (uint)size, IntPtr.Zero)) throw new Win32Exception();
                return (T)Marshal.PtrToStructure(buffer, typeof(T));
            }
            finally { Marshal.FreeHGlobal(buffer); }
        }

        static void SetInfo<T>(IntPtr job, int cls, T value) where T : struct
        {
            int size = Marshal.SizeOf(typeof(T));
            IntPtr buffer = Marshal.AllocHGlobal(size);
            try
            {
                Marshal.StructureToPtr(value, buffer, false);
                if (!SetInformationJobObject(job, cls, buffer, (uint)size)) throw new Win32Exception();
            }
            finally { Marshal.FreeHGlobal(buffer); }
        }

        static string PriorityName(uint value)
        {
            switch (value)
            {
                case 0x20: return "Normal";
                case 0x40: return "Idle";
                case 0x80: return "High";
                case 0x4000: return "BelowNormal";
                case 0x8000: return "AboveNormal";
                default: return "0x" + value.ToString("X");
            }
        }

        public static RunResult Run(RunOptions options)
        {
            s_options = options;
            s_result = new RunResult();
            s_pids.Clear();
            s_reported.Clear();
            RunResult result = s_result;

            IntPtr job = CreateJobObjectW(IntPtr.Zero, null);
            if (job == IntPtr.Zero) throw new Win32Exception();
            IntPtr port = CreateIoCompletionPort(new IntPtr(-1), IntPtr.Zero, UIntPtr.Zero, 1);
            IntPtr log = new IntPtr(-1);
            IntPtr hook = IntPtr.Zero;
            PROCESS_INFORMATION pi = new PROCESS_INFORMATION();
            try
            {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = new JOBOBJECT_EXTENDED_LIMIT_INFORMATION();
                limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                    JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION | JOB_OBJECT_LIMIT_PRIORITY_CLASS;
                limits.BasicLimitInformation.PriorityClass = BELOW_NORMAL_PRIORITY_CLASS;
                if (options.MemoryLimitBytes > 0)
                {
                    limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY;
                    limits.JobMemoryLimit = new UIntPtr((ulong)options.MemoryLimitBytes);
                }
                SetInfo(job, JobObjectExtendedLimitInformation, limits);
                if (port != IntPtr.Zero)
                {
                    JOBOBJECT_ASSOCIATE_COMPLETION_PORT assoc = new JOBOBJECT_ASSOCIATE_COMPLETION_PORT();
                    assoc.CompletionKey = job;
                    assoc.CompletionPort = port;
                    SetInfo(job, JobObjectAssociateCompletionPortInformation, assoc);
                }

                STARTUPINFO si = new STARTUPINFO();
                si.cb = Marshal.SizeOf(typeof(STARTUPINFO));
                si.dwFlags = STARTF_USESHOWWINDOW | STARTF_FORCEOFFFEEDBACK;
                si.wShowWindow = SW_HIDE;
                bool inherit = false;
                if (!string.IsNullOrEmpty(options.LogPath))
                {
                    SECURITY_ATTRIBUTES sa = new SECURITY_ATTRIBUTES();
                    sa.nLength = Marshal.SizeOf(typeof(SECURITY_ATTRIBUTES));
                    sa.bInheritHandle = 1;
                    // GENERIC_WRITE, FILE_SHARE_READ|WRITE, CREATE_ALWAYS
                    log = CreateFileW(options.LogPath, 0x40000000, 3, ref sa, 2, 0x80, IntPtr.Zero);
                    if (log != new IntPtr(-1))
                    {
                        si.dwFlags |= STARTF_USESTDHANDLES;
                        si.hStdOutput = log;
                        si.hStdError = log;
                        inherit = true;
                    }
                }

                StringBuilder cmd = new StringBuilder("\"" + options.Exe + "\" " + options.Arguments);
                uint flags = CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | BELOW_NORMAL_PRIORITY_CLASS | CREATE_NO_WINDOW;
                if (!CreateProcessW(options.Exe, cmd, IntPtr.Zero, IntPtr.Zero, inherit, flags, IntPtr.Zero,
                        options.WorkingDirectory, ref si, out pi))
                    throw new Win32Exception();
                result.ProcessId = (int)pi.dwProcessId;
                s_pids.Add(pi.dwProcessId);
                if (!AssignProcessToJobObject(job, pi.hProcess))
                {
                    int error = Marshal.GetLastWin32Error();
                    TerminateJobObject(job, 1);
                    TerminateProcessSafe(pi.hProcess);
                    throw new Win32Exception(error, "AssignProcessToJobObject failed");
                }

                // Hooks are installed before the process runs, so even a one-frame flash is caught.
                s_winEventProc = OnWinEvent;
                s_enumProc = OnEnumWindow;
                hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_OBJECT_SHOW, IntPtr.Zero, s_winEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);

                s_clock = Stopwatch.StartNew();
                ResumeThread(pi.hThread);

                IntPtr[] handles = new IntPtr[] { pi.hProcess };
                Stopwatch lastSample = Stopwatch.StartNew();
                bool killed = false;
                while (true)
                {
                    uint wait = MsgWaitForMultipleObjects(1, handles, false, (uint)Math.Max(10, options.SampleIntervalMs), QS_ALLINPUT);
                    MSG msg;
                    while (PeekMessageW(out msg, IntPtr.Zero, 0, 0, PM_REMOVE)) { TranslateMessage(ref msg); DispatchMessageW(ref msg); }

                    if (port != IntPtr.Zero)
                    {
                        uint code; UIntPtr key; IntPtr overlapped;
                        while (GetQueuedCompletionStatus(port, out code, out key, out overlapped, 0))
                        {
                            if ((code == JOB_OBJECT_MSG_JOB_MEMORY_LIMIT || code == JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT) && !result.MemoryLimitHit)
                            {
                                result.MemoryLimitHit = true;
                                result.MemoryLimitSource = "jobNotification";
                                result.MemoryLimitSeconds = Math.Round(s_clock.Elapsed.TotalSeconds, 2);
                            }
                        }
                    }

                    if (lastSample.ElapsedMilliseconds >= options.SampleIntervalMs || wait == WAIT_OBJECT_0)
                    {
                        lastSample.Restart();
                        RefreshJobPids(job);
                        SampleMemory(job, pi.hProcess);
                        EnumWindows(s_enumProc, IntPtr.Zero);
                        CheckForeground();
                        if (!result.MemoryLimitHit && options.MemoryLimitBytes > 0)
                        {
                            // Fallback in case the completion-port notification is missed: the job's peak commit is pinned at the limit.
                            JOBOBJECT_EXTENDED_LIMIT_INFORMATION now = Query<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>(job, JobObjectExtendedLimitInformation);
                            if ((long)now.PeakJobMemoryUsed.ToUInt64() >= options.MemoryLimitBytes - 8L * 1024 * 1024)
                            {
                                result.MemoryLimitHit = true;
                                result.MemoryLimitSource = "peakPoll";
                                result.MemoryLimitSeconds = Math.Round(s_clock.Elapsed.TotalSeconds, 2);
                            }
                        }
                        if (result.PriorityClass.Length == 0 && s_clock.ElapsedMilliseconds > 2000)
                            result.PriorityClass = PriorityName(GetPriorityClass(pi.hProcess));
                    }

                    if (wait == WAIT_OBJECT_0) break;
                    if (!killed && result.MemoryLimitHit)
                    {
                        // An allocation hit the job limit: kill the whole tree instead of letting it limp or swap.
                        TerminateJobObject(job, MEMORY_LIMIT_EXIT_CODE);
                        killed = true;
                    }
                    else if (!killed && options.KillOnViolation && !options.AllowVisible && (result.VisibleWindow || result.FocusViolation))
                    {
                        // ダイアログ等が出た: 画面に残さず即終了 (理由は Violations に記録済み)。
                        result.KilledForViolation = true;
                        TerminateJobObject(job, VIOLATION_EXIT_CODE);
                        killed = true;
                    }
                    else if (!killed && options.TimeoutMs > 0 && s_clock.ElapsedMilliseconds > options.TimeoutMs)
                    {
                        result.TimedOut = true;
                        TerminateJobObject(job, TIMEOUT_EXIT_CODE);
                        killed = true;
                    }
                }
                result.RunSeconds = Math.Round(s_clock.Elapsed.TotalSeconds, 2);

                uint exitCode;
                GetExitCodeProcess(pi.hProcess, out exitCode);
                result.EngineExitCode = exitCode;

                JOBOBJECT_EXTENDED_LIMIT_INFORMATION after = Query<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>(job, JobObjectExtendedLimitInformation);
                result.JobPeakCommit = (long)after.PeakJobMemoryUsed.ToUInt64();
                JOBOBJECT_BASIC_ACCOUNTING_INFORMATION acct = Query<JOBOBJECT_BASIC_ACCOUNTING_INFORMATION>(job, JobObjectBasicAccountingInformation);
                result.CpuSeconds = Math.Round((acct.TotalUserTime + acct.TotalKernelTime) / 1e7, 2);
                result.TotalProcesses = (int)acct.TotalProcesses;
                if (result.PeakPrivate > result.JobPeakCommit) result.JobPeakCommit = result.PeakPrivate;
                // Allocation failures right at the limit leave the peak commit pinned near it even if the message was missed.
                if (options.MemoryLimitBytes > 0 && result.JobPeakCommit >= options.MemoryLimitBytes - 16L * 1024 * 1024 &&
                    exitCode != 0 && !result.MemoryLimitHit)
                {
                    result.MemoryLimitHit = true;
                    result.MemoryLimitSource = "peakAtLimit";
                }
                return result;
            }
            finally
            {
                if (hook != IntPtr.Zero) UnhookWinEvent(hook);
                if (pi.hThread != IntPtr.Zero) CloseHandle(pi.hThread);
                if (pi.hProcess != IntPtr.Zero) CloseHandle(pi.hProcess);
                if (log != new IntPtr(-1)) CloseHandle(log);
                if (port != IntPtr.Zero) CloseHandle(port);
                CloseHandle(job); // KILL_ON_JOB_CLOSE: nothing started by the check survives it
            }
        }

        [DllImport("kernel32")]
        static extern bool TerminateProcess(IntPtr process, uint code);
        static void TerminateProcessSafe(IntPtr process) { try { TerminateProcess(process, 1); } catch { } }
    }
}
