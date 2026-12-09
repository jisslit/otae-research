// otaeboot.cs — 开机双驱动加载器
// 依次加载：smxring.sys（作弊驱动）+ rsfilter.sys（HWID 伪装驱动）
// 每个驱动都用随机缓存名落盘、NtLoadDriver 加载、加载后删除服务键
// 这样模块列表里看不到可疑名字，注册表也不留服务项
//
// 编译: csc /target:winexe /out:otaeboot.exe otaeboot.cs
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

internal static class OtaeBoot
{
    [StructLayout(LayoutKind.Sequential)]
    private struct UNICODE_STRING
    {
        public ushort Length;
        public ushort MaximumLength;
        public IntPtr Buffer;
    }

    [DllImport("ntdll.dll")]
    private static extern int NtLoadDriver(ref UNICODE_STRING DriverServiceName);

    [DllImport("ntdll.dll")]
    private static extern int RtlAdjustPrivilege(int Privilege, bool bEnable, bool bCurrentThread, out bool pbEnabled);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern int RegCreateKeyExW(IntPtr hKey, string subKey, int reserved,
        string cls, int options, int sam, IntPtr sa, out IntPtr result, out int disposition);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern int RegSetValueExW(IntPtr hKey, string name, int reserved, int type,
        byte[] data, int count);

    [DllImport("advapi32.dll")]
    private static extern int RegCloseKey(IntPtr hKey);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
    private static extern int RegDeleteKeyW(IntPtr hKey, string subKey);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr CreateFileW(string name, uint access, uint share,
        IntPtr sa, uint disposition, uint flags, IntPtr template);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool CloseHandle(IntPtr h);

    [StructLayout(LayoutKind.Sequential)]
    private struct FILE_DISPOSITION_INFO_EX { public uint Flags; }

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool SetFileInformationByHandle(IntPtr h, int infoClass,
        ref FILE_DISPOSITION_INFO_EX info, int size);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool MoveFileExW(string existing, string newName, uint flags);

    private static readonly IntPtr HKEY_LOCAL_MACHINE = new IntPtr(unchecked((int)0x80000002));

    private static string LogPath = @"C:\ProgramData\Microsoft\Windows\Caches\otae-client\boot.log";

    private static void BootLog(string msg)
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(LogPath));
            File.AppendAllText(LogPath, DateTime.Now.ToString("HH:mm:ss.fff") + "  " + msg + "\r\n");
        }
        catch { }
    }

    private static readonly string[] StageDirs = new string[]
    {
        @"D:\ProgramData\Microsoft\Caches",
        @"E:\ProgramData\Microsoft\Caches",
        @"C:\ProgramData\Microsoft\Windows\Caches",
    };

    private static UNICODE_STRING MakeUnicodeString(string s)
    {
        UNICODE_STRING u = new UNICODE_STRING();
        u.Buffer = Marshal.StringToHGlobalUni(s);
        u.Length = (ushort)(s.Length * 2);
        u.MaximumLength = (ushort)(s.Length * 2 + 2);
        return u;
    }

    private static void SetRegValue(IntPtr key, string name, int type, byte[] data)
    {
        RegSetValueExW(key, name, 0, type, data, data.Length);
    }

    // 加载单个驱动：返回 true 表示已加载（含"已存在"）
    private static bool LoadOne(string service, string srcPath, int tag)
    {
        if (!File.Exists(srcPath))
        {
            BootLog(service + ": source missing " + srcPath);
            return false;
        }

        string stageDir = null;
        foreach (string d in StageDirs)
        {
            try { Directory.CreateDirectory(d); stageDir = d; break; } catch { }
        }
        if (stageDir == null) { BootLog(service + ": no writable stage dir"); return false; }

        string dst = Path.Combine(stageDir, "mscache" + (1000 + tag) + ".dat");
        try { File.Copy(srcPath, dst, true); }
        catch
        {
            dst = Path.Combine(stageDir, "mscache" + Guid.NewGuid().ToString("N").Substring(0, 6) + ".dat");
            try { File.Copy(srcPath, dst, true); }
            catch { BootLog(service + ": copy failed"); return false; }
        }
        BootLog(service + ": staged -> " + dst);

        IntPtr key; int disp;
        int rc = RegCreateKeyExW(HKEY_LOCAL_MACHINE,
            @"SYSTEM\CurrentControlSet\Services\" + service, 0, null, 0,
            0xF003F, IntPtr.Zero, out key, out disp);
        if (rc != 0 && rc != 5)
        {
            BootLog(service + ": RegCreateKeyEx failed " + rc);
            return false;
        }
        SetRegValue(key, "ImagePath", 1, Encoding.Unicode.GetBytes(@"\??\" + dst + "\0"));
        SetRegValue(key, "Type", 4, BitConverter.GetBytes(1));
        SetRegValue(key, "Start", 4, BitConverter.GetBytes(3));
        SetRegValue(key, "ErrorControl", 4, BitConverter.GetBytes(1));
        RegCloseKey(key);

        // 先打开句柄（含 DELETE 权限），加载后才能试着解链
        IntPtr hFile = CreateFileW(dst, 0x00110080, 0x7, IntPtr.Zero, 3, 0, IntPtr.Zero);
        bool haveHandle = hFile.ToInt64() != -1;

        UNICODE_STRING svc = MakeUnicodeString(
            @"\Registry\Machine\System\CurrentControlSet\Services\" + service);
        int status = NtLoadDriver(ref svc);
        Marshal.FreeHGlobal(svc.Buffer);
        BootLog(service + ": NtLoadDriver status=0x" + status.ToString("X8"));

        bool ok = (status == 0) || (status == unchecked((int)0xC000010E));

        if (haveHandle)
        {
            FILE_DISPOSITION_INFO_EX di = new FILE_DISPOSITION_INFO_EX();
            di.Flags = 0x1 | 0x10;
            bool unlinked = SetFileInformationByHandle(hFile, 21, ref di, 4);
            int uerr = Marshal.GetLastWin32Error();
            CloseHandle(hFile);
            BootLog(service + ": POSIX unlink=" + unlinked + " err=" + uerr);
            if (!unlinked)
            {
                bool sched = MoveFileExW(dst, null, 0x4);
                BootLog(service + ": fallback DELAY_UNTIL_REBOOT=" + sched);
            }
        }

        // 服务键删除（驱动已在内存中运行，键不需要了）
        if (ok)
        {
            int drc = RegDeleteKeyW(HKEY_LOCAL_MACHINE,
                @"SYSTEM\CurrentControlSet\Services\" + service);
            BootLog(service + ": RegDeleteKey=" + drc);
        }
        return ok;
    }

    private static int Main()
    {
        string exeDir = Path.GetDirectoryName(System.Reflection.Assembly.GetExecutingAssembly().Location);
        string payload = Path.Combine(exeDir, "payload");

        BootLog("==== boot loader start ====");

        bool oldState;
        RtlAdjustPrivilege(10, true, false, out oldState);   // SeLoadDriverPrivilege

        // 1) 作弊驱动
        bool a = LoadOne("smxring", Path.Combine(payload, "smxring.sys"), 1000);
        // 2) HWID 伪装驱动
        bool b = LoadOne("rsfilter", Path.Combine(payload, "rsfilter.sys"), 2000);

        BootLog("result: smxring=" + a + " rsfilter=" + b);
        return (a || b) ? 0 : 1;
    }
}
