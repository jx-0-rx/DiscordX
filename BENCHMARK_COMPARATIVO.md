**English** · [Español](BENCHMARK_COMPARATIVO.es.md)

# Current Comparative Report: DiscordX (`DXA v21` Native C++17 — Job Object Isolated) vs. Official Discord vs. Discord Phoenix (Demo)

**Date:** December 11, 2026 (the **3 benchmarks** re-run today, one round per test, on the single native C++17 binary **`DiscordX.exe`**, **`DXA v21`**)<br>
**Test machine:** Windows 11 x64 — AMD Ryzen AI 7 350 w/ Radeon 860M (16 threads, 11.8 GB RAM, 75 Hz)

> [!IMPORTANT]
> **Strict criteria for this report:** it only includes results **measured today** on this same PC and with the **same logged-in account**, using the single native C++17 binary (`DiscordX.exe`, 0 ms CLR, isolated by a **Win32 Job Object** so it does not interfere with a separately installed official Discord). **Discord Phoenix (Demo)** has been available since **December 10** in **early access** (Nitro accounts, no Nitro Basic, and a small percentage of non-Nitro accounts; it is rolling out gradually), but **it has not been measured on this PC**: there are only scattered figures for Discord on Windows (~290 MB with 2 accounts in a November build; ~200 MB in a call with 6 people streaming). The only independent test with a published method we found is on Android (Notebookcheck, Xiaomi 17: 479 vs. 663 MB average, -28%). The rest appears as `Not published`.

> [!NOTE]
> **How to read RAM.** "Task Manager RAM" is `WorkingSetPrivate`, what the *Processes* tab shows; it does not include what Windows keeps compressed in `Memory Compression`. CPU is % of one core. **DXA v21** frees each Discord process when keeping that memory occupied costs more than freeing it, with both costs measured on this PC: no fixed MB threshold and no fixed pass cadence; passes are gated by measured loss versus measured pass/refault cost, and the next wake is adaptive. It protects hot pages with per-process learning (UCB1) from real refaults, tracks trimmed pages per region, and uses 4-thread parallel NVMe pre-reading at `t = 0 ms`. The native neural network **MLP `10 → 16 → 4` (`ZpcCtrl`)** was removed in 21.0.2; DXA v21 decides with measured costs. Scrolling in section 1 is smooth (one wheel turn every 2 s). In a separate 90 s scrolling test, v21 averaged **283 MB** today. In an earlier run, counting compressed memory, Discord at rest used **368 MB with DXA and 903 MB without it** (see `docs/MEDICIONES.md`).

---

## 1. Real Three-Way Benchmark — Daily Use (5 Phases)

Source: `scripts/bench-official-vs-discordx.ps1` → `scripts/bench-v21-md-2026-12-11.json`

| Phase | Metric | **Official Discord** | **DiscordX Current (`DXA v21` C++)** | **Discord Phoenix (Demo)** *(early access, Nitro)* | `DXA v21` vs. Official difference |
| --- | --- | ---: | ---: | ---: | --- |
| **Startup (20 s)** | Task Manager RAM (`WorkingSetPrivate`) | 766.0 MB | **116.0 MB** | Not published | **-650.0 MB (-84.9%)** |
| | Commit (`PrivateUsage`) | 986.3 MB | 1,005.1 MB | Not published | +18.8 MB |
| | PC free RAM | 1,139 MB | **1,840 MB** | Not published | **+701 MB free** *(approx.)* |
| | CPU / Page faults/s | 47.0% / 11,077 f/s | 50.0% / 21,720 f/s | Not published | +3 pts CPU · 2.0× faults · `0.5 MB` to disk |
| **Visible, idle (20 s)** | Task Manager RAM (`WorkingSetPrivate`) | 578.5 MB | **18.7 MB** | ~290 MB *(published, at rest, 2 accounts)* | **-559.8 MB (-96.8%)** |
| | Commit (`PrivateUsage`) | 779.1 MB | **768.7 MB** | Not published | -10.4 MB |
| | PC free RAM | 1,489 MB | **2,091 MB** | Not published | **+602 MB free** *(approx.)* |
| | CPU / Page faults/s | 4.0% / 888 f/s | 9.0% / 11,033 f/s | Not published | +5 pts CPU · 12.4× faults · `0.5 MB` to disk |
| **Use / Scroll (20 s)** | Task Manager RAM (`WorkingSetPrivate`) | 552.1 MB | **12.6 MB** | Not published | **-539.5 MB (-97.7%)** |
| | Commit (`PrivateUsage`) | 744.6 MB | **742.8 MB** | Not published | -1.8 MB |
| | PC free RAM | 1,551 MB | **2,109 MB** | Not published | **+558 MB free** *(approx.)* |
| | CPU / Page faults/s | 4.0% / 744 f/s | 6.0% / 12,382 f/s | Not published | +2 pts CPU · 16.6× faults · `2.2 MB` to disk |
| **Minimized (34 s)** | Task Manager RAM (`WorkingSetPrivate`) | 490.0 MB | **10.9 MB** | Not published | **-479.1 MB (-97.8%)** |
| | Commit (`PrivateUsage`) | 743.3 MB | **741.7 MB** | Not published | -1.6 MB |
| | PC free RAM | 1,647 MB | **2,115 MB** | Not published | **+468 MB free** *(approx.)* |
| | CPU / Page faults/s | 2.0% / 700 f/s | 4.0% / 8,645 f/s | Not published | +2 pts CPU · 12.4× faults · `1.5 MB` to disk |
| **On restore (10 s)** | Task Manager RAM (`WorkingSetPrivate`) | 441.9 MB | **13.9 MB** | Not published | **-428.0 MB (-96.9%)** |
| | Commit (`PrivateUsage`) | 759.6 MB | 762.0 MB | Not published | +2.4 MB |
| | PC free RAM | 1,726 MB | **2,122 MB** | Not published | **+396 MB free** *(approx.)* |
| | CPU / Page faults/s | 2.0% / 678 f/s | 3.0% / 8,458 f/s | Not published | +1 pts CPU · 12.5× faults · `0.1 MB` to disk |
| **`DiscordX.exe` overhead** | Own RAM (`WorkingSetPrivate`) | — | **0.4 – 0.5 MB** *(own CPU: 2–3%)* | — | Single native C++17 binary (0 ms CLR) |
| **Isolation and compatibility** | Status | Available today | **Available today (Job Object)** | Early access since Dec 10 (Nitro) | Does not touch a separately open official Discord; Krisp/Overlay/Go Live unchanged |

> Section 1 is a separate run from the at-rest table in [docs/MEDICIONES.md](docs/MEDICIONES.md); use each table within its own test.

### Discord compressed memory (not the whole PC)

| Measurement | Without DiscordX | With DiscordX |
| --- | ---: | ---: |
| Real RAM at rest | 833 MB | 371 MB |
| Task Manager RAM | 594 MB | 35 MB |
| Windows-compressed memory (real RAM - Task Manager RAM) | 239 MB | 336 MB |

Data from `docs/MEDICIONES.md`, one run at rest. It is the compressed memory Windows keeps for Discord, not the whole-PC `Memory Compression` process.

---

## 2. Extreme Stress Benchmark A/B (Official vs. `DXA v21` C++)

Source: `scripts/bench-stress-ab.ps1` → `scripts/bench-v21-stress-ab-2026-12-11.json`<br>
**Load applied simultaneously to both clients:** **8 CPU threads at 100%** + **500 MB real RAM ballast** + **continuous scroll bursts** + **scheduler jitter (target `5.0 ms`)**.

| Phase under extreme stress | Metric | **Official Discord** | **DiscordX Current (`DXA v21` C++)** | `DXA v21` vs. Official difference |
| --- | --- | ---: | ---: | --- |
| **Active under stress** | Task Manager RAM (Mean / Peak) | 582.0 / 635.6 MB | **14.9 / 22.3 MB** | **-567.1 MB (-97.4%) · peak < 23 MB** |
| | Commit | 776.0 MB | 789.6 MB | +13.6 MB |
| | **Minimum free PC RAM** | 914 MB | **1,336 MB** | **+422 MB free under load** *(approx.)* |
| | Discord CPU / Page faults/s | 9.5% / 992 f/s | 14.3% / 18,630 f/s | +4.8 pts CPU · 18.8× faults · Windows compression CPU: 31.7% vs. 1.5% |
| | Scheduler jitter (Mean / Max) | 10.62 / 11.56 ms | 10.60 / 11.09 ms | Same under 8 saturated threads |
| **Minimized under stress** | Task Manager RAM | 563.9 MB | **16.6 MB** | **-547.3 MB (-97.1%)** |
| | Commit | 754.9 MB | 773.3 MB | +18.4 MB |
| | **PC free RAM** | 954 MB | **1,508 MB** | **+554 MB free** *(approx.)* |
| | Discord CPU | 2.5% | 4.0% | +1.5 pts CPU · Windows compression CPU: 11.3% vs. 0.2% |
| **Restore under 8 threads** | Task Manager RAM | 556.5 MB | **38.0 MB** | **-518.5 MB (-93.2%)** |
| | CPU / Page faults/s | 6.1% / 1,195 f/s | 17.0% / 21,562 f/s | +10.9 pts CPU · 18.0× faults · Windows compression CPU: 39.9% vs. 0.0% |
| **System (whole test)** | Written to disk | `0.1 MB` | `8.6 MB` | Whole-PC figures |

---

## 3. Startup (Full PID Close), UI Queue Response and Network Benchmark (Official vs. `DXA v21` C++)

Source: `scripts/bench-latency-boot-net.ps1` → `scripts/bench-v21-latency-boot-net-2026-12-11.json`<br>
**Methodology:** forced full close of all PIDs (`Discord`, `DiscordX`, `Update`, `DiscordPTB`, `DiscordCanary`) before each round; 2 startup rounds + 15 clicks + 12 button/modal opens (`Ctrl+G` GIFs, `Ctrl+P` Pins, `Ctrl+,` Settings, `Ctrl+I` Inbox) + 8 channel switches/message loads (`Alt+Down` + `PageUp`) + 20 ICMP pings to `discord.com` + a loaded download/upload test (`speed.cloudflare.com`). *(Note: run without Administrator privileges, so startup reflects a full process close with a warm Windows cache under equal conditions.)*

**What the UI rows measure:** the click, modal and message figures come from `SendMessageTimeoutW(hwnd, WM_NULL, ...)`. They measure how quickly Discord's Win32 message queue answers, not Chromium's paint/render time. They are useful for comparing queue responsiveness, but the end-to-end interaction measurement in `docs/MEDICIONES.md` (first response after 40 s idle: 24 ms vs 44 ms) is the more reliable perceived-latency figure.

**Startup caveat:** DiscordX launches `app-*/Discord.exe` directly, with its Chromium flags and a 4-thread file prewarm; Official is launched through `Update.exe --processStart`. Part of the ~390 ms window advantage comes from skipping Update.exe/Squirrel on open. The tradeoff is that DiscordX's direct launch does not trigger Squirrel's updater when it opens.

| Category | Metric | **Official Discord** | **DiscordX (`DXA v21` C++)** | `DXA v21` vs. Official difference |
| --- | --- | ---: | ---: | --- |
| **Startup (PIDs closed)** | First process created (2-round mean) | 399 ms *(445 / 353)* | **120 ms** *(137 / 103)* | **-69.9% faster** |
| | **Visible window (2-round mean)** | 1,280 ms *(1,352 / 1,207)* | **891 ms** *(893 / 889)* | **-30.4% faster (-389 ms)** |
| **UI queue response (WM_NULL)** | **Single-click response** (Mean / P95) | 1.15 / 1.36 ms | **0.19 / 1.30 ms** | Same P95 · ~1 ms difference, imperceptible |
| | **Button / modal latency** (Mean / P95) | 0.15 / 0.28 ms | **0.15 / 0.26 ms** | Same |
| | **Message load / channel switch** (Mean / P95) | 2.99 / 21.04 ms | **0.39 / 0.48 ms** | One isolated 21 ms spike in Official · equal medians (0.43 / 0.37 ms) |
| | **Interaction queue response** (Mean / P95) | 1.50 / 20.90 ms | **0.19 / 0.35 ms** | The same spike · equal medians (0.21 / 0.20 ms) |
| **Usage after test** | Task Manager RAM (`WorkingSetPrivate`) | 811.5 MB | **29.0 MB** | **-782.5 MB (-96.4%)** |
| **Network and connectivity** | **Network use browsing Discord** (Down / Up) | 0.607 / 0.195 Mbps | **0.138 / 0.129 Mbps** | Depends on loaded content (< 1 Mbps) |
| | **Mean ping to `discord.com`** (20 samples) | 10.05 ms *(10–11)* | **10.50 ms** *(9–11)* | No network degradation |
| | **Mean jitter (`discord.com`)** | 0.05 ms | **0.79 ms** | Connection variation (< 0.8 ms) |
| | **Loaded download ping** *(while downloading)* | 8.86 ms *(92.57 Mbps)* | **9.00 ms** *(159.91 Mbps)* | Connection variation |
| | **Loaded upload ping** *(while uploading)* | 8.80 ms *(63.11 Mbps)* | **9.50 ms** *(45.97 Mbps)* | Connection variation |

*\*The raw upload speed variation in a 2 MB window depends on momentary ISP/Cloudflare traffic, not Discord; DXA does not touch the network, so ping and jitter do not depend on it either.*
