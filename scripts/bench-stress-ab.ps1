param([string]$OutFile = "")
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Diagnostics;
using System.Threading;
using System.Runtime.InteropServices;

public static class ExtremeStress {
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

  private static volatile bool stopStress = false;
  private static Thread[] workers;
  private static byte[][] memBallast;

  public static void StartHeavyLoad(int threads, int ballastMB) {
    stopStress = false;

    memBallast = new byte[ballastMB][];
    for (int i = 0; i < ballastMB; i++) {
      byte[] b = new byte[1024 * 1024];
      for (int k = 0; k < b.Length; k += 4096) b[k] = (byte)(i & 0xFF);
      memBallast[i] = b;
    }
    workers = new Thread[threads];
    for (int i = 0; i < threads; i++) {
      workers[i] = new Thread(() => {
        double x = 1.0001;
        while (!stopStress) {
          for (int k = 0; k < 50000; k++) x = Math.Sqrt(x * 1.000001 + 0.123456);
        }
      });
      workers[i].IsBackground = true;
      workers[i].Priority = ThreadPriority.BelowNormal;
      workers[i].Start();
    }
  }

  public static void StopHeavyLoad() {
    stopStress = true;
    if (workers != null) {
      foreach (var t in workers) { try { t.Join(500); } catch {} }
      workers = null;
    }
    memBallast = null;
    GC.Collect();
  }

  public static void MeasureJitter(int samples, out double avgJitterMs, out double maxJitterMs) {
    var sw = new Stopwatch();
    double sum = 0;
    double max = 0;
    for (int i = 0; i < samples; i++) {
      sw.Restart();
      Thread.Sleep(5);
      sw.Stop();
      double jitter = Math.Abs(sw.Elapsed.TotalMilliseconds - 5.0);
      sum += jitter;
      if (jitter > max) max = jitter;
    }
    avgJitterMs = sum / samples;
    maxJitterMs = max;
  }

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

  public static void BurstScroll(IntPtr h, int count) {
    RECT rc;
    if (!GetWindowRect(h, out rc)) return;
    int cx = (rc.L + rc.R) / 2;
    int cy = (rc.T + rc.B) / 2;
    SetCursorPos(cx, cy);
    for (int i = 0; i < count; i++) {
      mouse_event(0x0800, 0, 0, (i % 2 == 0) ? -480 : 480, UIntPtr.Zero);
      Thread.Sleep(60);
    }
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

function Stop-All {
  [ExtremeStress]::StopHeavyLoad()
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
function Sample-Mem {
  $ps = @(Get-Process Discord -ErrorAction SilentlyContinue)
  $perf = @(Get-CimInstance Win32_PerfFormattedData_PerfProc_Process -Filter "Name like 'Discord%'" -ErrorAction SilentlyContinue | Where-Object { $_.Name -notlike 'DiscordX*' })
  $privWS = if ($perf) { ($perf | Measure-Object -Property WorkingSetPrivate -Sum).Sum / 1MB } else { 0 }
  $commit = if ($ps) { ($ps | Measure-Object -Property PrivateMemorySize64 -Sum).Sum / 1MB } else { 0 }
  return @{
    pids = [int[]]($ps | Select-Object -ExpandProperty Id)
    taskMgrMB = [math]::Round($privWS, 1)
    commitMB = [math]::Round($commit, 1)
    freeRamMB = [math]::Round([ExtremeStress]::GetAvailRamMB(), 0)
  }
}

function Run-StressSuite($label, $exe, $argsStr) {
  Stop-All
  Write-Host ("`n=== ESTRES EXTREMO: {0} ===" -f $label)
  if ($argsStr) { Start-Process -FilePath $exe -ArgumentList $argsStr } else { Start-Process -FilePath $exe }
  Start-Sleep -Seconds 32

  $sInit = Sample-Mem
  $hwnd = [ExtremeStress]::FindDiscordMain($sInit.pids)
  if ($hwnd -ne [IntPtr]::Zero) {
    [ExtremeStress]::ShowWindow($hwnd, 9) | Out-Null
    [ExtremeStress]::SetForegroundWindow($hwnd) | Out-Null
  }
  Start-Sleep -Seconds 3

  $y0 = Sample-Sys
  [ExtremeStress]::StartHeavyLoad(8, 500)
  Start-Sleep -Seconds 2

  $s0 = Sample-Mem
  [double]$c0 = 0; [uint64]$f0 = 0
  [ExtremeStress]::Totals($s0.pids, [ref]$c0, [ref]$f0)
  $ramList = @(); $cmList = @(); $freeList = @()
  for ($i = 0; $i -lt 8; $i++) {
    if ($hwnd -ne [IntPtr]::Zero) { [ExtremeStress]::BurstScroll($hwnd, 6) }
    Start-Sleep -Seconds 1
    $sm = Sample-Mem
    $ramList += $sm.taskMgrMB; $cmList += $sm.commitMB; $freeList += $sm.freeRamMB
  }
  $s1 = Sample-Mem
  [double]$c1 = 0; [uint64]$f1 = 0
  [ExtremeStress]::Totals($s1.pids, [ref]$c1, [ref]$f1)
  $activeCpu = [math]::Round((($c1 - $c0) / 11.0) * 100.0, 1)
  $activeFps = [math]::Round(($f1 - $f0) / 11.0, 0)
  [double]$jitAvg = 0; [double]$jitMax = 0
  [ExtremeStress]::MeasureJitter(30, [ref]$jitAvg, [ref]$jitMax)

  $activeAvgRam = [math]::Round(($ramList | Measure-Object -Average).Average, 1)
  $activePeakRam = [math]::Round(($ramList | Measure-Object -Maximum).Maximum, 1)
  $activeAvgCm = [math]::Round(($cmList | Measure-Object -Average).Average, 1)
  $activeMinFree = [math]::Round(($freeList | Measure-Object -Minimum).Minimum, 0)

  Write-Host ("  [ACTIVO BAJO ESTRES] RAM AdmTareas: {0} MB (pico {1} MB) | Commit: {2} MB | Libre PC min: {3} MB | CPU Discord: {4}% | Faults/s: {5} | Jitter audio: {6:N2} ms (max {7:N2} ms)" -f `
    $activeAvgRam, $activePeakRam, $activeAvgCm, $activeMinFree, $activeCpu, $activeFps, $jitAvg, $jitMax)

  if ($hwnd -ne [IntPtr]::Zero) { [ExtremeStress]::ShowWindow($hwnd, 6) | Out-Null }
  Start-Sleep -Seconds 5
  $m0 = Sample-Mem
  [double]$mc0 = 0; [uint64]$mf0 = 0
  [ExtremeStress]::Totals($m0.pids, [ref]$mc0, [ref]$mf0)
  Start-Sleep -Seconds 12
  $m1 = Sample-Mem
  [double]$mc1 = 0; [uint64]$mf1 = 0
  [ExtremeStress]::Totals($m1.pids, [ref]$mc1, [ref]$mf1)
  $bgCpu = [math]::Round((($mc1 - $mc0) / 12.0) * 100.0, 1)
  $bgFps = [math]::Round(($mf1 - $mf0) / 12.0, 0)
  Write-Host ("  [MINIMIZADO ESTRES ] RAM AdmTareas: {0} MB | Commit: {1} MB | Libre PC: {2} MB | CPU Discord: {3}% | Faults/s: {4}" -f `
    $m1.taskMgrMB, $m1.commitMB, $m1.freeRamMB, $bgCpu, $bgFps)

  $r0 = Sample-Mem
  [double]$rc0 = 0; [uint64]$rf0 = 0
  [ExtremeStress]::Totals($r0.pids, [ref]$rc0, [ref]$rf0)
  if ($hwnd -ne [IntPtr]::Zero) {
    [ExtremeStress]::ShowWindow($hwnd, 9) | Out-Null
    [ExtremeStress]::SetForegroundWindow($hwnd) | Out-Null
  }
  Start-Sleep -Seconds 8
  $r1 = Sample-Mem
  [double]$rc1 = 0; [uint64]$rf1 = 0
  [ExtremeStress]::Totals($r1.pids, [ref]$rc1, [ref]$rf1)
  $restCpu = [math]::Round((($rc1 - $rc0) / 8.0) * 100.0, 1)
  $restFps = [math]::Round(($rf1 - $rf0) / 8.0, 0)
  Write-Host ("  [RESTAURAR ESTRES  ] RAM AdmTareas: {0} MB | Commit: {1} MB | CPU Discord: {2}% | Faults/s: {3}" -f `
    $r1.taskMgrMB, $r1.commitMB, $restCpu, $restFps)

  $y1 = Sample-Sys
  [ExtremeStress]::StopHeavyLoad()
  Write-Host ("  [SISTEMA           ] Compresion Windows: {0:N0} MB ({1:+0;-0} MB) | Escrito a disco: {2:N1} MB | Pagefile: {3:N0} MB" -f $y1.compMB, ($y1.compMB - $y0.compMB), ($y1.diskOutMB - $y0.diskOutMB), $y1.pagefileMB)
  return [ordered]@{
    system = [ordered]@{ compMB=[math]::Round($y1.compMB,1); compDeltaMB=[math]::Round($y1.compMB - $y0.compMB,1); diskWriteMB=[math]::Round($y1.diskOutMB - $y0.diskOutMB,1); pagefileMB=$y1.pagefileMB }
    name = $label
    activeStress = [ordered]@{
      avgRamMB=$activeAvgRam; peakRamMB=$activePeakRam; commitMB=$activeAvgCm; minFreePCMB=$activeMinFree;
      cpuPct=$activeCpu; faultsPerSec=$activeFps; jitterAvgMs=[math]::Round($jitAvg,2); jitterMaxMs=[math]::Round($jitMax,2)
    }
    bgStress = [ordered]@{
      ramMB=$m1.taskMgrMB; commitMB=$m1.commitMB; freePCMB=$m1.freeRamMB; cpuPct=$bgCpu; faultsPerSec=$bgFps
    }
    restoreStress = [ordered]@{
      ramMB=$r1.taskMgrMB; commitMB=$r1.commitMB; cpuPct=$restCpu; faultsPerSec=$restFps
    }
  }
}

$updateExe = Join-Path $env:LOCALAPPDATA "Discord\Update.exe"
$dxExe = Join-Path (Split-Path -Parent $PSScriptRoot) "DiscordX.exe"

$resOff = Run-StressSuite "Discord Oficial" $updateExe "--processStart Discord.exe"
$resDx = Run-StressSuite "DiscordX Actual (DXA v21)" $dxExe ""

Stop-All
$outPath = if ($OutFile) { $OutFile } else { Join-Path $PSScriptRoot "bench-stress-ab-results.json" }
[ordered]@{
  timestamp = (Get-Date).ToString("yyyy-MM-dd HH:mm:ss")
  load = "8 hilos CPU + 500 MB lastre RAM + rafagas de scroll"
  official = $resOff
  discordx = $resDx
} | ConvertTo-Json -Depth 6 | Set-Content -Path $outPath -Encoding UTF8
Write-Host ("`nEstres extremo A/B guardado en: " + $outPath)
