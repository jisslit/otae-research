using System;
using System.Diagnostics;
using System.IO;

internal static class OtaeHide
{
    private static int Main(string[] args)
    {
        string dir = Path.GetDirectoryName(System.Reflection.Assembly.GetExecutingAssembly().Location);
        string ps1 = (args != null && args.Length > 0 && !string.IsNullOrWhiteSpace(args[0]))
                   ? args[0]
                   : Path.Combine(dir, "_watch.ps1");

        ProcessStartInfo psi = new ProcessStartInfo("powershell.exe");
        psi.Arguments = "-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File \"" + ps1 + "\"";
        psi.UseShellExecute = false;
        psi.CreateNoWindow = true;
        psi.WindowStyle = ProcessWindowStyle.Hidden;
        try { Process.Start(psi); } catch { return 1; }
        return 0;
    }
}