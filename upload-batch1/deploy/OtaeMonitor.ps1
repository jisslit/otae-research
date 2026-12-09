# OtaeMonitor.ps1 - 游戏过程中的状态采样，用于事后定位检测原因
$ErrorActionPreference = 'SilentlyContinue'
$log = 'C:\otae_monitor.log'
$cdir = 'C:\ProgramData\Microsoft\Windows\Caches\otae-client'

function W($msg) {
    $line = "{0}  {1}" -f (Get-Date -Format 'HH:mm:ss.fff'), $msg
    Add-Content -Path $log -Value $line -Encoding UTF8
}

W "==== monitor start ===="

Add-Type @'
using System;using System.Runtime.InteropServices;using System.Text;
public class MON {
 [DllImport("kernel32.dll",SetLastError=true,CharSet=CharSet.Unicode)]
 public static extern IntPtr CreateFileW(string n,uint a,uint s,IntPtr x,uint d,uint f,IntPtr t);
 [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
 [DllImport("psapi.dll",SetLastError=true)] public static extern bool EnumDeviceDrivers(IntPtr[] a,uint cb,out uint n);
 [DllImport("psapi.dll",CharSet=CharSet.Unicode)] public static extern uint GetDeviceDriverBaseNameW(IntPtr i,StringBuilder s,uint sz);
}
'@

$lastGame = $false
$lastClient = $false
$lastDev = ''

for ($iter = 0; $iter -lt 4000; $iter++) {

    # --- 游戏进程 ---
    $game = Get-Process -Name 'ROB RUN','RobRun' -EA SilentlyContinue | Select-Object -First 1
    $gameNow = [bool]$game
    if ($gameNow -ne $lastGame) {
        if ($gameNow) { W "GAME START pid=$($game.Id)" } else { W "GAME EXIT" }
        $lastGame = $gameNow
    }

    # --- 我们的客户端 ---
    $cli = Get-Process -Name 'RobRunPort' -EA SilentlyContinue | Select-Object -First 1
    $cliNow = [bool]$cli
    if ($cliNow -ne $lastClient) {
        if ($cliNow) {
            W "CLIENT START pid=$($cli.Id) handles=$($cli.HandleCount)"
        } else {
            W "CLIENT EXIT (可能被 EAC 结束或自行退出)"
        }
        $lastClient = $cliNow
    }
    if ($cliNow -and ($iter % 20 -eq 0)) {
        W "  client alive pid=$($cli.Id) handles=$($cli.HandleCount) ws=$([math]::Round($cli.WorkingSet64/1MB,0))MB cpu=$([math]::Round($cli.TotalProcessorTime.TotalSeconds,0))s"
    }

    # --- 设备名变化（驱动被重载会变）---
    $dev = (Get-ItemProperty 'HKLM:\SYSTEM\Nx7fK2p' -EA SilentlyContinue).DevName
    if ($dev -ne $lastDev) {
        W "DEVNAME = $dev"
        $lastDev = $dev
    }

    # --- 设备是否还能打开 ---
    if ($dev -and ($iter % 20 -eq 0)) {
        $h = [MON]::CreateFileW("\\?\GLOBALROOT" + $dev, [uint32]3221225472, [uint32]3,
                                [IntPtr]::Zero, [uint32]3, [uint32]0, [IntPtr]::Zero)
        if ($h.ToInt64() -ne -1) {
            [MON]::CloseHandle($h) | Out-Null
        } else {
            W "!! DEVICE OPEN FAILED err=$([System.Runtime.InteropServices.Marshal]::GetLastWin32Error())"
        }
    }

    # --- 内核模块（每 20 轮）---
    if ($iter % 20 -eq 0) {
        $arr = New-Object IntPtr[] 1024; $nd = 0
        [MON]::EnumDeviceDrivers($arr, [uint32]($arr.Length * 8), [ref]$nd) | Out-Null
        $hit = @()
        foreach ($i in 0..([int]($nd / 8) - 1)) {
            $sb = New-Object System.Text.StringBuilder 260
            [MON]::GetDeviceDriverBaseNameW($arr[$i], $sb, 260) | Out-Null
            $n = $sb.ToString()
            if ($n -match 'smx|mscache|rsfilter|Felonious|otae') { $hit += $n }
        }
        if ($hit.Count -gt 0) { W "!! MODULE VISIBLE: $($hit -join ',')" }
    }

    # --- EAC 进程 ---
    if ($iter % 10 -eq 0) {
        $eac = Get-Process -Name 'EasyAntiCheat*','EasyAntiCheat_EOS' -EA SilentlyContinue
        if ($eac) {
            $names = ($eac | ForEach-Object { "$($_.ProcessName)(($_.Id))" }) -join ' '
            if (($iter % 200) -eq 0) { W "EAC: $names" }
        }
    }

    # --- 我们的文件是否还在 ---
    if ($iter % 60 -eq 0) {
        $need = @('RobRunPort.exe','WebView2Loader.dll','otaeboot.exe','payload\smxring.sys','payload\rsfilter.sys')
        foreach ($n in $need) {
            if (-not (Test-Path (Join-Path $cdir $n))) { W "!! FILE GONE: $n" }
        }
    }

    Start-Sleep -Milliseconds 1500
}

W "==== monitor stop ===="
