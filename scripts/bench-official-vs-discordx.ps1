param([string]$OutFile = "")
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Runtime.InteropServices;

public static class BenchWin {
  public delegate bool EnumWindowsProc(IntPtr h, IntPtr l);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)]
  public struct PMC {
    public uint cb; public uint PageFaultCount;
    public UIntPtr PeakWS, WS, QPP, QP, QPNP, QNP, PF, PPF, Priv;
  }
  [StructLayout(LayoutKind.Sequential)]
  public struct MEMORYSTATUSEX {
    public uint dwLength; public uint dwMemoryLoad;
    public ulong ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile, ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
  }

  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Auto)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int max);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint dwFlags, int dx, int dy, int dwData, UIntPtr dwExtraInfo);
  [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(uint a, bool i, int pid);
  [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
  [DllImport("psapi.dll")] public static extern bool GetProcessMemoryInfo(IntPtr h, ref PMC c, uint cb);
  [DllImport("kernel32.dll")] public static extern bool GetProcessTimes(IntPtr h, out long c, out long e, out long k, out long u);
  [DllImport("kernel32.dll")] public static extern bool GlobalMemoryStatusEx(ref MEMORYSTATUSEX m);

  public static IntPtr FindDiscordMain(int[] pids) {
    IntPtr best = IntPtr.Zero;
    var sb = new StringBuilder(64);
    EnumWindows((h, l) => {
      uint pid; GetWindowThreadProcessId(h, out pid);
      bool m = false; foreach (int p in pids) if (p == (int)pid) { m = true; break; }
      if (!m || !IsWindowVisible(h)) return true;
      sb.Length = 0; GetClassName(h, sb, 64);
      if (!sb.ToString().StartsWith("Chrome_WidgetWin_")) return true;
      RECT rc; if (!GetWindowRect(h, out rc)) return true;
      if (!IsIconic(h) && ((rc.R - rc.L) < 200 || (rc.B - rc.T) < 150)) return true;
      best = h; return false;
    }, IntPtr.Zero);
    return best;
  }

  public static void ScrollWindow(IntPtr h, int delta) {
    RECT rc;
    if (!GetWindowRect(h, out rc)) return;
    int cx = (rc.L + rc.R) / 2;
    int cy = (rc.T + rc.B) / 2;
    SetCursorPos(cx, cy);
    mouse_event(0x0800, 0, 0, delta, UIntPtr.Zero);
  }

  public static void Totals(int[] pids, out double cpuSec, out ulong faults) {
    cpuSec = 0; faults = 0;
    foreach (int pid in pids) {
      IntPtr h = OpenProcess(0x1000, false, pid);
      if (h == IntPtr.Zero) continue;
      try {
        var mc = new PMC(); mc.cb = (uint)Marshal.SizeOf(typeof(PMC));
        if (GetProcessMemoryInfo(h, ref mc, mc.cb)) faults += mc.PageFaultCount;
        long c, e, k, u;
        if (GetProcessTimes(h, out c, out e, out k, out u)) cpuSec += (k + u) / 1e7;
      } finally { CloseHandle(h); }
    }
  }

  public static double GetAvailRamMB() {
    var m = new MEMORYSTATUSEX();
    m.dwLength = (uint)Marshal.SizeOf(typeof(MEMORYSTATUSEX));
    return GlobalMemoryStatusEx(ref m) ? (m.ullAvailPhys / 1048576.0) : 0.0;
  }
}
"@

function Stop-AllDiscord {
  Get-Process DiscordX -ErrorAction SilentlyContinue | Stop-Process -Force
  Get-Process Discord -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep -Seconds 3
}

function Sample-Sys {
  $m = Get-CimInstance Win32_PerfRawData_PerfOS_Memory
  $mc = Get-Process 'Memory Compression' -ErrorAction SilentlyContinue
  return @{
    compMB = if ($mc) { $mc.WorkingSet64 / 1MB } else { 0 }
    diskOutMB = [double]$m.PagesOutputPersec * 4 / 1024
    pagefileMB = [double](Get-CimInstance Win32_PageFileUsage | Measure-Object CurrentUsage -Sum).Sum
  }
}
function Sample-Instant($includeDx) {
  $discordProcs = @(Get-Process Discord -ErrorAction SilentlyContinue)
  $pids = [int[]]($discordProcs | Select-Object -ExpandProperty Id)
  $perf = @(Get-CimInstance Win32_PerfFormattedData_PerfProc_Process -Filter "Name like 'Discord%'" -ErrorAction SilentlyContinue)
  $discPerf = $perf | Where-Object { $_.Name -notlike 'DiscordX*' }
  $privWS = if ($discPerf) { ($discPerf | Measure-Object -Property WorkingSetPrivate -Sum).Sum / 1MB } else { 0 }
  $totWS = if ($discordProcs) { ($discordProcs | Measure-Object -Property WorkingSet64 -Sum).Sum / 1MB } else { 0 }
  $commit = if ($discordProcs) { ($discordProcs | Measure-Object -Property PrivateMemorySize64 -Sum).Sum / 1MB } else { 0 }
  $dxRAM = 0
  if ($includeDx) {
    $dxPerf = $perf | Where-Object { $_.Name -like 'DiscordX*' }
    if ($dxPerf) { $dxRAM = ($dxPerf | Measure-Object -Property WorkingSetPrivate -Sum).Sum / 1MB }
  }
  return @{
    pids = $pids
    procCount = $discordProcs.Count
    taskMgrMB = $privWS
    totalWsMB = $totWS
    commitMB = $commit
    freeRamMB = [BenchWin]::GetAvailRamMB()
    dxRamMB = $dxRAM
  }
}

function Measure-Phase($label, $durationSec, $doScroll, $hwnd, $includeDx) {
  $s0 = Sample-Instant $includeDx
  $y0 = Sample-Sys
  [double]$c0 = 0; [uint64]$f0 = 0
  [BenchWin]::Totals($s0.pids, [ref]$c0, [ref]$f0)

  $dxC0 = 0.0
  if ($includeDx) {
    $dxPids = [int[]](Get-Process DiscordX -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id)
    [uint64]$dummy = 0
    [BenchWin]::Totals($dxPids, [ref]$dxC0, [ref]$dummy)
  }

  $ramSamples = @()
  $wsSamples = @()
  $cmSamples = @()
  $freeSamples = @()
  $dxRamSamples = @()
  $steps = [math]::Max(1, [int]($durationSec / 2))
  for ($i = 0; $i -lt $steps; $i++) {
    if ($doScroll -and $hwnd -ne [IntPtr]::Zero) {
      $dir = if ($i % 2 -eq 0) { -360 } else { 360 }
      [BenchWin]::ScrollWindow($hwnd, $dir)
    }
    Start-Sleep -Seconds 2
    $snap = Sample-Instant $includeDx
    $ramSamples += $snap.taskMgrMB
    $wsSamples += $snap.totalWsMB
    $cmSamples += $snap.commitMB
    $freeSamples += $snap.freeRamMB
    $dxRamSamples += $snap.dxRamMB
  }

  $s1 = Sample-Instant $includeDx
  [double]$c1 = 0; [uint64]$f1 = 0
  [BenchWin]::Totals($s1.pids, [ref]$c1, [ref]$f1)
  $cpuPct = [math]::Max(0, (($c1 - $c0) / $durationSec) * 100.0)
  $faultsPerSec = if ($f1 -ge $f0) { ($f1 - $f0) / $durationSec } else { 0 }

  $dxCpuPct = 0.0
  if ($includeDx) {
    $dxPids = [int[]](Get-Process DiscordX -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id)
    [double]$dxC1 = 0; [uint64]$dummy = 0
    [BenchWin]::Totals($dxPids, [ref]$dxC1, [ref]$dummy)
    $dxCpuPct = [math]::Max(0, (($dxC1 - $dxC0) / $durationSec) * 100.0)
  }

  $y1 = Sample-Sys
  $res = [ordered]@{
    phase = $label
    procs = $s1.procCount
    taskMgrMB = [math]::Round(($ramSamples | Measure-Object -Average).Average, 1)
    totalWsMB = [math]::Round(($wsSamples | Measure-Object -Average).Average, 1)
    commitMB = [math]::Round(($cmSamples | Measure-Object -Average).Average, 1)
    freeRamMB = [math]::Round(($freeSamples | Measure-Object -Average).Average, 0)
    cpuPct = [math]::Round($cpuPct, 1)
    faultsPerSec = [math]::Round($faultsPerSec, 0)
    dxRamMB = [math]::Round(($dxRamSamples | Measure-Object -Average).Average, 1)
    dxCpuPct = [math]::Round($dxCpuPct, 2)
    compMB = [math]::Round($y1.compMB, 1)
    compDeltaMB = [math]::Round($y1.compMB - $y0.compMB, 1)
    diskWriteMB = [math]::Round($y1.diskOutMB - $y0.diskOutMB, 1)
    pagefileMB = $y1.pagefileMB
  }
  Write-Host ("  [{0,-14}] AdmTareas: {1,6:N1} MB | Commit: {2,6:N1} MB | Libre PC: {3,5:N0} MB | CPU: {4,5:N1}% | Faults/s: {5,6:N0} | DX: {6,4:N1} MB ({7:N2}%)" -f `
    $res.phase, $res.taskMgrMB, $res.commitMB, $res.freeRamMB, $res.cpuPct, $res.faultsPerSec, $res.dxRamMB, $res.dxCpuPct)
  Write-Host ("                   Compresion Windows: {0:N0} MB ({1:+0;-0} MB) | Escrito a disco: {2:N1} MB | Pagefile: {3:N0} MB" -f $res.compMB, $res.compDeltaMB, $res.diskWriteMB, $res.pagefileMB)
  return $res
}

function Run-ClientBench($name, $exePath, $argsStr, $includeDx) {
  Stop-AllDiscord
  Write-Host ("`n================ {0} ================" -f $name)
  $tStart = Get-Date
  if ($argsStr) {
    Start-Process -FilePath $exePath -ArgumentList $argsStr
  } else {
    Start-Process -FilePath $exePath
  }

  Start-Sleep -Seconds 6
  $pBoot = Measure-Phase "Arranque" 20 $false ([IntPtr]::Zero) $includeDx

  Start-Sleep -Seconds 4
  $pids = [int[]](Get-Process Discord -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id)
  $hwnd = [BenchWin]::FindDiscordMain($pids)
  if ($hwnd -ne [IntPtr]::Zero) {
    [BenchWin]::ShowWindow($hwnd, 9) | Out-Null
    [BenchWin]::SetForegroundWindow($hwnd) | Out-Null
  }
  Start-Sleep -Seconds 2

  $pVis = Measure-Phase "Visible_Quieto" 20 $false $hwnd $includeDx
  $pScroll = Measure-Phase "Uso_Scroll" 20 $true $hwnd $includeDx

  if ($hwnd -ne [IntPtr]::Zero) {
    [BenchWin]::ShowWindow($hwnd, 6) | Out-Null
  }
  Start-Sleep -Seconds 4
  $pMin = Measure-Phase "Minimizado" 34 $false $hwnd $includeDx

  if ($hwnd -ne [IntPtr]::Zero) {
    [BenchWin]::ShowWindow($hwnd, 9) | Out-Null
    [BenchWin]::SetForegroundWindow($hwnd) | Out-Null
  }
  $pRest = Measure-Phase "Al_Restaurar" 10 $false $hwnd $includeDx

  return [ordered]@{
    name = $name
    hwndFound = ($hwnd -ne [IntPtr]::Zero)
    phases = @($pBoot, $pVis, $pScroll, $pMin, $pRest)
  }
}

$updateExe = Join-Path $env:LOCALAPPDATA "Discord\Update.exe"
$dxExe = Join-Path (Split-Path -Parent $PSScriptRoot) "DiscordX.exe"

$officialRes = Run-ClientBench "Discord Oficial" $updateExe "--processStart Discord.exe" $false
$discordxRes = Run-ClientBench "DiscordX Actual (DXA v21)" $dxExe "" $true

Stop-AllDiscord

$out = [ordered]@{
  timestamp = (Get-Date).ToString("yyyy-MM-dd HH:mm:ss")
  official = $officialRes
  discordx = $discordxRes
  phoenix = [ordered]@{
    name = "Discord Phoenix (Demo, acceso anticipado desde 2026-12-10)"
    note = "Solo cuentas Nitro por ahora; no medido en este PC. Cifra publicada por Discord con 2 cuentas, build de noviembre"
    publishedRamMB = 290
  }
}
$outPath = if ($OutFile) { $OutFile } else { Join-Path $PSScriptRoot "bench-v21-md.json" }
$out | ConvertTo-Json -Depth 6 | Set-Content -Path $outPath -Encoding UTF8
Write-Host ("`nBenchmark completado y guardado en: " + $outPath)
