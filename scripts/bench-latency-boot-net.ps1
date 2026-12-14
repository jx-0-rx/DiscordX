param(
  [string]$OutJson = (Join-Path $PSScriptRoot "bench-v21-latency-boot-net.json")
)

$ErrorActionPreference = "Continue"

Add-Type @"
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
public static class LatProbe {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int X, int Y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint dwFlags, int dx, int dy, int dwData, UIntPtr dwExtraInfo);
  [DllImport("user32.dll")] public static extern void keybd_event(byte bVk, byte bScan, uint dwFlags, UIntPtr dwExtraInfo);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
  [DllImport("user32.dll", SetLastError = true)]
  public static extern IntPtr SendMessageTimeoutW(IntPtr hWnd, uint Msg, UIntPtr wParam, IntPtr lParam, uint fuFlags, uint uTimeout, out UIntPtr lpdwResult);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

  public static double ProbeUiQueueMs(IntPtr hWnd) {
    UIntPtr res;
    var sw = Stopwatch.StartNew();
    SendMessageTimeoutW(hWnd, 0x0000 /* WM_NULL */, UIntPtr.Zero, IntPtr.Zero, 0x0002 /* SMTO_ABORTIFHUNG */, 2000, out res);
    sw.Stop();
    return sw.Elapsed.TotalMilliseconds;
  }
  public static void ClickAt(int x, int y) {
    SetCursorPos(x, y);
    mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(15);
    mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
  }
  public static void ScrollAt(int x, int y, int delta) {
    SetCursorPos(x, y);
    mouse_event(0x0800, 0, 0, delta, UIntPtr.Zero);
  }
  public static void Tap(byte vk) {
    keybd_event(vk, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(20);
    keybd_event(vk, 0, 2, UIntPtr.Zero);
  }
  public static void Combo2(byte mod, byte vk) {
    keybd_event(mod, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(20);
    keybd_event(vk, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(20);
    keybd_event(vk, 0, 2, UIntPtr.Zero);
    keybd_event(mod, 0, 2, UIntPtr.Zero);
  }
  public static void Combo3(byte m1, byte m2, byte vk) {
    keybd_event(m1, 0, 0, UIntPtr.Zero);
    keybd_event(m2, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(20);
    keybd_event(vk, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(20);
    keybd_event(vk, 0, 2, UIntPtr.Zero);
    keybd_event(m2, 0, 2, UIntPtr.Zero);
    keybd_event(m1, 0, 2, UIntPtr.Zero);
  }
}
"@

function Kill-AllDiscordPids {
  $targets = @("Discord", "DiscordX", "Update", "DiscordPTB", "DiscordCanary")
  for ($pass = 0; $pass -lt 3; $pass++) {
    $procs = Get-Process -Name $targets -ErrorAction SilentlyContinue
    if (-not $procs) { break }
    $procs | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
  }
  Start-Sleep -Seconds 2
}

function Get-DiscordMainHwnd {
  $procs = Get-Process Discord -ErrorAction SilentlyContinue
  foreach ($p in $procs) {
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { return $p.MainWindowHandle }
  }
  return [IntPtr]::Zero
}

function Get-NetInterfaceBytes {
  $nics = Get-CimInstance Win32_PerfRawData_Tcpip_NetworkInterface -ErrorAction SilentlyContinue
  $rx = [uint64]0; $tx = [uint64]0
  foreach ($n in $nics) {
    $rx += [uint64]$n.BytesReceivedPersec
    $tx += [uint64]$n.BytesSentPersec
  }
  return @{ rx = $rx; tx = $tx }
}

function Measure-PingAndJitter([string]$targetHost = "discord.com", [int]$count = 15) {
  $ping = New-Object System.Net.NetworkInformation.Ping
  $rtts = New-Object System.Collections.Generic.List[double]
  for ($i = 0; $i -lt $count; $i++) {
    try {
      $rep = $ping.Send($targetHost, 1500)
      if ($rep.Status -eq [System.Net.NetworkInformation.IPStatus]::Success) {
        $rtts.Add([double]$rep.RoundtripTime)
      }
    } catch {}
    Start-Sleep -Milliseconds 120
  }
  $ping.Dispose()
  if ($rtts.Count -eq 0) { return @{ avg_ms = 0; min_ms = 0; max_ms = 0; jitter_ms = 0; samples = 0 } }
  $avg = ($rtts | Measure-Object -Average).Average
  $min = ($rtts | Measure-Object -Minimum).Minimum
  $max = ($rtts | Measure-Object -Maximum).Maximum
  $diffs = @()
  for ($i = 1; $i -lt $rtts.Count; $i++) { $diffs += [math]::Abs($rtts[$i] - $rtts[$i - 1]) }
  $jitter = if ($diffs.Count -gt 0) { ($diffs | Measure-Object -Average).Average } else { 0.0 }
  return @{
    avg_ms = [math]::Round($avg, 2)
    min_ms = [math]::Round($min, 2)
    max_ms = [math]::Round($max, 2)
    jitter_ms = [math]::Round($jitter, 2)
    samples = $rtts.Count
  }
}

function Measure-LoadedPingAndSpeed {
  # Download speed + download-loaded ping (5 MB Cloudflare speed endpoint)
  $dlPingList = New-Object System.Collections.Generic.List[double]
  $dlJob = Start-Job -ScriptBlock {
    $wc = New-Object System.Net.WebClient
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    try {
      $data = $wc.DownloadData("https://speed.cloudflare.com/__down?bytes=5000000")
      $sw.Stop()
      return @{ bytes = $data.Length; sec = $sw.Elapsed.TotalSeconds }
    } catch {
      return @{ bytes = 0; sec = 1.0 }
    } finally { $wc.Dispose() }
  }
  $ping = New-Object System.Net.NetworkInformation.Ping
  while ($dlJob.State -eq "Running" -and $dlPingList.Count -lt 12) {
    try {
      $rep = $ping.Send("1.1.1.1", 1000)
      if ($rep.Status -eq [System.Net.NetworkInformation.IPStatus]::Success) { $dlPingList.Add([double]$rep.RoundtripTime) }
    } catch {}
    Start-Sleep -Milliseconds 100
  }
  $dlRes = Receive-Job -Job $dlJob -Wait
  Remove-Job -Job $dlJob -Force -ErrorAction SilentlyContinue
  $dlMbps = if ($dlRes.sec -gt 0 -and $dlRes.bytes -gt 0) { [math]::Round(($dlRes.bytes * 8.0) / ($dlRes.sec * 1e6), 2) } else { 0.0 }
  $dlPingAvg = if ($dlPingList.Count -gt 0) { [math]::Round(($dlPingList | Measure-Object -Average).Average, 2) } else { 0.0 }

  # Upload speed + upload-loaded ping (2 MB payload to Cloudflare speed endpoint)
  $ulPingList = New-Object System.Collections.Generic.List[double]
  $ulJob = Start-Job -ScriptBlock {
    $wc = New-Object System.Net.WebClient
    $payload = New-Object byte[] (2 * 1024 * 1024)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    try {
      $wc.UploadData("https://speed.cloudflare.com/__up", "POST", $payload) | Out-Null
      $sw.Stop()
      return @{ bytes = $payload.Length; sec = $sw.Elapsed.TotalSeconds }
    } catch {
      return @{ bytes = 0; sec = 1.0 }
    } finally { $wc.Dispose() }
  }
  while ($ulJob.State -eq "Running" -and $ulPingList.Count -lt 12) {
    try {
      $rep = $ping.Send("1.1.1.1", 1000)
      if ($rep.Status -eq [System.Net.NetworkInformation.IPStatus]::Success) { $ulPingList.Add([double]$rep.RoundtripTime) }
    } catch {}
    Start-Sleep -Milliseconds 100
  }
  $ulRes = Receive-Job -Job $ulJob -Wait
  Remove-Job -Job $ulJob -Force -ErrorAction SilentlyContinue
  $ping.Dispose()
  $ulMbps = if ($ulRes.sec -gt 0 -and $ulRes.bytes -gt 0) { [math]::Round(($ulRes.bytes * 8.0) / ($ulRes.sec * 1e6), 2) } else { 0.0 }
  $ulPingAvg = if ($ulPingList.Count -gt 0) { [math]::Round(($ulPingList | Measure-Object -Average).Average, 2) } else { 0.0 }

  return @{
    down_mbps = $dlMbps
    up_mbps = $ulMbps
    down_loaded_ping_ms = $dlPingAvg
    up_loaded_ping_ms = $ulPingAvg
  }
}

function Run-FullLatencySuite([string]$name, [string]$exePath, [string[]]$exeArgs) {
  Write-Output ("=== " + $name + " ===")
  Kill-AllDiscordPids

  # 1. Boot measurement after killing ALL PIDs (2 clean rounds)
  $bootFirst = @(); $bootWin = @()
  for ($r = 1; $r -le 2; $r++) {
    Kill-AllDiscordPids
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    if ($exeArgs -and $exeArgs.Count -gt 0) {
      Start-Process -FilePath $exePath -ArgumentList $exeArgs
    } else {
      Start-Process -FilePath $exePath
    }
    $tProc = -1; $tWin = -1
    while ($sw.ElapsedMilliseconds -lt 20000) {
      $dp = Get-Process Discord -ErrorAction SilentlyContinue
      if ($dp -and $tProc -lt 0) { $tProc = $sw.ElapsedMilliseconds }
      if ($dp) {
        foreach ($p in $dp) {
          if ($p.MainWindowHandle -ne [IntPtr]::Zero -and $tWin -lt 0) { $tWin = $sw.ElapsedMilliseconds }
        }
      }
      if ($tWin -gt 0) { break }
      Start-Sleep -Milliseconds 15
    }
    $bootFirst += $tProc
    $bootWin += $tWin
    Write-Output ("  Boot R" + $r + ": first_proc=" + $tProc + "ms | window_visible=" + $tWin + "ms")
    if ($r -lt 2) { Start-Sleep -Seconds 2 }
  }

  # Wait 16s for UI hydration + DXA ramp
  Start-Sleep -Seconds 16
  $hwnd = Get-DiscordMainHwnd
  if ($hwnd -eq [IntPtr]::Zero) { throw ("No Discord window for " + $name) }
  [LatProbe]::ShowWindow($hwnd, 9) | Out-Null
  [LatProbe]::SetForegroundWindow($hwnd) | Out-Null
  Start-Sleep -Milliseconds 400
  [LatProbe]::Combo3(0x11, 0x12, 0x28) # Enter first server
  Start-Sleep -Milliseconds 800

  $rect = New-Object LatProbe+RECT
  [LatProbe]::GetWindowRect($hwnd, [ref]$rect) | Out-Null
  $cx = [int]($rect.Left + ($rect.Right - $rect.Left) * 0.62)
  $cy = [int]($rect.Top + ($rect.Bottom - $rect.Top) * 0.52)

  # Start tracking Discord network Mbps during active browsing
  $netStart = Get-NetInterfaceBytes
  $netSw = [System.Diagnostics.Stopwatch]::StartNew()

  # 2. UI queue response (WM_NULL probe), not Chromium paint latency: 15 clicks + immediate WM_NULL UI thread roundtrip
  $clickLats = @()
  for ($i = 0; $i -lt 15; $i++) {
    $swC = [System.Diagnostics.Stopwatch]::StartNew()
    [LatProbe]::ClickAt($cx, $cy)
    $q = [LatProbe]::ProbeUiQueueMs($hwnd)
    $swC.Stop()
    $clickLats += $q
    Start-Sleep -Milliseconds 120
  }

  # 3. Button / modal queue response (WM_NULL probe, not paint latency): GIF picker Ctrl+G, Pinned Ctrl+P, Settings Ctrl+,
  $btnLats = @()
  $combos = @(
    @{ mod = 0x11; vk = 0x47 }, # Ctrl+G
    @{ mod = 0x11; vk = 0x50 }, # Ctrl+P
    @{ mod = 0x11; vk = 0xBC }, # Ctrl+,
    @{ mod = 0x11; vk = 0x49 }  # Ctrl+I
  )
  for ($round = 0; $round -lt 3; $round++) {
    foreach ($c in $combos) {
      [LatProbe]::Combo2([byte]$c.mod, [byte]$c.vk)
      Start-Sleep -Milliseconds 60
      $btnLats += [LatProbe]::ProbeUiQueueMs($hwnd)
      Start-Sleep -Milliseconds 250
      [LatProbe]::Tap(0x1B) # Esc
      Start-Sleep -Milliseconds 180
    }
  }

  # 4. Message load / channel switch queue response (Alt+Down + PageUp + WM_NULL probe; not Chromium render time)
  $msgLoadLats = @()
  $perceivedLats = @()
  for ($i = 0; $i -lt 8; $i++) {
    [LatProbe]::Combo2(0x12, 0x28) # Alt+Down (switch channel)
    Start-Sleep -Milliseconds 120
    $swM = [System.Diagnostics.Stopwatch]::StartNew()
    $q1 = [LatProbe]::ProbeUiQueueMs($hwnd)
    [LatProbe]::ScrollAt($cx, $cy, 840)
    [LatProbe]::Tap(0x21) # PageUp
    $q2 = [LatProbe]::ProbeUiQueueMs($hwnd)
    $swM.Stop()
    $msgLoadLats += ($q1 + $q2)
    $perceivedLats += $q1
    $perceivedLats += $q2
    Start-Sleep -Milliseconds 350
  }

  # Finish Discord browsing network Mbps measurement
  $netSw.Stop()
  $netEnd = Get-NetInterfaceBytes
  $dtNet = [math]::Max(0.5, $netSw.Elapsed.TotalSeconds)
  $browseRxMbps = [math]::Round((($netEnd.rx - $netStart.rx) * 8.0) / ($dtNet * 1e6), 3)
  $browseTxMbps = [math]::Round((($netEnd.tx - $netStart.tx) * 8.0) / ($dtNet * 1e6), 3)

  # 5. Ping & Jitter to discord.com while Discord is running
  $pingStats = Measure-PingAndJitter "discord.com" 20
  # 6. Loaded download/upload ping & Mbps while Discord is running
  $loadNet = Measure-LoadedPingAndSpeed

  # Sample RAM right after test
  $perf = Get-CimInstance Win32_PerfFormattedData_PerfProc_Process -Filter "Name LIKE 'Discord%'"
  $dProcs = @($perf | Where-Object { $_.Name -like 'Discord*' -and $_.Name -notlike 'DiscordX*' })
  $ramMB = [math]::Round((($dProcs | Measure-Object -Property WorkingSetPrivate -Sum).Sum) / 1MB, 1)

  function CalcStats($arr) {
    $s = $arr | Sort-Object
    $n = $s.Count
    return @{
      avg_ms = [math]::Round(($s | Measure-Object -Average).Average, 2)
      p50_ms = [math]::Round($s[[int]($n / 2)], 2)
      p95_ms = [math]::Round($s[[int]([math]::Min($n - 1, [math]::Floor($n * 0.95)))], 2)
      max_ms = [math]::Round($s[$n - 1], 2)
    }
  }

  $res = @{
    client = $name
    boot_first_proc_avg_ms = [math]::Round(($bootFirst | Measure-Object -Average).Average, 0)
    boot_window_visible_avg_ms = [math]::Round(($bootWin | Measure-Object -Average).Average, 0)
    boot_window_rounds_ms = $bootWin
    ram_after_test_mb = $ramMB
    click_latency = (CalcStats $clickLats)
    button_modal_latency = (CalcStats $btnLats)
    message_load_latency = (CalcStats $msgLoadLats)
    perceived_ui_latency = (CalcStats $perceivedLats)
    discord_browse_down_mbps = $browseRxMbps
    discord_browse_up_mbps = $browseTxMbps
    ping_discord_com = $pingStats
    loaded_network = $loadNet
  }
  return $res
}

$updExe = Join-Path $env:LOCALAPPDATA "Discord\Update.exe"
$dxExe  = Join-Path (Split-Path -Parent $PSScriptRoot) "DiscordX.exe"

$resOf = Run-FullLatencySuite "Discord Oficial" $updExe @("--processStart", "Discord.exe")
$resDx = Run-FullLatencySuite "DiscordX (DXA v21 Nativo C++)" $dxExe @()

Kill-AllDiscordPids

$out = @{
  timestamp = (Get-Date).ToString("o")
  note = "Todos los PIDs de Discord/Update/DiscordX cerrados antes de cada ronda. IS_ADMIN=" + ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
  metric_note = "click_latency, button_modal_latency, message_load_latency and perceived_ui_latency are SendMessageTimeoutW(WM_NULL) Win32 queue responses, not Chromium paint/render latency. Use docs/MEDICIONES first-response figures for end-to-end perceived latency."
  startup_note = "DiscordX launches app-*/Discord.exe directly with its Chromium flags and 4-thread file prewarm; Official is launched through Update.exe --processStart. Part of the startup difference comes from skipping Update.exe/Squirrel on open."
  oficial = $resOf
  discordx = $resDx
}
$out | ConvertTo-Json -Depth 6 | Set-Content -Path $OutJson -Encoding UTF8
Write-Output ("SAVED_JSON=" + $OutJson)
Write-Output ($out | ConvertTo-Json -Depth 5)
