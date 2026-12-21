#define DXA_SIN_PROTECCION
// DiscordX native launcher (C++17/Win32). Opens the official Discord in an
// isolated profile and trims its working set without a .NET runtime.

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif

#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <iphlpapi.h>
#include <winternl.h>
#include <winhttp.h>
#include <commctrl.h>
#include <wintrust.h>
#include <softpub.h>
#include <shlwapi.h>
#include <winver.h>
#include <wincrypt.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <thread>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

typedef LONG (NTAPI *PFN_NtUnlockVirtualMemory)(HANDLE, PVOID*, PSIZE_T, ULONG);
static PFN_NtUnlockVirtualMemory pNtUnlockVirtualMemory = nullptr;

// Read the version from the executable's VERSIONINFO so the tray, monitor and
// --version never show a hand-written stale value.
static std::wstring GetAppVersion() {
  wchar_t path[MAX_PATH] = {};
  if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return L"";
  DWORD size = GetFileVersionInfoSizeW(path, nullptr);
  if (!size) return L"";
  std::vector<BYTE> data(size);
  if (!GetFileVersionInfoW(path, 0, size, data.data())) return L"";
  VS_FIXEDFILEINFO* info = nullptr;
  UINT len = 0;
  if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<LPVOID*>(&info), &len) || !info) return L"";
  wchar_t out[32] = {};
  swprintf(out, 32, L"%u.%u.%u",
           HIWORD(info->dwProductVersionMS), LOWORD(info->dwProductVersionMS),
           HIWORD(info->dwProductVersionLS));
  return out;
}

static bool g_english = false;
static const wchar_t* Tr(const wchar_t* es, const wchar_t* en) {
  return g_english ? en : es;
}

static constexpr DWORD WM_TRAYICON = WM_APP + 1;
static constexpr DWORD WM_UPDATE_EVENT = WM_APP + 2;
static constexpr DWORD WM_UPDATE_COMMAND = WM_APP + 3;
static constexpr UINT_PTR TIMER_DXA = 1;
static constexpr UINT_PTR TIMER_UPDATE = 2;
static constexpr UINT_PTR TIMER_TEMP_CLEANUP = 3;

static constexpr int IDM_OPEN = 1001;
static constexpr int IDM_MONITOR = 1002;
static constexpr int IDM_TOGGLE_DXA = 1003;
static constexpr int IDM_TOGGLE_COUPLED = 1004;
static constexpr int IDM_TOGGLE_LOGIN = 1005;
static constexpr int IDM_INSTALL = 1006;
static constexpr int IDM_DISK_OPT = 1007;
static constexpr int IDM_OPEN_LOG = 1008;
static constexpr int IDM_CLOSE_DISCORD = 1009;
static constexpr int IDM_EXIT = 1010;
static constexpr int IDM_OPEN_OFFICIAL = 1011;
static constexpr int IDM_LANG_ES = 1012;
static constexpr int IDM_LANG_EN = 1013;
static constexpr int IDM_CHECK_UPDATE = 1014;
static constexpr int IDM_AUTO_UPDATE = 1015;
static constexpr int IDM_UPDATE_NOTES = 1016;

static constexpr int PAGEIN_BATCH_PAGES = 4096;
static constexpr DWORD PAGE_NOCACHE_OR_WC = PAGE_NOCACHE | PAGE_WRITECOMBINE;
static constexpr DWORD PAGE_READABLE = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                       PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

// No thresholds or timers gate the drain: each pass tries to release every
// cold resident page. Refault feedback is the only brake; pages that come
// back are marked hot and stay protected until they cool.
static constexpr uint8_t ZPC_HOT_HIT = 2;
static constexpr uint8_t ZPC_HOT_MAX = 8;

enum class ProcRole { Main, Renderer, Gpu, Network, Audio, VideoCapture, Crashpad, Other };

struct PSample {
  DWORD pid = 0;
  ProcRole role = ProcRole::Other;
  double wsMB = 0.0;
  double privMB = 0.0;
  double cpuSec = 0.0;
  double cpuPct = 0.0;
  double wsTrendMB = 0.0;
  double ageSec = 0.0;
  DWORD faults = 0;
};

struct ZpcRegion {
  uintptr_t baseA = 0;
  size_t size = 0;
  DWORD type = 0;
  DWORD protect = 0;
};

struct ZpcRegRaw { uintptr_t base; size_t size; DWORD type; DWORD protect; bool ok; };
struct ZpcState {
  std::vector<uintptr_t> trimmed;
  std::unordered_map<uintptr_t, uint8_t> hot;
  std::vector<uintptr_t> batch;   // pages trimmed in the last pass (checked on the next one)
  // Per-process rhythm (see DxaTick): last pass clock/CPU and the CPU budget
  // for the next pass.
  double passAt = -1.0;
  // Region map cached while the process commit is unchanged; a new or released
  // commit is the only thing that can add private regions to walk. Invalidated
  // by process events, not by time.
  std::vector<ZpcRegRaw> regsCache;
  SIZE_T regsCommit = (SIZE_T)-1;
  double cpuAtPass = -1.0;
  double needCpuMs = 0.0;
  // Single per-process score, no debt or fixed timers:
  //   loss = sum(resident memory / Discord memory) * ms since the last pass
  //   run a pass when loss reaches the measured cost of a pass (DXA CPU ms).
  // This bounds DXA to its share of Discord's resident memory.
  double loss = 0.0, lossWs = 0.0, lossAt = -1.0;
  // Observed growth between looks (MB and ms): decides how often the process
  // is worth sampling. A process that does not grow costs no CPU.
  double growMB = 0.0, growMs = 0.0;
  double LookEveryMs(double lookMs, double totMemMB) const {
    return growMB > 0.0 ? std::sqrt(2.0 * lookMs * growMs * totMemMB / growMB) : 1e300;
  }
  void AddLoss(double nowS, double wsNowMB, double totMemMB) {
    if (lossAt >= 0.0) { growMB += std::max(0.0, wsNowMB - lossWs); growMs += (nowS - lossAt) * 1000.0; }
    if (lossAt >= 0.0) loss += 0.5 * (lossWs + wsNowMB) / totMemMB * (nowS - lossAt) * 1000.0;
    lossAt = nowS; lossWs = wsNowMB;
  }
  // Page faults at the end of the last pass and pages trimmed. If nothing was
  // trimmed, no page entered and no protection is left to cool, so another
  // pass cannot free anything (see Quiet()).
  DWORD faultsAtPass = 0;
  int64_t lastGot = -1;
  // Learning: protection level used in the last pass, evaluated on the next
  // one when the refault cost is known.
  int armPending = -1, ctxRole = 0, ctxState = 0;
  int64_t gotPending = 0;
  double costPending = 0.0;
  bool Quiet(DWORD faultsNow) const {
    return lastGot == 0 && faultsNow == faultsAtPass && hot.empty();
  }
  double privResMB = 0.0;
  // A page Discord had in RAM before the last pass. If it is still out next
  // time, DXA reads it and measures the real refault cost (see FaultProbe::Real).
  uintptr_t probePage = 0;
};

static HWND g_hwnd = nullptr;
static NOTIFYICONDATAW g_nid = {};
static HICON g_icon = nullptr;
static HANDLE g_mutex = nullptr;
static bool g_startHidden = false;
static std::wstring g_relaunchArgs;
static bool g_dxaEnabled = true;
static bool g_singleAppCoupled = true;
static bool g_discordLoaded = false;   // main Discord window is past its loading title (see DiscordLoaded)
static DWORD g_bootFgTick = 0;         // first time DXA saw Discord foreground while loading
static bool g_discordSeenRunning = false;
static double g_discordGoneSince = -1.0;
static bool g_failOpenAfterExit = false;   // fail-open was restored after Discord closed
static bool g_keepAwake = false;
static DWORD g_lastInputTick = 0;
static HWINEVENTHOOK g_evHookFg = nullptr, g_evHookMin = nullptr;
static double g_lastLogSampleAt = -9999.0;
static double g_lastWsMB = 0.0;
static double g_lastPrivMB = 0.0;
static double g_lastPrivResMB = 0.0;
static double g_zpcTotalMB = 0.0;
static int g_stateIdx = 1;
static std::string g_currentState = "SLEEP";
static std::wstring g_lastTooltip;
static int g_voiceStreak = 0;
static double g_lastVoiceCheck = -1.0;
static bool g_inCall = false;
static double g_voiceSince = -1.0;
static double g_noVoiceSince = -1.0;

static std::unordered_map<DWORD, ProcRole> g_roleCache;
static std::unordered_map<DWORD, double> g_prevSampleCpu;
static std::unordered_map<DWORD, double> g_prevSampleWs;
static std::unordered_map<DWORD, double> g_prevSampleAt;
static std::unordered_map<DWORD, double> g_prevAudioCpu;
static std::unordered_map<DWORD, ZpcState> g_zpc;
static std::unordered_set<DWORD> g_discordPidSet;

static std::vector<PSAPI_WORKING_SET_EX_INFORMATION> g_wsExBuf(PAGEIN_BATCH_PAGES);
static std::vector<uint8_t> g_pageInBuf(1024 * 1024);
static std::vector<uintptr_t> g_nextBuf;
static std::vector<ULONG_PTR> g_wsRaw;          // raw QueryWorkingSet buffer
static std::vector<uintptr_t> g_resident;       // resident pages (sorted) of the current process
static std::vector<uintptr_t> g_regAddr;        // pages to inspect inside one region
static std::vector<ULONG_PTR> g_attr(4096);
static std::vector<int> g_attrIdx(4096);
static bool LoadResident(HANDLE h, std::vector<uintptr_t> &out) {
  out.clear();
  if (g_wsRaw.size() < 65536) g_wsRaw.resize(65536);
  for (int tries = 0; tries < 5; tries++) {
    if (QueryWorkingSet(h, g_wsRaw.data(), (DWORD)(g_wsRaw.size() * sizeof(ULONG_PTR)))) {
      size_t n = std::min<size_t>((size_t)g_wsRaw[0], g_wsRaw.size() - 1);
      out.reserve(n);
      for (size_t i = 0; i < n; i++) {
        uintptr_t va = (uintptr_t)g_wsRaw[1 + i] & ~(uintptr_t)4095;
        if (va < 0x7FFFFFFF0000ULL) out.push_back(va);
      }
      std::sort(out.begin(), out.end());
      out.erase(std::unique(out.begin(), out.end()), out.end());
      return true;
    }
    if (GetLastError() != ERROR_BAD_LENGTH) return false;
    size_t need = (size_t)g_wsRaw[0] + 1 + 16384;
    g_wsRaw.resize(std::max(need, g_wsRaw.size() * 2));
  }
  return false;
}

static const auto g_t0 = std::chrono::steady_clock::now();
static double NowSec() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_t0).count();
}

// CPU actually spent by this thread, in ms. Wall time is misleading: when
// Windows parks the thread, the clock keeps running and DXA would overcount the
// work and slow itself down. TSC frequency is calibrated on this PC.
static double CpuMs() {
  struct Base { unsigned long long tsc; double at; Base() : tsc(__builtin_ia32_rdtsc()), at(NowSec()) {} };
  static const Base b;
  ULONG64 c = 0;
  double dt = (NowSec() - b.at) * 1000.0;
  unsigned long long dc = __builtin_ia32_rdtsc() - b.tsc;
  if (dt <= 0.0 || dc == 0 || !QueryThreadCycleTime(GetCurrentThread(), &c)) return 0.0;
  static double last = 0.0;
  return last = std::max(last, (double)c * dt / (double)dc);
}
static double g_costWall = 0.0, g_costCpu = 0.0;

static std::wstring GetAppDir() {
  wchar_t p[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, p, MAX_PATH);
  wchar_t *sl = wcsrchr(p, L'\\');
  if (sl) *sl = 0;
  return std::wstring(p);
}

static std::wstring GetDataDir() {
  wchar_t p[MAX_PATH] = {};
  if (GetEnvironmentVariableW(L"APPDATA", p, MAX_PATH) == 0) return GetAppDir();
  std::wstring dir = std::wstring(p) + L"\\DiscordX";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

static void LoadLanguage(const std::string &cmd) {
  if (cmd.find("--lang=en") != std::string::npos) { g_english = true; return; }
  if (cmd.find("--lang=es") != std::string::npos) { g_english = false; return; }

  std::ifstream f((GetDataDir() + L"\\lang.txt").c_str(), std::ios::binary);
  if (f) {
    std::string value;
    std::getline(f, value);
    if (value == "en") { g_english = true; return; }
    if (value == "es") { g_english = false; return; }
  }

  g_english = PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_SPANISH;
}

static void SaveLanguage() {
  std::ofstream f((GetDataDir() + L"\\lang.txt").c_str(), std::ios::binary | std::ios::trunc);
  if (f) f << (g_english ? "en" : "es");
}

static std::wstring GetGovernedDiscordDataDir() {
  return GetDataDir() + L"\\DiscordData";
}

static std::wstring GovernedPidPath() {
  return GetDataDir() + L"\\discord.pid";
}

static void ClearGovernedPid() {
  DeleteFileW(GovernedPidPath().c_str());
}

// Remember the governed Discord PID and creation time so a new DiscordX process
// can find the instance left open by the previous one. The creation time rejects
// PID reuse.
static void SaveGovernedPid(HANDLE process, DWORD pid) {
  FILETIME created = {}, exited = {}, kernel = {}, user = {};
  if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return;
  ULARGE_INTEGER t = {};
  t.LowPart = created.dwLowDateTime;
  t.HighPart = created.dwHighDateTime;
  std::ofstream f(GovernedPidPath().c_str(), std::ios::binary | std::ios::trunc);
  if (f) f << pid << " " << t.QuadPart;
}

static bool IsDiscordProcess(HANDLE process) {
  wchar_t path[MAX_PATH] = {};
  DWORD n = MAX_PATH;
  if (!process || !QueryFullProcessImageNameW(process, 0, path, &n)) return false;
  const wchar_t *base = wcsrchr(path, L'\\');
  return _wcsicmp(base ? base + 1 : path, L"Discord.exe") == 0;
}

static bool ValidGovernedPid(DWORD pid, ULONGLONG created) {
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return false;
  bool ok = IsDiscordProcess(h);
  if (ok) {
    FILETIME ftCreated = {}, ftExited = {}, ftKernel = {}, ftUser = {};
    ULARGE_INTEGER t = {};
    if (GetProcessTimes(h, &ftCreated, &ftExited, &ftKernel, &ftUser)) {
      t.LowPart = ftCreated.dwLowDateTime;
      t.HighPart = ftCreated.dwHighDateTime;
      ok = t.QuadPart == created;
    } else {
      ok = false;
    }
  }
  CloseHandle(h);
  return ok;
}

static bool LoadGovernedPid(DWORD &pid, ULONGLONG &created) {
  std::ifstream f(GovernedPidPath().c_str(), std::ios::binary);
  unsigned long long p = 0, c = 0;
  if (!(f >> p >> c)) return false;
  pid = (DWORD)p;
  created = c;
  return true;
}

static std::wstring GetInstallDir() {
  wchar_t p[MAX_PATH] = {};
  if (GetEnvironmentVariableW(L"LOCALAPPDATA", p, MAX_PATH) == 0) return GetAppDir();
  return std::wstring(p) + L"\\Programs\\DiscordX";
}

static std::wstring GetInstalledExe() {
  return GetInstallDir() + L"\\DiscordX.exe";
}

static bool EnsureDir(const std::wstring &dir) {
  if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
  return SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr) == ERROR_SUCCESS;
}

static bool IsInstalled() {
  HKEY k = nullptr;
  const bool key = RegOpenKeyExW(HKEY_CURRENT_USER,
                                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiscordX",
                                 0, KEY_READ, &k) == ERROR_SUCCESS;
  if (key) RegCloseKey(k);
  return key && GetFileAttributesW(GetInstalledExe().c_str()) != INVALID_FILE_ATTRIBUTES;
}

static std::wstring GetEnvVar(const wchar_t *name) {
  const DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
  if (!n) return L"";
  std::wstring value(n, L'\0');
  const DWORD got = GetEnvironmentVariableW(name, value.data(), n);
  if (!got) return L"";
  value.resize(got);
  return value;
}

static std::string WToUtf8(const std::wstring &w) {
  if (w.empty()) return "";
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s(n, 0);
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
  return s;
}

static std::wstring Utf8ToW(const std::string &s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring w(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
  return w;
}

// Page location and real refault cost on this PC. For a non-resident page,
// QueryWorkingSetEx also says where it is: bits 22-23 = 1 (still in RAM,
// transition; bit 27 = modified list) or 2 (only Windows compression/store).
// Modified still occupies RAM; standby is available RAM with a compressed copy;
// 2 means only the compressed copy remains.
enum class PageLoc { Resident, Modified, Standby, Store, None };
static PageLoc PageLocation(ULONG_PTR f) {
  if (f & 1) return PageLoc::Resident;
  switch ((f >> 22) & 3) {
    case 1: return ((f >> 27) & 1) ? PageLoc::Modified : PageLoc::Standby;
    case 2: return PageLoc::Store;
    default: return PageLoc::None;
  }
}

// DXA takes two probe blocks out of its own working set and measures how long
// they take to come back: one returns from RAM (standby/modified), the other is
// left out until Windows keeps only a compressed copy. Discord's refault cost is
// the mix of both, based on where its trimmed pages really are.
namespace CompProbe { static void Own(const uint8_t *page); }
namespace FaultProbe {
  constexpr size_t PAGES = 64;
  struct Probe { uint8_t *buf = nullptr; bool out = false; double meanMs = 0.0, n = 0.0; };
  static Probe soft, store;

  static void Push(Probe &p) {
    if (!pNtUnlockVirtualMemory || p.out) return;
    if (!p.buf) {
      p.buf = (uint8_t *)VirtualAlloc(nullptr, PAGES * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
      if (!p.buf) return;
      // Half noise, half zeros: compresses like Discord data.
      uint32_t x = GetTickCount() | 1;
      for (size_t i = 0; i < PAGES * 1024; i++) {
        x = x * 1664525u + 1013904223u;
        ((uint32_t *)p.buf)[i] = (i & 16) ? x : 0;
      }
    }
    for (size_t i = 0; i < PAGES; i++) p.buf[i * 4096]++;
    PVOID ba = p.buf; SIZE_T sz = PAGES * 4096;
    pNtUnlockVirtualMemory(GetCurrentProcess(), &ba, &sz, 1);
    p.out = true;
  }
  static void Pull(Probe &p, bool wantStore) {
    if (!p.out) return;
    PSAPI_WORKING_SET_EX_INFORMATION w[PAGES];
    for (size_t i = 0; i < PAGES; i++) { w[i].VirtualAddress = p.buf + i * 4096; w[i].VirtualAttributes.Flags = 0; }
    if (!QueryWorkingSetEx(GetCurrentProcess(), w, sizeof(w))) return;
    size_t hit = 0;
    for (auto &e : w) {
      PageLoc l = PageLocation(e.VirtualAttributes.Flags);
      hit += wantStore ? (l == PageLoc::Store) : (l == PageLoc::Modified || l == PageLoc::Standby);
    }
    if (hit < PAGES) {
      if (!wantStore) p.out = false;   // already back or compressed; retry the probe
      return;
    }
    auto t0 = std::chrono::steady_clock::now();
    volatile uint8_t sink = 0;
    for (size_t i = 0; i < PAGES; i++) sink = (uint8_t)(sink + p.buf[i * 4096]);
    auto t1 = std::chrono::steady_clock::now();
    (void)sink;
    p.out = false;
    p.n += 1.0;
    p.meanMs += (std::chrono::duration<double, std::milli>(t1 - t0).count() / PAGES - p.meanMs) / p.n;
  }
  static void Release() { Push(soft); Push(store); }
  static void Measure() { Pull(soft, false); Pull(store, true); if (soft.buf && !soft.out) CompProbe::Own(soft.buf); }
  // Real cost of Discord recovering a page DXA trimmed: read one of its trimmed
  // pages that is still out and time it. With free RAM it comes from RAM or
  // Windows compression; under memory pressure Windows may have sent it to disk,
  // where it costs hundreds of times more. The probes above never reach disk.
  static Probe real;
  static void Real(HANDLE h, uintptr_t pa) {
    PSAPI_WORKING_SET_EX_INFORMATION w = {};
    w.VirtualAddress = (PVOID)pa;
    if (!pa || !QueryWorkingSetEx(h, &w, sizeof(w))) return;
    PageLoc l = PageLocation(w.VirtualAttributes.Flags);
    if (l == PageLoc::Resident || l == PageLoc::None) return;   // already resident, or gone
    static uint8_t buf[4096];
    SIZE_T rd = 0;
    auto t0 = std::chrono::steady_clock::now();
    BOOL ok = ReadProcessMemory(h, (LPCVOID)pa, buf, sizeof(buf), &rd);
    auto t1 = std::chrono::steady_clock::now();
    if (!ok || rd != sizeof(buf)) return;
    real.n += 1.0;
    real.meanMs += (std::chrono::duration<double, std::milli>(t1 - t0).count() - real.meanMs) / real.n;
  }
  // ms per page coming back to Discord: measured on its own pages, or the RAM
  // probe until a real measurement exists.
  static double RefaultMs() { return real.n > 0.0 ? real.meanMs : soft.meanMs; }
  // fStore = fraction of trimmed pages currently only compressed.
  static double CostMs(double fStore) {
    double st = store.n > 0.0 ? store.meanMs : soft.meanMs;
    return soft.meanMs * (1.0 - fStore) + st * fStore;
  }
}

// Learns the best page-protection level per (process role, Discord state) on
// this PC. Level p protects pages/chunks with heat >= p (1 = everything that
// ever returned; HOT_MAX+1 = nothing). Reward = net MB freed / CPU ms spent
// (pass + refaults). UCB1 with one trial per level; persisted when the best
// level for a context changes and on exit.
namespace DxaLearn {
  constexpr int ROLES = 8, STATES = 4, ARMS = ZPC_HOT_MAX + 1;   // levels 1..HOT_MAX+1
  struct Arm { double n = 0.0, mean = 0.0, m2 = 0.0; };
  static Arm A[ROLES][STATES][ARMS];
  static int bestSaved[ROLES][STATES];
  static bool loaded = false;

  static std::string Path() { return WToUtf8(GetDataDir() + L"\\dxa-aprendizaje.txt"); }
  static int Best(int r, int s) {
    int b = -1;
    for (int a = 0; a < ARMS; a++)
      if (A[r][s][a].n > 0.0 && (b < 0 || A[r][s][a].mean > A[r][s][b].mean)) b = a;
    return b;
  }
  static void Save() {
    std::ofstream f(Path(), std::ios::trunc);
    if (!f) return;
    f << "# rol estado nivel n media m2\n" << std::setprecision(9);
    for (int r = 0; r < ROLES; r++)
      for (int s = 0; s < STATES; s++)
        for (int a = 0; a < ARMS; a++)
          if (A[r][s][a].n > 0.0)
            f << r << ' ' << s << ' ' << (a + 1) << ' ' << A[r][s][a].n << ' ' << A[r][s][a].mean << ' ' << A[r][s][a].m2 << '\n';
  }
  static void Load() {
    loaded = true;
    std::ifstream f(Path());
    std::string line;
    while (f && std::getline(f, line)) {
      if (line.empty() || line[0] == '#') continue;
      std::istringstream ss(line);
      int r, s, lvl; double n, mean, m2;
      if (!(ss >> r >> s >> lvl >> n >> mean >> m2)) continue;
      if (r < 0 || r >= ROLES || s < 0 || s >= STATES || lvl < 1 || lvl > ARMS || n <= 0.0) continue;
      A[r][s][lvl - 1] = { n, mean, m2 };
    }
    for (int r = 0; r < ROLES; r++) for (int s = 0; s < STATES; s++) bestSaved[r][s] = Best(r, s);
  }
  // safe: no exploration for voice-critical processes; use the best known level
  // or the most protective one when nothing has been learned yet.
  static int Choose(int r, int s, bool safe) {
    if (!loaded) Load();
    if (safe) { int b = Best(r, s); return b < 0 ? 0 : b; }
    double N = 0.0, n2 = 0.0, m2 = 0.0;
    for (int a = 0; a < ARMS; a++) {
      if (A[r][s][a].n <= 0.0) return a;
      N += A[r][s][a].n;
      m2 += A[r][s][a].m2 + A[r][s][a].n * A[r][s][a].mean * A[r][s][a].mean;
      n2 += A[r][s][a].n * A[r][s][a].mean;
    }
    double meanAll = n2 / N;
    double sd = std::sqrt(std::max(0.0, m2 / N - meanAll * meanAll));
    int best = 0; double bestSc = -1e300;
    for (int a = 0; a < ARMS; a++) {
      double sc = A[r][s][a].mean + sd * std::sqrt(2.0 * std::log(N) / A[r][s][a].n);
      if (sc > bestSc) { bestSc = sc; best = a; }
    }
    return best;
  }
  static void Update(int r, int s, int a, double reward) {
    Arm &x = A[r][s][a];
    x.n += 1.0;
    double d = reward - x.mean;
    x.mean += d / x.n;
    x.m2 += d * (reward - x.mean);
    int b = Best(r, s);
    if (b != bestSaved[r][s]) { bestSaved[r][s] = b; Save(); }
  }
}

static bool GetSystemMemory(DWORD &loadPct, double &availMB, double &totalMB) {
  MEMORYSTATUSEX ms = {};
  ms.dwLength = sizeof(ms);
  if (!GlobalMemoryStatusEx(&ms)) return false;
  loadPct = ms.dwMemoryLoad;
  availMB = ms.ullAvailPhys / 1048576.0;
  totalMB = ms.ullTotalPhys / 1048576.0;
  return true;
}

static void LogRow(const std::string &evt, const std::string &detail) {
  // Update/install worker threads log too; serialize writes to the CSV.
  static std::mutex *logMx = new std::mutex();
  std::lock_guard<std::mutex> logLock(*logMx);
  std::string path = WToUtf8(GetDataDir() + L"\\dxa-log.csv");
  bool exists = GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
  if (exists) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &fad)) {
      uint64_t sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
      if (sz > 5ULL * 1024 * 1024) {
        std::string old = WToUtf8(GetDataDir() + L"\\dxa-log.old.csv");
        DeleteFileA(old.c_str());
        MoveFileA(path.c_str(), old.c_str());
        exists = false;
      }
    }
  }
  DWORD load = 0; double avail = 0, total = 0;
  GetSystemMemory(load, avail, total);
  std::time_t t = std::time(nullptr);
  std::tm lt = {};
  localtime_s(&lt, &t);
  char tbuf[32];
  std::strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S", &lt);
  std::ofstream f(path, std::ios::app);
  if (!f) return;
  if (!exists) f << "fecha,evento,estado,discord_ram_mb,discord_commit_mb,ram_disponible_mb,ram_en_uso_pct,detalle\n";
  std::string esc = detail;
  for (size_t pos = 0; (pos = esc.find('"', pos)) != std::string::npos; pos += 2) esc.replace(pos, 1, "\"\"");
  f << tbuf << ',' << evt << ',' << g_currentState << ','
    << (int)std::round(g_lastWsMB) << ',' << (int)std::round(g_lastPrivMB) << ','
    << (int)std::round(avail) << ',' << load << ",\"" << esc << "\"\n";
}

static void EnablePrivilege(const wchar_t *name) {
  HANDLE tok = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return;
  LUID luid = {};
  if (LookupPrivilegeValueW(nullptr, name, &luid)) {
    TOKEN_PRIVILEGES tp = {};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
  }
  CloseHandle(tok);
}

static void SetEcoMode(HANDLE h, bool enable) {
  PROCESS_POWER_THROTTLING_STATE st = {};
  st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  st.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
  st.StateMask = enable ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
  SetProcessInformation(h, ProcessPowerThrottling, &st, sizeof(st));
}

static void SetMemoryPriority(HANDLE h, ULONG prio) {
  MEMORY_PRIORITY_INFORMATION info = {};
  info.MemoryPriority = prio;
  SetProcessInformation(h, ProcessMemoryPriority, &info, sizeof(info));
}

static HANDLE g_managedJob = nullptr;
// DXA only touches DiscordX's own Discord. The official Discord runs outside
// the job and is ignored.

// Process list by name. Windows 11 24H2 has a fast basic list (class 252); if
// unavailable, fall back to the full list (class 5). Toolhelp cost ~9 ms/pass.
static std::atomic<bool> g_fastPids{true};
static bool PidsByName(const wchar_t *name, std::vector<DWORD> &out) {
  typedef LONG (NTAPI *PFN_Q)(ULONG, PVOID, ULONG, PULONG);
  static const PFN_Q q = reinterpret_cast<PFN_Q>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
  struct Basic { ULONG next; HANDLE pid, parent; ULONGLONG seq; UNICODE_STRING name; };
  out.clear();
  if (!q) return false;
  const size_t want = wcslen(name);
  std::vector<uint8_t> buf;
  for (;;) {
    const bool fast = g_fastPids;
    if (buf.empty()) buf.resize(fast ? 64 * 1024 : 1024 * 1024);
    ULONG got = 0;
    LONG st = q(fast ? 252 : 5, buf.data(), (ULONG)buf.size(), &got);
    if ((uint32_t)st == 0xC0000004u) { buf.resize(std::max(buf.size() * 2, (size_t)got + 64 * 1024)); continue; }
    if (st != 0) {
      if (!fast) return false;
      g_fastPids = false; buf.clear();
      continue;
    }
    for (const uint8_t *e = buf.data();;) {
      auto *b = reinterpret_cast<const Basic*>(e);
      auto *f = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(e);
      const UNICODE_STRING &n = fast ? b->name : f->ImageName;
      if (n.Buffer && n.Length == want * sizeof(wchar_t) && _wcsnicmp(n.Buffer, name, want) == 0)
        out.push_back((DWORD)(ULONG_PTR)(fast ? b->pid : f->UniqueProcessId));
      const ULONG next = *reinterpret_cast<const ULONG*>(e);
      if (!next) return true;
      e += next;
    }
  }
}

static void EnsureManagedJob() {
  if (!g_managedJob) {
    g_managedJob = CreateJobObjectW(nullptr, nullptr);
  }
}

static std::unordered_map<DWORD, bool> g_pidInJob;
// g_pidInJob is shared by DxaTick and the boot-priority thread; without this
// lock concurrent map swaps corrupted the heap.
static std::mutex g_pidInJobMx;
// No time cache: every scan sees new Discord renderers immediately.
static std::vector<DWORD> GetDiscordPidsSnap();
// Discord launched by DiscordX lives in g_managedJob: reading the job list
// costs microseconds, while a full Toolhelp snapshot cost 13-16 ms per pass.
static std::unordered_map<DWORD, bool> g_jobPidIsDiscord;
static std::atomic<size_t> g_jobOther{0};   // job processes that are not Discord.exe (Update.exe, installers...)
static std::vector<DWORD> FindGovernedDiscordPids();
static std::vector<DWORD> GetDiscordPidsCachedFallback();
static std::vector<DWORD> GetJobDiscordPids() {
  if (!g_managedJob) return {};
  std::vector<uint8_t> buf(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + 256 * sizeof(ULONG_PTR));
  for (;;) {
    auto *lst = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(buf.data());
    if (QueryInformationJobObject(g_managedJob, JobObjectBasicProcessIdList, lst, (DWORD)buf.size(), nullptr)) break;
    if (GetLastError() != ERROR_MORE_DATA || lst->NumberOfAssignedProcesses <= lst->NumberOfProcessIdsInList)
      return GetDiscordPidsSnap();
    buf.resize(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + lst->NumberOfAssignedProcesses * sizeof(ULONG_PTR) * 2);
  }
  auto *lst = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(buf.data());
  std::vector<DWORD> pids;
  std::unordered_map<DWORD, bool> seen;
  std::lock_guard<std::mutex> lock(g_pidInJobMx);
  for (DWORD i = 0; i < lst->NumberOfProcessIdsInList; i++) {
    DWORD pid = (DWORD)lst->ProcessIdList[i];
    auto it = g_jobPidIsDiscord.find(pid);
    bool isD = false, known = true;
    if (it != g_jobPidIsDiscord.end()) isD = it->second;
    else {
      HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      known = false;
      if (hp) {
        wchar_t path[MAX_PATH] = {};
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(hp, 0, path, &n)) {
          const wchar_t *base = wcsrchr(path, L'\\');
          isD = _wcsicmp(base ? base + 1 : path, L"Discord.exe") == 0;
          known = true;
        }
        CloseHandle(hp);
      }
    }
    if (known) seen[pid] = isD;   // if the name could not be read, retry next time
    if (isD) pids.push_back(pid);
  }
  g_jobOther = lst->NumberOfProcessIdsInList - pids.size();
  g_jobPidIsDiscord.swap(seen);
  return pids;
}
static std::vector<DWORD> GetDiscordPidsSnap() {
  std::lock_guard<std::mutex> lock(g_pidInJobMx);
  std::vector<DWORD> pids, all;
  if (!g_managedJob) return pids;
  if (!PidsByName(L"Discord.exe", all)) return pids;
  std::unordered_map<DWORD, bool> seen;
  for (DWORD pid : all) {
    auto jit = g_pidInJob.find(pid);
    bool inJ = false;
    if (jit != g_pidInJob.end()) inJ = jit->second;
    else {
      HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      if (hp) {
        BOOL inJob = FALSE;
        inJ = IsProcessInJob(hp, g_managedJob, &inJob) && inJob;
        CloseHandle(hp);
      }
    }
    seen[pid] = inJ;
    if (inJ) pids.push_back(pid);
  }
  g_pidInJob.swap(seen);
  return pids;
}

// Prefer the fast job list; after a DiscordX restart, fall back to profile
// detection so the existing instance is still governed.
static std::vector<DWORD> GetDiscordPids() {
  auto pids = GetJobDiscordPids();
  if (!pids.empty()) return pids;
  return GetDiscordPidsCachedFallback();
}
static bool IsUpdaterRunning() {
  bool running = false;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return false;
  PROCESSENTRY32W pe = {};
  pe.dwSize = sizeof(pe);
  if (Process32FirstW(snap, &pe)) {
    do {
      if (_wcsicmp(pe.szExeFile, L"Update.exe") == 0) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (h) {
          wchar_t path[MAX_PATH] = {};
          DWORD sz = MAX_PATH;
          if (QueryFullProcessImageNameW(h, 0, path, &sz)) {
            if (wcsstr(path, L"Discord") || wcsstr(path, L"discord")) running = true;
          }
          CloseHandle(h);
        }
      }
    } while (!running && Process32NextW(snap, &pe));
  }
  CloseHandle(snap);
  return running;
}

struct EnumCtx {
  const std::unordered_set<DWORD> *pids;
  HWND found = nullptr;
  bool shown = false;
  bool includeHidden = false;
};

static BOOL CALLBACK EnumDiscordWin(HWND h, LPARAM lp) {
  auto *c = reinterpret_cast<EnumCtx*>(lp);
  DWORD pid = 0;
  GetWindowThreadProcessId(h, &pid);
  if (c->pids->find(pid) == c->pids->end()) return TRUE;
  const bool visible = IsWindowVisible(h) != FALSE;
  if (!visible && !c->includeHidden) return TRUE;
  if (GetWindow(h, GW_OWNER) != nullptr) return TRUE;
  wchar_t cls[64] = {};
  if (GetClassNameW(h, cls, 64) <= 0) return TRUE;
  if (wcsncmp(cls, L"Chrome_WidgetWin_", 17) != 0) return TRUE;
  if (c->includeHidden) {
    wchar_t title[256] = {};
    if (GetWindowTextW(h, title, 256) <= 0) return TRUE;
  }
  RECT rc = {};
  if (!GetWindowRect(h, &rc)) return TRUE;
  bool iconic = IsIconic(h) != FALSE;
  if (!iconic && ((rc.right - rc.left) < 200 || (rc.bottom - rc.top) < 150)) return TRUE;
  if (!c->found) c->found = h;
  if (!iconic && visible) { c->found = h; c->shown = true; return FALSE; }
  return TRUE;
}

static HWND FindDiscordWindow(const std::unordered_set<DWORD> &pids, bool &shownNotMin, bool includeHidden = false) {
  EnumCtx ctx{ &pids, nullptr, false, includeHidden };
  EnumWindows(EnumDiscordWin, reinterpret_cast<LPARAM>(&ctx));
  shownNotMin = ctx.shown;
  return ctx.found;
}

static bool FocusDiscordWindow(const std::vector<DWORD> &pids) {
  if (pids.empty()) return false;
  std::unordered_set<DWORD> pset(pids.begin(), pids.end());
  bool shown = false;
  // Discord can be hidden in the tray; include hidden windows when focusing.
  HWND h = FindDiscordWindow(pset, shown, true);
  if (!h) return false;
  ShowWindow(h, SW_RESTORE);
  SetForegroundWindow(h);
  return true;
}

// Discord is loaded when its main window stops being titled "Discord" and shows
// content ("Friends - Discord", "#channel | Server - Discord"). The loading
// window is "Discord Updater"; hidden or minimized windows count too.
struct LoadedCtx { const std::unordered_set<DWORD> *pids; bool loaded = false; };
static BOOL CALLBACK EnumLoadedWin(HWND h, LPARAM lp) {
  auto *c = reinterpret_cast<LoadedCtx*>(lp);
  DWORD pid = 0;
  GetWindowThreadProcessId(h, &pid);
  if (c->pids->find(pid) == c->pids->end() || GetWindow(h, GW_OWNER) != nullptr) return TRUE;
  wchar_t cls[64] = {}, t[256] = {};
  if (GetClassNameW(h, cls, 64) <= 0 || wcsncmp(cls, L"Chrome_WidgetWin_", 17) != 0) return TRUE;
  // While loading it is "Discord" or "discord", depending on the moment.
  if (GetWindowTextW(h, t, 256) <= 0 || _wcsicmp(t, L"Discord") == 0 || _wcsicmp(t, L"Discord Updater") == 0) return TRUE;
  c->loaded = true;
  return FALSE;
}
static bool DiscordLoaded(const std::unordered_set<DWORD> &pids) {
  LoadedCtx ctx{ &pids };
  EnumWindows(EnumLoadedWin, reinterpret_cast<LPARAM>(&ctx));
  return ctx.loaded;
}

static bool DiscordForeground() {
  HWND fg = GetForegroundWindow();
  if (!fg) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(fg, &pid);
  return g_discordPidSet.find(pid) != g_discordPidSet.end();
}

static bool IsFullscreenGameActive() {
  QUERY_USER_NOTIFICATION_STATE st;
  if (SUCCEEDED(SHQueryUserNotificationState(&st))) {
    return st == QUNS_RUNNING_D3D_FULL_SCREEN;
  }
  return false;
}

static std::wstring ProcessCommandLine(DWORD pid) {
  std::wstring out;
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return out;
  ULONG retLen = 0;
  std::vector<uint8_t> buf(4096);
  LONG st = NtQueryInformationProcess(h, (PROCESSINFOCLASS)60, buf.data(), (ULONG)buf.size(), &retLen);
  if ((uint32_t)st == 0xC0000004u || (uint32_t)st == 0xC0000023u) {
    if (retLen > 0 && retLen < 65536) {
      buf.resize(retLen + 64);
      st = NtQueryInformationProcess(h, (PROCESSINFOCLASS)60, buf.data(), (ULONG)buf.size(), &retLen);
    }
  }
  if (st == 0) {
    auto *us = reinterpret_cast<UNICODE_STRING*>(buf.data());
    if (us->Buffer && us->Length > 0) out.assign(us->Buffer, us->Length / sizeof(wchar_t));
  }
  CloseHandle(h);
  return out;
}

static DWORD ProcessParentPid(DWORD pid) {
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return 0;
  PROCESS_BASIC_INFORMATION pbi = {};
  ULONG len = 0;
  const LONG st = NtQueryInformationProcess(h, ProcessBasicInformation, &pbi, sizeof(pbi), &len);
  const DWORD parent = st == 0 ? (DWORD)(ULONG_PTR)pbi.InheritedFromUniqueProcessId : 0;
  CloseHandle(h);
  return parent;
}

static ProcRole ClassifyProcessRole(DWORD pid) {
  auto it = g_roleCache.find(pid);
  if (it != g_roleCache.end()) return it->second;
  ProcRole role = ProcRole::Other;
  std::wstring cmd = ProcessCommandLine(pid);
  if (!cmd.empty()) {
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), ::towlower);
    if (cmd.find(L"--type=renderer") != std::wstring::npos) role = ProcRole::Renderer;
    else if (cmd.find(L"--type=gpu-process") != std::wstring::npos) role = ProcRole::Gpu;
    else if (cmd.find(L"audioservice") != std::wstring::npos) role = ProcRole::Audio;
    else if (cmd.find(L"videocapture") != std::wstring::npos || cmd.find(L"video_capture") != std::wstring::npos) role = ProcRole::VideoCapture;
    else if (cmd.find(L"networkservice") != std::wstring::npos || cmd.find(L"network.mojom") != std::wstring::npos) role = ProcRole::Network;
    else if (cmd.find(L"crashpad") != std::wstring::npos) role = ProcRole::Crashpad;
    else if (cmd.find(L"--type=") == std::wstring::npos) role = ProcRole::Main;
  }
  g_roleCache[pid] = role;
  return role;
}

// Find DiscordX's Discord even if this process no longer owns the job (for
// example, DiscordX was closed and reopened). The official Discord uses another
// profile and is ignored.
static std::vector<DWORD> FindGovernedDiscordPids() {
  std::vector<DWORD> all;
  if (!PidsByName(L"Discord.exe", all)) return {};
  std::unordered_set<DWORD> allSet(all.begin(), all.end());
  std::unordered_set<DWORD> seeds;
  for (DWORD pid : GetJobDiscordPids()) seeds.insert(pid);

  DWORD savedPid = 0;
  ULONGLONG savedCreated = 0;
  if (LoadGovernedPid(savedPid, savedCreated)) {
    if (ValidGovernedPid(savedPid, savedCreated)) seeds.insert(savedPid);
    else ClearGovernedPid();
  }

  std::wstring marker = GetGovernedDiscordDataDir();
  std::transform(marker.begin(), marker.end(), marker.begin(), ::towlower);
  for (DWORD pid : all) {
    std::wstring cmd = ProcessCommandLine(pid);
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), ::towlower);
    if (cmd.find(marker) != std::wstring::npos) seeds.insert(pid);
  }
  if (seeds.empty()) return {};

  std::unordered_map<DWORD, DWORD> parent;
  for (DWORD pid : all) parent[pid] = ProcessParentPid(pid);

  std::unordered_set<DWORD> governed;
  for (DWORD seed : seeds) {
    DWORD pid = seed;
    for (int depth = 0; depth < 64 && pid; depth++) {
      if (allSet.count(pid)) governed.insert(pid);
      auto it = parent.find(pid);
      if (it == parent.end()) break;
      pid = it->second;
    }
  }
  for (DWORD pid : all) {
    DWORD p = pid;
    for (int depth = 0; depth < 64 && p; depth++) {
      if (governed.count(p)) { governed.insert(pid); break; }
      auto it = parent.find(p);
      if (it == parent.end()) break;
      p = it->second;
    }
  }
  return std::vector<DWORD>(governed.begin(), governed.end());
}

static double g_governedFallbackAt = -1.0;
static std::vector<DWORD> g_governedFallbackPids;

static std::vector<DWORD> GetDiscordPidsCachedFallback() {
  const double now = NowSec();
  if (g_governedFallbackAt >= 0.0 && (now - g_governedFallbackAt) < 3.0) return g_governedFallbackPids;
  g_governedFallbackPids = FindGovernedDiscordPids();
  g_governedFallbackAt = now;
  return g_governedFallbackPids;
}

// Move existing governed processes into this session's job when possible. A
// process already in an old job cannot be moved; the PID file and profile
// detection still keep it governed in software.
static void AttachGovernedToJob(const std::vector<DWORD> &pids) {
  if (pids.empty()) return;
  g_governedFallbackAt = -1.0;
  g_governedFallbackPids.clear();
  EnsureManagedJob();
  if (!g_managedJob) return;
  for (DWORD pid : pids) {
    HANDLE h = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) continue;
    BOOL inAnyJob = FALSE;
    const bool canAttach = !IsProcessInJob(h, nullptr, &inAnyJob) || !inAnyJob;
    if (canAttach) {
      BOOL inJob = FALSE;
      if (!IsProcessInJob(h, g_managedJob, &inJob) || !inJob) {
        if (!AssignProcessToJobObject(g_managedJob, h)) {
          const DWORD err = GetLastError();
          if (err != ERROR_ACCESS_DENIED)
            LogRow("abrir", "no se pudo gobernar un Discord ya abierto (error " + std::to_string(err) + ")");
        }
      }
    }
    if (ClassifyProcessRole(pid) == ProcRole::Main) SaveGovernedPid(h, pid);
    CloseHandle(h);
  }
}

static bool FindLatestDiscordExe(std::wstring &outExe, std::wstring &outDir) {
  wchar_t localApp[MAX_PATH] = {};
  if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH) == 0) return false;
  std::wstring pat = std::wstring(localApp) + L"\\Discord\\app-*";
  WIN32_FIND_DATAW fd = {};
  HANDLE hf = FindFirstFileW(pat.c_str(), &fd);
  if (hf == INVALID_HANDLE_VALUE) return false;
  std::wstring best;
  do {
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
      std::wstring name = fd.cFileName;
      std::wstring exe = std::wstring(localApp) + L"\\Discord\\" + name + L"\\Discord.exe";
      if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
      if (best.empty() || StrCmpLogicalW(name.c_str(), best.c_str()) > 0) best = name;
    }
  } while (FindNextFileW(hf, &fd));
  FindClose(hf);
  if (best.empty()) return false;
  outDir = std::wstring(localApp) + L"\\Discord\\" + best;
  outExe = outDir + L"\\Discord.exe";
  return GetFileAttributesW(outExe.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static void StartBootPriorityBoost() {
  std::thread([]() {
    auto tStart = std::chrono::steady_clock::now();
    std::unordered_set<DWORD> boosted;
    // Wait until Discord finishes loading, not just until its splash appears:
    // the heaviest work comes after. The time limit only avoids leaving it
    // boosted if the title never changes.
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count() < 30.0) {
      auto pids = GetDiscordPids();
      std::unordered_set<DWORD> pset(pids.begin(), pids.end());
      for (DWORD pid : pids) {
        if (boosted.insert(pid).second) {
          HANDLE h = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid);
          if (h) {
            SetPriorityClass(h, HIGH_PRIORITY_CLASS);
            SetEcoMode(h, false);
            SetMemoryPriority(h, MEMORY_PRIORITY_NORMAL);
            CloseHandle(h);
          }
        }
      }
      if (!pids.empty() && DiscordLoaded(pset)) break;
      Sleep(40);
    }
    for (DWORD pid : boosted) {
      HANDLE h = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid);
      if (h) { SetPriorityClass(h, NORMAL_PRIORITY_CLASS); CloseHandle(h); }
    }
  }).detach();
}

static void PrewarmFileSequential(const std::wstring &path, size_t maxBytes = 200ULL * 1024 * 1024) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  std::vector<uint8_t> buf(1024 * 1024);
  DWORD rd = 0;
  size_t total = 0;
  while (total < maxBytes && ReadFile(h, buf.data(), (DWORD)buf.size(), &rd, nullptr) && rd > 0) {
    total += rd;
  }
  CloseHandle(h);
}

static void StartParallelFilePrewarm(const std::wstring &appDir) {
  std::thread([appDir]() {
    std::vector<std::wstring> files = {
      appDir + L"\\Discord.exe",
      appDir + L"\\v8_context_snapshot.bin",
      appDir + L"\\icudtl.dat",
      appDir + L"\\resources.pak",
      appDir + L"\\chrome_100_percent.pak",
      appDir + L"\\resources\\app.asar",
      appDir + L"\\ffmpeg.dll",
      appDir + L"\\libGLESv2.dll",
      appDir + L"\\libEGL.dll",
      appDir + L"\\d3dcompiler_47.dll"
    };
    wchar_t appData[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) > 0) {
      std::wstring baseApp = std::wstring(appData) + L"\\discord";
      // core.asar and startup .node modules for the active Discord version.
      // Discord now keeps them in app-x\modules; older builds used
      // %APPDATA%\discord\<version>\modules.
      size_t pos = appDir.rfind(L"app-");
      if (pos != std::wstring::npos) {
        std::wstring modRoot = appDir + L"\\modules";
        if (GetFileAttributesW(modRoot.c_str()) == INVALID_FILE_ATTRIBUTES)
          modRoot = baseApp + L"\\" + appDir.substr(pos + 4) + L"\\modules";
        WIN32_FIND_DATAW md = {};
        HANDLE hm = FindFirstFileW((modRoot + L"\\*").c_str(), &md);
        if (hm != INVALID_HANDLE_VALUE) {
          do {
            if ((md.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
            std::wstring mname = md.cFileName;
            if (mname.rfind(L"discord_desktop_core", 0) == 0) {
              files.push_back(modRoot + L"\\" + mname + L"\\discord_desktop_core\\core.asar");
            } else if (mname.rfind(L"discord_utils", 0) == 0) {
              files.push_back(modRoot + L"\\" + mname + L"\\discord_utils\\discord_utils.node");
            } else if (mname.rfind(L"discord_erlpack", 0) == 0) {
              files.push_back(modRoot + L"\\" + mname + L"\\discord_erlpack\\discord_erlpack.node");
            } else if (mname.rfind(L"discord_voice", 0) == 0) {
              files.push_back(modRoot + L"\\" + mname + L"\\discord_voice\\discord_voice.node");
            }
          } while (FindNextFileW(hm, &md));
          FindClose(hm);
        }
      }
      std::wstring ccDir = baseApp + L"\\Code Cache\\js";
      WIN32_FIND_DATAW fd = {};
      HANDLE hf = FindFirstFileW((ccDir + L"\\*").c_str(), &fd);
      if (hf != INVALID_HANDLE_VALUE) {
        int added = 0;
        do {
          if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && fd.nFileSizeLow >= 16384 && added < 24) {
            files.push_back(ccDir + L"\\" + fd.cFileName);
            added++;
          }
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
      }
    }
    std::atomic<size_t> nextIdx{0};
    constexpr int N_WORKERS = 4;
    std::thread workers[N_WORKERS];
    for (int w = 0; w < N_WORKERS; w++) {
      workers[w] = std::thread([&]() {
        for (;;) {
          size_t i = nextIdx.fetch_add(1);
          if (i >= files.size()) break;
          PrewarmFileSequential(files[i]);
        }
      });
    }
    for (int w = 0; w < N_WORKERS; w++) if (workers[w].joinable()) workers[w].join();
  }).detach();
}

static bool AnyDiscordExeRunning() {
  std::vector<DWORD> all;
  return !PidsByName(L"Discord.exe", all) || !all.empty();
}

// If Discord's update server is unreachable, the splash retries forever
// ("Update failed - retrying"). Discord's own fail-open starts the installed
// version after DESKTOP_TTI_UPDATE_CHECK_DEADLINE_MS. Set it when missing or 0,
// never override a positive user value, and only while Discord is closed.
// Returns false only when the governed instance is still running.
static bool EnsureUpdateFailOpen() {
  static const char *KEY = "\"DESKTOP_TTI_UPDATE_CHECK_DEADLINE_MS\"";
  std::wstring path = GetGovernedDiscordDataDir() + L"\\discord\\settings.json";
  if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return true;
  if (!GetDiscordPids().empty()) return false;
  std::string s;
  {
    std::ifstream f(path.c_str(), std::ios::binary);
    if (!f) return true;
    s.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  if (s.size() > 4 * 1024 * 1024) return true;
  std::string out;
  size_t at = s.find(KEY);
  if (at != std::string::npos) {
    // Discord rewrites the key to 0 (its default: no fail-open) from its own
    // remote settings. A 0 is not a user choice: replace it. A positive value is
    // respected.
    size_t v = s.find(':', at + strlen(KEY));
    if (v == std::string::npos) return true;
    v++;
    while (v < s.size() && std::isspace((unsigned char)s[v])) v++;
    size_t e = v;
    while (e < s.size() && (std::isdigit((unsigned char)s[e]) || s[e] == '.')) e++;
    if (e == v || std::strtod(s.substr(v, e - v).c_str(), nullptr) > 0.0) return true;
    out = s.substr(0, v) + "12000" + s.substr(e);
  } else {
    size_t open = s.find('{'), close = s.rfind('}');
    if (open == std::string::npos || close == std::string::npos || close < open) return true;
    size_t last = close;
    while (last > open && std::isspace((unsigned char)s[last - 1])) last--;
    bool empty = (last == open + 1);
    std::string ins = std::string(empty ? "\n  " : ",\n  ") + KEY + ": 12000\n";
    out = s.substr(0, last) + ins + s.substr(close);
  }
  std::wstring bak = path + L".dxbak", tmp = path + L".dxtmp";
  if (GetFileAttributesW(bak.c_str()) == INVALID_FILE_ATTRIBUTES) CopyFileW(path.c_str(), bak.c_str(), TRUE);
  {
    std::ofstream f(tmp.c_str(), std::ios::binary | std::ios::trunc);
    if (!f) return true;
    f.write(out.data(), (std::streamsize)out.size());
    if (!f) { f.close(); DeleteFileW(tmp.c_str()); return true; }
  }
  if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    LogRow("ajuste", "settings.json: DESKTOP_TTI_UPDATE_CHECK_DEADLINE_MS=12000 (arranque aunque falle la actualizacion)");
  else DeleteFileW(tmp.c_str());
  return true;
}

// Downloads Discord's installer, verifies the Discord Inc. signature and runs
// it. Discord is not bundled because it cannot be redistributed.
#ifndef DX_SETUP_URL
#define DX_SETUP_URL L"https://discord.com/api/downloads/distributions/app/installers/latest?channel=stable&platform=win&arch=x64"
#endif
// On install, Discord always adds itself to Windows startup and clears the
// disabled flag; updates respect the existing setting. DiscordX installs
// silently, so it restores the startup state from before installation. Users
// can enable it later in Discord's Windows settings.
struct DiscordAutoStart {
  static constexpr const wchar_t *RUN = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
  static constexpr const wchar_t *APPROVED = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
  bool run = false;
  std::vector<BYTE> approval;   // empty if Windows had no approval entry for Discord
  void Save() {
    run = RegGetValueW(HKEY_CURRENT_USER, RUN, L"Discord", RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    DWORD sz = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, APPROVED, L"Discord", RRF_RT_REG_BINARY, nullptr, nullptr, &sz) == ERROR_SUCCESS && sz > 0) {
      approval.resize(sz);
      if (RegGetValueW(HKEY_CURRENT_USER, APPROVED, L"Discord", RRF_RT_REG_BINARY, nullptr, approval.data(), &sz) != ERROR_SUCCESS) approval.clear();
      else approval.resize(sz);
    }
  }
  void Restore() const {
    if (!run) {
      if (RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN, L"Discord") == ERROR_SUCCESS)
        LogRow("instalar", "Discord se habia puesto en el inicio de Windows; se quita, como estaba antes de instalar");
    } else if (!approval.empty() &&
               RegSetKeyValueW(HKEY_CURRENT_USER, APPROVED, L"Discord", REG_BINARY, approval.data(), (DWORD)approval.size()) == ERROR_SUCCESS) {
      LogRow("instalar", "se devuelve a Windows la marca de inicio de Discord que tenia antes de instalar");
    }
  }
};

namespace DiscordSetup {
  enum Result { RUNNING = 0, DONE, CANCELLED, NO_CONNECTION, BLOCKED, BAD_REPLY, BAD_SIGNATURE, NO_DISK, NOT_INSTALLED };
  static const char *NAMES[] = { "en curso", "instalado", "cancelado", "sin conexion", "conexion con Discord bloqueada o interceptada",
                                 "respuesta inesperada", "firma no valida", "no se pudo guardar", "el instalador no termino bien" };
  static std::atomic<uint64_t> got{0}, total{0};
  static std::atomic<bool> cancel{false}, installing{false};
  static std::atomic<int> result{RUNNING};
  static HWND label = nullptr, bar = nullptr, button = nullptr;

  static Result Download(const std::wstring &path) {
    URL_COMPONENTS u = {}; u.dwStructSize = sizeof(u);
    wchar_t host[256] = {}, res[1024] = {};
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = res; u.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(DX_SETUP_URL, 0, 0, &u)) return BAD_REPLY;
    HINTERNET s = WinHttpOpen(L"DiscordX", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return NO_CONNECTION;
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", res, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    Result out = NO_CONNECTION;
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
      DWORD code = 0, n = sizeof(code);
      WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &n, WINHTTP_NO_HEADER_INDEX);
      DWORD len = 0; n = sizeof(len);
      if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &len, &n, WINHTTP_NO_HEADER_INDEX)) total = len;
      if (code != 200) {
        LogRow("instalar", "Discord respondio " + std::to_string(code));
        out = BAD_REPLY;
      } else {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) out = NO_DISK;
        else {
          std::vector<uint8_t> buf(256 * 1024);
          for (;;) {
            if (cancel) { out = CANCELLED; break; }
            DWORD rd = 0, wr = 0;
            if (!WinHttpReadData(r, buf.data(), (DWORD)buf.size(), &rd)) { out = NO_CONNECTION; break; }
            if (rd == 0) { out = (total && got != total) ? NO_CONNECTION : DONE; break; }
            if (!WriteFile(f, buf.data(), rd, &wr, nullptr) || wr != rd) { out = NO_DISK; break; }
            got += rd;
          }
          CloseHandle(f);
        }
      }
    } else {
      DWORD e = GetLastError();
      LogRow("instalar", "error de red " + std::to_string(e));
      if (e == ERROR_WINHTTP_SECURE_FAILURE) out = BLOCKED;
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return cancel ? CANCELLED : out;
  }

  // Valid Windows signature and signed by Discord Inc.
  static bool SignedByDiscord(const std::wstring &path, HANDLE file) {
    WINTRUST_FILE_INFO fi = {}; fi.cbStruct = sizeof(fi); fi.pcwszFilePath = path.c_str(); fi.hFile = file;
    WINTRUST_DATA wd = {}; wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = WTD_UI_NONE; wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE; wd.pFile = &fi; wd.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    bool ok = false;
    if (WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, &wd) == 0) {
      CRYPT_PROVIDER_DATA *pd = WTHelperProvDataFromStateData(wd.hWVTStateData);
      CRYPT_PROVIDER_SGNR *sg = pd ? WTHelperGetProvSignerFromChain(pd, 0, FALSE, 0) : nullptr;
      CRYPT_PROVIDER_CERT *ce = sg ? WTHelperGetProvCertFromChain(sg, 0) : nullptr;
      wchar_t name[256] = {};
      if (ce && CertGetNameStringW(ce->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256) > 1)
        ok = wcscmp(name, L"Discord Inc.") == 0;
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, &wd);
    return ok;
  }

  static Result Work() {
    wchar_t tmp[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tmp) == 0) return NO_DISK;
    std::wstring dir = std::wstring(tmp) + L"DiscordX-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(dir.c_str(), nullptr)) return NO_DISK;
    std::wstring setup = dir + L"\\DiscordSetup.exe";
    Result out = Download(setup);
    if (out == DONE) {
      // Keep the file open without write sharing from verification until launch.
      HANDLE f = CreateFileW(setup.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
      if (f == INVALID_HANDLE_VALUE) out = NO_DISK;
      else {
        STARTUPINFOW si = {}; si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};
        std::wstring cmd = L"\"" + setup + L"\" -s", exe, app;
        installing = true;
        DiscordAutoStart autoStart;
        autoStart.Save();
        if (!SignedByDiscord(setup, f)) out = BAD_SIGNATURE;
        else if (cancel) out = CANCELLED;
        else if (!CreateProcessW(setup.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) out = NOT_INSTALLED;
        else {
          CloseHandle(pi.hThread);
          WaitForSingleObject(pi.hProcess, 15 * 60 * 1000);
          DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code);
          CloseHandle(pi.hProcess);
          LogRow("instalar", "el instalador de Discord termino con " + std::to_string(code));
          autoStart.Restore();
          for (int i = 0; i < 60 && !FindLatestDiscordExe(exe, app); i++) Sleep(500);
          out = FindLatestDiscordExe(exe, app) ? DONE : NOT_INSTALLED;
        }
        CloseHandle(f);
      }
    }
    DeleteFileW(setup.c_str());
    RemoveDirectoryW(dir.c_str());
    return out;
  }

  static LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
      case WM_TIMER: {
        if (result != RUNNING) { DestroyWindow(w); return 0; }
        wchar_t t[128];
        if (installing) {
          wcscpy(t, Tr(L"Instalando Discord...", L"Installing Discord..."));
          EnableWindow(button, FALSE);
          SendMessageW(bar, PBM_SETPOS, 100, 0);
        } else if (total > 0) {
          _snwprintf(t, 128, Tr(L"Descargando Discord: %.0f de %.0f MB", L"Downloading Discord: %.0f of %.0f MB"), got / 1048576.0, total / 1048576.0);
          SendMessageW(bar, PBM_SETPOS, (WPARAM)(got * 100 / total), 0);
        } else if (got > 0) _snwprintf(t, 128, Tr(L"Descargando Discord: %.0f MB", L"Downloading Discord: %.0f MB"), got / 1048576.0);
        else wcscpy(t, Tr(L"Conectando con discord.com...", L"Connecting to discord.com..."));
        wchar_t old[128] = {}; GetWindowTextW(label, old, 128);
        if (wcscmp(old, t) != 0) SetWindowTextW(label, t);
        return 0;
      }
      case WM_COMMAND:
        if (LOWORD(wp) != IDCANCEL) break;
        // fallthrough
      case WM_CLOSE:
        if (!installing) { cancel = true; EnableWindow(button, FALSE); }
        return 0;
      case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    return DefWindowProcW(w, m, wp, lp);
  }

  static Result RunOnce() {
    got = 0; total = 0; cancel = false; installing = false; result = RUNNING;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    INITCOMMONCONTROLSEX ic = { sizeof(ic), ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&ic);
    WNDCLASSEXW wc = {}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = Proc; wc.hInstance = hi;
    wc.lpszClassName = L"DiscordXInstalar"; wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    const DWORD style = WS_CAPTION | WS_SYSMENU;
    RECT rc = { 0, 0, 400, 130 }; AdjustWindowRect(&rc, style, FALSE);
    int W = rc.right - rc.left, H = rc.bottom - rc.top;
    HWND w = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"DiscordX", style, (GetSystemMetrics(SM_CXSCREEN) - W) / 2,
                             (GetSystemMetrics(SM_CYSCREEN) - H) / 2, W, H, nullptr, nullptr, hi, nullptr);
    label = CreateWindowExW(0, L"STATIC", Tr(L"Conectando con discord.com...", L"Connecting to discord.com..."), WS_CHILD | WS_VISIBLE, 20, 18, 360, 20, w, nullptr, hi, nullptr);
    bar = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE, 20, 46, 360, 14, w, nullptr, hi, nullptr);
    button = CreateWindowExW(0, L"BUTTON", Tr(L"Cancelar", L"Cancel"), WS_CHILD | WS_VISIBLE | WS_TABSTOP, 290, 80, 90, 30, w, (HMENU)(INT_PTR)IDCANCEL, hi, nullptr);
    NONCLIENTMETRICSW nm = {}; nm.cbSize = sizeof(nm);
    HFONT font = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(nm), &nm, 0) ? CreateFontIndirectW(&nm.lfMessageFont) : nullptr;
    if (font) for (HWND h : { label, button }) SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    ShowWindow(w, SW_SHOWNORMAL); SetForegroundWindow(w);
    SetTimer(w, 1, 100, nullptr);
    std::thread worker([]() { result = Work(); });
    MSG msg;
    while (IsWindow(w) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
      if (!IsDialogMessageW(w, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (IsWindow(w)) { cancel = true; DestroyWindow(w); PostQuitMessage(0); }   // exit requested during download
    worker.join();
    if (font) DeleteObject(font);
    return (Result)result.load();
  }
}

static bool InstallOfficialDiscordIfMissing() {
  std::wstring exe, dir;
  if (FindLatestDiscordExe(exe, dir) || AnyDiscordExeRunning()) return true;
  HANDLE one = CreateMutexW(nullptr, TRUE, L"Local\\DiscordX-Instalando");
  if (GetLastError() == ERROR_ALREADY_EXISTS) { if (one) CloseHandle(one); return false; }
  DiscordSetup::Result r;
  for (;;) {
    LogRow("instalar", "Discord no esta instalado: se descarga de discord.com");
    r = DiscordSetup::RunOnce();
    LogRow("instalar", DiscordSetup::NAMES[r]);
    if (r == DiscordSetup::DONE || r == DiscordSetup::CANCELLED) break;
    const wchar_t *why = Tr(L"Discord no respondió como se esperaba. Prueba dentro de un rato.",
                            L"Discord did not respond as expected. Try again later.");
    if (r == DiscordSetup::NO_CONNECTION) why = Tr(L"No se pudo conectar con Discord. Comprueba tu conexión a internet.",
                                                   L"Could not connect to Discord. Check your internet connection.");
    else if (r == DiscordSetup::BLOCKED) why = Tr(L"Esta red bloquea o intercepta la conexión con Discord. Suele pasar en redes de "
                                                 L"trabajo o escuela.\n\nConéctate a otra red y pulsa Reintentar.",
                                                 L"This network blocks or intercepts the connection to Discord. It usually happens on work or "
                                                 L"school networks.\n\nConnect to another network and press Retry.");
    else if (r == DiscordSetup::BAD_SIGNATURE) why = Tr(L"El archivo descargado no está firmado por Discord, asi que no se ha abierto.",
                                                       L"The downloaded file is not signed by Discord, so it was not opened.");
    else if (r == DiscordSetup::NO_DISK) why = Tr(L"No se pudo guardar el instalador. Comprueba que quede espacio en el disco.",
                                                  L"Could not save the installer. Check that there is free disk space.");
    else if (r == DiscordSetup::NOT_INSTALLED) why = Tr(L"El instalador de Discord no terminó bien.",
                                                        L"The Discord installer did not finish correctly.");
    std::wstring msg = std::wstring(Tr(L"No se pudo instalar Discord.\n\n", L"Could not install Discord.\n\n")) + why;
    if (MessageBoxW(nullptr, msg.c_str(), L"DiscordX", MB_RETRYCANCEL | MB_ICONWARNING | MB_SETFOREGROUND) != IDRETRY) break;
  }
  if (one) CloseHandle(one);
  return r == DiscordSetup::DONE;
}

// Official Discord with its normal data, outside DXA's job. If it is already
// open, Windows focuses that window instead of opening another.
static void LaunchUngovernedDiscord() {
  std::wstring exe, dir;
  if (!FindLatestDiscordExe(exe, dir)) {
    if (!InstallOfficialDiscordIfMissing()) return;
    if (!FindLatestDiscordExe(exe, dir)) return;
  }
  ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
}

static void LaunchOfficialDiscord(bool startMinimized = false) {
  if (g_hwnd) SetTimer(g_hwnd, TIMER_DXA, 1, nullptr);

  // Serialize launches between DiscordX processes; the launcher mutex is
  // created after some startup paths can already request a launch.
  struct LaunchLock {
    HANDLE h = CreateMutexW(nullptr, FALSE, L"Local\\DiscordX-Discord-Launch-v21");
    bool owned = false;
    LaunchLock() { if (h) owned = WaitForSingleObject(h, 60000) == WAIT_OBJECT_0; }
    ~LaunchLock() { if (owned) ReleaseMutex(h); if (h) CloseHandle(h); }
  } launchLock;

  auto attachExisting = [&]() -> bool {
    auto pids = FindGovernedDiscordPids();
    if (pids.empty()) return false;
    AttachGovernedToJob(pids);
    if (!startMinimized) FocusDiscordWindow(pids);
    return true;
  };

  if (attachExisting()) return;

  std::wstring exe, dir;
  if (!FindLatestDiscordExe(exe, dir)) {
    if (startMinimized || !InstallOfficialDiscordIfMissing()) return;
    if (!FindLatestDiscordExe(exe, dir)) return;
    if (attachExisting()) return;
  }
  const bool firstRun = GetFileAttributesW((dir + L"\\installer.db").c_str()) != INVALID_FILE_ATTRIBUTES;
  const std::wstring governedData = GetGovernedDiscordDataDir();
  EnsureDir(governedData);
  EnsureUpdateFailOpen();
  if (attachExisting()) return;

  std::wstring cmd = L"\"" + exe + L"\"" + (firstRun ? L" --squirrel-firstrun" : L"") + L" --multi-instance --enable-gpu-rasterization --enable-zero-copy "
    L"--disable-features=BackForwardCache,SpareRendererForSitePerProcess,MediaRouter,DialMediaRouteProvider,HardwareMediaKeyHandling "
    L"--disable-background-networking --disable-component-update --disable-sync --disable-extensions";
  if (startMinimized) cmd += L" --start-minimized";
  STARTUPINFOW si = {};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi = {};
  EnsureManagedJob();
  DWORD createFlags = CREATE_SUSPENDED | (startMinimized ? NORMAL_PRIORITY_CLASS : HIGH_PRIORITY_CLASS);
  const std::wstring oldDataDir = GetEnvVar(L"DISCORD_USER_DATA_DIR");
  SetEnvironmentVariableW(L"DISCORD_USER_DATA_DIR", governedData.c_str());
  const BOOL created = CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE,
                                      createFlags,
                                      nullptr, dir.c_str(), &si, &pi);
  SetEnvironmentVariableW(L"DISCORD_USER_DATA_DIR", oldDataDir.empty() ? nullptr : oldDataDir.c_str());
  if (created) {
    const bool inJob = g_managedJob && AssignProcessToJobObject(g_managedJob, pi.hProcess);
    SaveGovernedPid(pi.hProcess, pi.dwProcessId);
    ResumeThread(pi.hThread);
    if (firstRun) LogRow("abrir", "primer arranque tras instalar: --squirrel-firstrun, como el instalador de Discord");
    if (!inJob) LogRow("abrir", "no se pudo aislar el proceso: DXA no gobernara esta instancia");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (!startMinimized) {
      StartParallelFilePrewarm(dir);
      StartBootPriorityBoost();
    }
  }
}

static bool DetectVoice(const std::vector<PSample> &samples) {
  std::unordered_set<DWORD> udpOwners;
  auto scanAf = [&](ULONG af) {
    DWORD sz = 0;
    GetExtendedUdpTable(nullptr, &sz, FALSE, af, UDP_TABLE_OWNER_PID, 0);
    if (sz == 0) return;
    std::vector<uint8_t> buf(sz + 4096);
    sz = (DWORD)buf.size();
    if (GetExtendedUdpTable(buf.data(), &sz, FALSE, af, UDP_TABLE_OWNER_PID, 0) != NO_ERROR) return;
    if (af == AF_INET) {
      auto *t = reinterpret_cast<MIB_UDPTABLE_OWNER_PID*>(buf.data());
      for (DWORD i = 0; i < t->dwNumEntries; i++) udpOwners.insert(t->table[i].dwOwningPid);
    } else {
      auto *t = reinterpret_cast<MIB_UDP6TABLE_OWNER_PID*>(buf.data());
      for (DWORD i = 0; i < t->dwNumEntries; i++) udpOwners.insert(t->table[i].dwOwningPid);
    }
  };
  scanAf(AF_INET);
  scanAf(AF_INET6);

  bool udp = false;
  for (const auto &s : samples) {
    if (s.role != ProcRole::Network && udpOwners.count(s.pid)) { udp = true; break; }
  }
  double now = NowSec();
  double dt = g_lastVoiceCheck < 0 ? 0.0 : (now - g_lastVoiceCheck);
  g_lastVoiceCheck = now;
  bool mediaBusy = false;
  for (const auto &s : samples) {
    if (s.role != ProcRole::Audio && s.role != ProcRole::VideoCapture) continue;
    auto it = g_prevAudioCpu.find(s.pid);
    if (s.ageSec >= 20.0 && dt > 0.0 && it != g_prevAudioCpu.end() && (s.cpuSec - it->second) >= 0.0075 * dt) mediaBusy = true;
    g_prevAudioCpu[s.pid] = s.cpuSec;
  }
  if (udp) g_voiceStreak = 5;
  else if (mediaBusy) g_voiceStreak = std::min(g_voiceStreak + 1, 5);
  else g_voiceStreak = std::max(g_voiceStreak - 1, 0);
  return g_voiceStreak >= 2;
}

static bool SteadyCall(bool voice, double now) {
  if (voice) {
    if (g_voiceSince < 0) g_voiceSince = now;
    g_noVoiceSince = -1.0;
    if ((now - g_voiceSince) >= 8.0) g_inCall = true;
    return g_inCall;
  }
  g_voiceSince = -1.0;
  if (g_noVoiceSince < 0) g_noVoiceSince = now;
  if (g_inCall && (now - g_noVoiceSince) >= 20.0) g_inCall = false;
  return g_inCall;
}

static void ReadMem(HANDLE h, double &wsMB, double &privMB) {
  PROCESS_MEMORY_COUNTERS_EX pmc = {};
  pmc.cb = sizeof(pmc);
  if (GetProcessMemoryInfo(h, reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc), sizeof(pmc))) {
    wsMB = pmc.WorkingSetSize / 1048576.0;
    privMB = pmc.PrivateUsage / 1048576.0;
  }
}

static bool ZpcRegionOk(HANDLE h, const MEMORY_BASIC_INFORMATION &mbi) {
  (void)h;
  return mbi.State == MEM_COMMIT
    && (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0
    && (mbi.Protect & PAGE_READABLE) != 0
    && (mbi.Type == MEM_PRIVATE
        || ((mbi.Type == MEM_MAPPED || mbi.Type == MEM_IMAGE) && (mbi.Protect & PAGE_NOCACHE_OR_WC) == 0));
}

static void RecordPageRefault(ZpcState &st, uintptr_t pa) {
#ifdef DXA_SIN_PROTECCION
  (void)st; (void)pa; return;
#endif
  uint8_t &heat = st.hot[pa];
  heat = (uint8_t)std::min<int>(ZPC_HOT_MAX, heat + ZPC_HOT_HIT);
}

static int64_t PageInPages(HANDLE h, const std::vector<uintptr_t> &pages) {
  if (pages.empty()) return 0;
  int64_t got = 0;
  uintptr_t regEnd = 0;
  bool regOk = false;
  for (size_t off = 0; off < pages.size(); off += PAGEIN_BATCH_PAGES) {
    int n = (int)std::min<size_t>(PAGEIN_BATCH_PAGES, pages.size() - off);
    for (int i = 0; i < n; i++) {
      g_wsExBuf[i].VirtualAddress = (PVOID)pages[off + i];
      g_wsExBuf[i].VirtualAttributes.Flags = 0;
    }
    if (!QueryWorkingSetEx(h, g_wsExBuf.data(), (DWORD)(n * sizeof(PSAPI_WORKING_SET_EX_INFORMATION)))) continue;
    int idx = 0;
    while (idx < n) {
      if ((g_wsExBuf[idx].VirtualAttributes.Flags & 1) != 0) { idx++; continue; }
      uintptr_t pa = pages[off + idx];
      if (pa >= regEnd) {
        MEMORY_BASIC_INFORMATION mbi = {};
        if (VirtualQueryEx(h, (LPCVOID)pa, &mbi, sizeof(mbi)) == 0) { regOk = false; regEnd = pa + 4096; idx++; continue; }
        regEnd = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        regOk = ZpcRegionOk(h, mbi);
      }
      if (!regOk) { idx++; continue; }
      uintptr_t runStart = pa, runEnd = pa + 4096;
      int runPages = 1;
      idx++;
      while (idx < n && runPages < 256 && (g_wsExBuf[idx].VirtualAttributes.Flags & 1) == 0 &&
             pages[off + idx] == runEnd && runEnd < regEnd) {
        runEnd += 4096; runPages++; idx++;
      }
      SIZE_T rd = 0;
      if (ReadProcessMemory(h, (LPCVOID)runStart, g_pageInBuf.data(), (SIZE_T)runPages * 4096ULL, &rd)) {
        got += (int64_t)(rd / 4096ULL);
      }
    }
  }
  return got;
}

static int64_t CompressPass(HANDLE h, ZpcState &st, uint8_t protect, int64_t &refaulted,
                            bool track = true, const std::vector<uintptr_t> *res = nullptr) {
  refaulted = 0;
  if (!pNtUnlockVirtualMemory) return 0;
  if (!res && LoadResident(h, g_resident)) res = &g_resident;
  // Cooldown without a clock: each pass lowers protection one step; every page
  // or chunk that returns adds +2. Pages Discord still uses stay protected;
  // unused ones are freed within a few passes. DxaTick sets the pass rhythm,
  // so this cannot loop.
  {
    for (auto it = st.hot.begin(); it != st.hot.end();) {
      if (it->second <= 1) it = st.hot.erase(it);
      else { it->second--; ++it; }
    }
  }

  std::vector<ZpcRegion> regions;
  regions.reserve(256);
  uintptr_t scanAddr = 0x10000;
  constexpr uintptr_t END_ADDR = 0x7FFFFFFF0000ULL;
  MEMORY_BASIC_INFORMATION mbi = {};
  PROCESS_MEMORY_COUNTERS_EX pmcMap = {}; pmcMap.cb = sizeof(pmcMap);
  SIZE_T commitNow = GetProcessMemoryInfo(h, reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmcMap), sizeof(pmcMap)) ? pmcMap.PrivateUsage : (SIZE_T)-2;
  bool mapFresh = (commitNow != st.regsCommit);
  std::vector<ZpcRegRaw> &regs = st.regsCache;
  if (mapFresh) regs.clear();
  while (mapFresh && scanAddr < END_ADDR) {
    if (VirtualQueryEx(h, (LPCVOID)scanAddr, &mbi, sizeof(mbi)) == 0) break;
    uintptr_t b0 = (uintptr_t)mbi.BaseAddress;
    if (mbi.RegionSize == 0) break;
    if (mbi.State == MEM_COMMIT) regs.push_back({ b0, (size_t)mbi.RegionSize, mbi.Type, mbi.Protect, ZpcRegionOk(h, mbi) });
    uintptr_t n0 = b0 + mbi.RegionSize;
    if (n0 <= scanAddr) break;
    scanAddr = n0;
  }
  if (mapFresh) st.regsCommit = commitNow;
  for (const auto &rr : regs) {
    if (!rr.ok) continue;
    mbi = {};
    mbi.BaseAddress = (PVOID)rr.base; mbi.RegionSize = rr.size; mbi.Type = rr.type; mbi.Protect = rr.protect; mbi.State = MEM_COMMIT;
    uintptr_t baseA = rr.base;
    size_t sz = rr.size;
    uintptr_t nextA = baseA + sz;
    if (res) {
      auto r0 = std::lower_bound(res->begin(), res->end(), baseA);
      bool anyRes = (r0 != res->end() && *r0 < nextA);
      auto o0 = std::lower_bound(st.trimmed.begin(), st.trimmed.end(), baseA);
      bool anyOld = (o0 != st.trimmed.end() && *o0 < nextA);
      if (!anyRes && !anyOld) continue;
    }
    regions.push_back({ baseA, sz, mbi.Type, mbi.Protect });
  }
  // Regions in address order, matching the map. With no per-pass budget there
  // is no need to rank by age or compressibility, and trimmed pages come out
  // already sorted.

  const auto &old = st.trimmed;
  std::vector<uint8_t> oldVisited(old.size(), 0);
  st.batch.clear();
  g_nextBuf.clear();
  int64_t trimmed = 0;
  int64_t privResident = 0;

  // No per-tick budget: try to free every cold page in every region in one
  // pass. Adaptive hot protection is the only limit; it is learned from real
  // refaults, not from an MB quota.
  for (const auto &reg : regions) {
    uint8_t protEff = protect;
    size_t oi = (size_t)(std::lower_bound(old.begin(), old.end(), reg.baseA) - old.begin());
    const uintptr_t regEndA = reg.baseA + reg.size;
    g_regAddr.clear();
    if (res) {
      auto r0 = std::lower_bound(res->begin(), res->end(), reg.baseA);
      auto r1 = std::lower_bound(r0, res->end(), regEndA);
      auto o0 = old.begin() + oi;
      auto o1 = std::lower_bound(o0, old.end(), regEndA);
      std::set_union(r0, r1, o0, o1, std::back_inserter(g_regAddr));
    } else {
      for (uintptr_t a = reg.baseA; a < regEndA; a += 4096) g_regAddr.push_back(a);
    }
    size_t totalPages = g_regAddr.size();

    for (size_t off = 0; off < totalPages; off += PAGEIN_BATCH_PAGES) {
      int n = (int)std::min<size_t>(PAGEIN_BATCH_PAGES, totalPages - off);
      const uintptr_t *A = g_regAddr.data() + off;
      int nq = 0;
      for (int i = 0; i < n; i++) {
        g_attr[i] = 0;
        if (!res || std::binary_search(res->begin(), res->end(), A[i])) {
          g_wsExBuf[nq].VirtualAddress = (PVOID)A[i];
          g_wsExBuf[nq].VirtualAttributes.Flags = 0;
          g_attrIdx[nq++] = i;
        }
      }
      if (nq > 0) {
        if (!QueryWorkingSetEx(h, g_wsExBuf.data(), (DWORD)(nq * sizeof(PSAPI_WORKING_SET_EX_INFORMATION)))) continue;
        for (int q = 0; q < nq; q++) g_attr[g_attrIdx[q]] = g_wsExBuf[q].VirtualAttributes.Flags;
      }

      int runStart = -1;
      for (int i = 0; i <= n; i++) {
        bool cand = false, keepTracked = false;
        uintptr_t pa = i < n ? A[i] : 0;
        bool gap = (runStart >= 0 && i < n && i > 0 && A[i] != A[i - 1] + 4096);
        if (gap) {
          // The run ends at a gap of non-resident pages: trim what was accumulated.
          PVOID ba = (PVOID)A[runStart];
          SIZE_T sz = (SIZE_T)(i - runStart) * 4096;
          LONG status = pNtUnlockVirtualMemory(h, &ba, &sz, 1);
          if (status == 0 || (uint32_t)status == 0xC000002Au) {
            int cnt = i - runStart;
            for (int k = runStart; k < i; k++) { g_nextBuf.push_back(A[k]); st.batch.push_back(A[k]); }
            trimmed += cnt;
            if (reg.type == MEM_PRIVATE) privResident = std::max<int64_t>(0, privResident - cnt);
          }
          runStart = -1;
        }
        if (i < n) {
          ULONG_PTR attr = g_attr[i];
          bool valid = (attr & 1) != 0;
          while (oi < old.size() && old[oi] < pa) oi++;
          bool wasTrimmed = (oi < old.size() && old[oi] == pa);
          if (wasTrimmed) {
            oldVisited[oi] = 1;
            if (valid) refaulted++;
          }
          if (wasTrimmed && valid) {
            RecordPageRefault(st, pa);
          } else if (wasTrimmed) {
            keepTracked = true;
          }
          // Valid, non-locked/non-large; clean MEM_IMAGE/MEM_MAPPED go straight to standby (no compressed or disk cost).
          bool nonShared = ((attr >> 15) & 1) == 0;
          if (valid && (nonShared || reg.type == MEM_IMAGE || reg.type == MEM_MAPPED)) {
            if (nonShared && reg.type == MEM_PRIVATE) privResident++;
            if (((attr >> 22) & 3) == 0) {
              auto hit = st.hot.find(pa);
              cand = !(hit != st.hot.end() && hit->second >= protEff);
            }
          }
        }
        if (!cand && runStart >= 0) {
          PVOID ba = (PVOID)A[runStart];
          SIZE_T sz = (SIZE_T)(i - runStart) * 4096;
          LONG status = pNtUnlockVirtualMemory(h, &ba, &sz, 1);
          if (status == 0 || (uint32_t)status == 0xC000002Au) {
            int cnt = i - runStart;
            for (int k = runStart; k < i; k++) { g_nextBuf.push_back(A[k]); st.batch.push_back(A[k]); }
            trimmed += cnt;
            if (reg.type == MEM_PRIVATE) privResident = std::max<int64_t>(0, privResident - cnt);
          }
          runStart = -1;
        }
        if (keepTracked) g_nextBuf.push_back(pa);
        if (cand && runStart < 0) runStart = i;
      }
    }
  }
  // Keep only trimmed pages still in committed regions: addresses Discord
  // released cannot return and must not grow the tracking vector forever.
  const size_t sortedPart = g_nextBuf.size();
  size_t regScan = 0;
  for (size_t i = 0; i < old.size(); i++) {
    if (oldVisited[i]) continue;
    uintptr_t pa = old[i];
    while (regScan < regs.size() && regs[regScan].base + regs[regScan].size <= pa) regScan++;
    if (regScan < regs.size() && pa >= regs[regScan].base && pa < regs[regScan].base + regs[regScan].size) {
      g_nextBuf.push_back(pa);
    }
  }
  // Two already-sorted runs (visited regions and unvisited remainder): merge.
  std::inplace_merge(g_nextBuf.begin(), g_nextBuf.begin() + sortedPart, g_nextBuf.end());
  st.privResMB = privResident * 4.0 / 1024.0;
  if (track) st.trimmed = g_nextBuf;
  else { st.trimmed.clear(); std::vector<uintptr_t>().swap(st.batch); }
  return trimmed;
}

// Direct pass: empty the whole process at once without listing its pages.
// Audio and video processes do not use this path. Count what actually left.
// A random page Discord currently has in RAM (the pass will remove it). Right
// after a pass only returned pages remain, so the list is usually short.
static uint32_t g_probeRng = GetTickCount() | 1;
static uintptr_t PickProbePage(HANDLE h) {
  if (g_wsRaw.size() < 65536) g_wsRaw.resize(65536);
  for (int tries = 0; tries < 5; tries++) {
    if (QueryWorkingSet(h, g_wsRaw.data(), (DWORD)(g_wsRaw.size() * sizeof(ULONG_PTR)))) {
      size_t n = std::min<size_t>((size_t)g_wsRaw[0], g_wsRaw.size() - 1);
      if (n == 0) return 0;
      g_probeRng = g_probeRng * 1664525u + 1013904223u;
      uintptr_t va = (uintptr_t)g_wsRaw[1 + (size_t)(((uint64_t)g_probeRng * n) >> 32)] & ~(uintptr_t)4095;
      return va < 0x7FFFFFFF0000ULL ? va : 0;
    }
    if (GetLastError() != ERROR_BAD_LENGTH) return 0;
    g_wsRaw.resize(std::max((size_t)g_wsRaw[0] + 1 + 16384, g_wsRaw.size() * 2));
  }
  return 0;
}
static int64_t FastPass(HANDLE h, ZpcState &st) {
  PROCESS_MEMORY_COUNTERS m0 = {}, m1 = {}; m0.cb = m1.cb = sizeof(m0);
  st.probePage = PickProbePage(h);
  if (!GetProcessMemoryInfo(h, &m0, sizeof(m0)) || !EmptyWorkingSet(h) || !GetProcessMemoryInfo(h, &m1, sizeof(m1))) return 0;
  g_resident.clear();
  st.trimmed.clear();
  st.privResMB = m1.WorkingSetSize / 1048576.0;
  return m0.WorkingSetSize > m1.WorkingSetSize ? (int64_t)((m0.WorkingSetSize - m1.WorkingSetSize) / 4096) : 0;
}

static void UpdateTooltip(double wsMB) {
  wchar_t buf[128];
  const std::wstring version = GetAppVersion();
  if (wsMB > 0) _snwprintf(buf, 128, L"DiscordX %s (DXA v21) | %.0f MB (%S)", version.c_str(), wsMB, g_currentState.c_str());
  else _snwprintf(buf, 128, Tr(L"DiscordX %s (DXA v21) | Discord cerrado", L"DiscordX %s (DXA v21) | Discord closed"), version.c_str());
  if (g_lastTooltip == buf) return;
  g_lastTooltip = buf;
  wcsncpy(g_nid.szTip, buf, 127);
  g_nid.szTip[127] = 0;
  Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void SetLanguage(bool english) {
  if (g_english == english) return;
  g_english = english;
  SaveLanguage();
  UpdateTooltip(g_lastPrivResMB > 0 ? g_lastPrivResMB : g_lastWsMB);
  MessageBoxW(nullptr, Tr(L"Idioma cambiado a Español.", L"Language changed to English."),
              L"DiscordX", MB_OK | MB_ICONINFORMATION);
}

static bool IsLaunchAtLoginEnabled() {
  HKEY k = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
  DWORD type = 0, sz = 0;
  bool ok = (RegQueryValueExW(k, L"DiscordX", nullptr, &type, nullptr, &sz) == ERROR_SUCCESS);
  RegCloseKey(k);
  return ok;
}

static void SetLaunchAtLogin(bool enable) {
  HKEY k = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_WRITE, &k) != ERROR_SUCCESS) return;
  if (enable) {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring val = L"\"" + std::wstring(exe) + L"\" --hidden";
    RegSetValueExW(k, L"DiscordX", 0, REG_SZ, (const BYTE*)val.c_str(), (DWORD)((val.size() + 1) * sizeof(wchar_t)));
  } else {
    RegDeleteValueW(k, L"DiscordX");
  }
  RegCloseKey(k);
}

static void CreateShortcut(const std::wstring &lnk, const std::wstring &target, const std::wstring &dir,
                           const std::wstring &ico, const std::wstring &description = L"") {
  IShellLinkW *sl = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) {
    sl->SetPath(target.c_str());
    sl->SetWorkingDirectory(dir.c_str());
    sl->SetIconLocation(ico.c_str(), 0);
    const std::wstring desc = description.empty()
      ? (L"DiscordX " + GetAppVersion() + L" (DXA v21)")
      : description;
    sl->SetDescription(desc.c_str());
    IPersistFile *pf = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
      pf->Save(lnk.c_str(), TRUE);
      pf->Release();
    }
    sl->Release();
  }
}

static bool InstallSelf(bool showMsg) {
  const std::wstring installDir = GetInstallDir();
  const std::wstring installedExe = GetInstalledExe();
  if (!EnsureDir(installDir)) {
    MessageBoxW(nullptr, Tr(L"No se pudo crear la carpeta de instalación de DiscordX.",
                            L"Could not create the DiscordX installation folder."),
                L"DiscordX", MB_OK | MB_ICONERROR);
    return false;
  }

  wchar_t current[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, current, MAX_PATH);
  if (_wcsicmp(current, installedExe.c_str()) != 0) {
    if (!CopyFileW(current, installedExe.c_str(), FALSE)) {
      const DWORD error = GetLastError();
      wchar_t msg[512];
      _snwprintf(msg, 512,
        Tr(L"No se pudo copiar DiscordX a:\n%s\n\nError %lu. Si ya hay una versión abierta, ciérrala y prueba otra vez.",
           L"Could not copy DiscordX to:\n%s\n\nError %lu. If a version is already open, close it and try again."),
        installedExe.c_str(), (unsigned long)error);
      MessageBoxW(nullptr, msg, L"DiscordX", MB_OK | MB_ICONERROR);
      return false;
    }
  }

  wchar_t desk[MAX_PATH] = {}, progs[MAX_PATH] = {};
  SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desk);
  SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, progs);
  const std::wstring startDir = std::wstring(progs) + L"\\DiscordX";
  EnsureDir(startDir);

  CreateShortcut(std::wstring(desk) + L"\\DiscordX.lnk", installedExe, installDir, installedExe);
  CreateShortcut(startDir + L"\\DiscordX.lnk", installedExe, installDir, installedExe);

  std::wstring discordExe, discordDir;
  if (FindLatestDiscordExe(discordExe, discordDir)) {
    CreateShortcut(startDir + L"\\Discord sin DiscordX.lnk", discordExe, discordDir, discordExe,
                   Tr(L"Discord oficial, sin DiscordX", L"Official Discord, without DiscordX"));
  }

  HKEY k = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiscordX",
                      0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
    auto set = [&](const wchar_t *name, const std::wstring &value) {
      RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)value.c_str(),
                     (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    };
    set(L"DisplayName", L"DiscordX");
    set(L"DisplayVersion", GetAppVersion());
    set(L"Publisher", L"JX");
    set(L"DisplayIcon", installedExe);
    set(L"InstallLocation", installDir);
    set(L"UninstallString", L"\"" + installedExe + L"\" --desinstalar");
    const DWORD one = 1;
    RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegCloseKey(k);
  }

  if (showMsg) {
    const std::wstring msg = L"DiscordX " + GetAppVersion() +
      Tr(L" instalado en:\n", L" installed in:\n") + installDir +
      Tr(L"\n\n- Acceso directo en Escritorio y Menú Inicio.\n"
         L"- DiscordX abre su propia instancia de Discord; el Discord oficial se abre aparte.\n"
         L"- Si no tenías Discord, se instala ahora.",
         L"\n\n- Desktop and Start Menu shortcuts.\n"
         L"- DiscordX opens its own Discord instance; the official Discord opens separately.\n"
         L"- If you did not have Discord, it is installed now.");
    MessageBoxW(nullptr, msg.c_str(), L"DiscordX", MB_OK | MB_ICONINFORMATION);
  }
  return true;
}

static void UninstallSelf(bool showMsg) {
  const bool installed = IsInstalled();
  wchar_t desk[MAX_PATH] = {}, progs[MAX_PATH] = {};
  SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desk);
  SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, progs);
  const std::wstring startDir = std::wstring(progs) + L"\\DiscordX";
  DeleteFileW((std::wstring(desk) + L"\\DiscordX.lnk").c_str());
  DeleteFileW((startDir + L"\\DiscordX.lnk").c_str());
  DeleteFileW((startDir + L"\\Discord sin DiscordX.lnk").c_str());
  RemoveDirectoryW(startDir.c_str());
  RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiscordX");
  if (installed) {
    MoveFileExW(GetInstalledExe().c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
  }
  if (showMsg) {
    MessageBoxW(nullptr,
      Tr(L"DiscordX desinstalado.\n\n"
         L"Los datos y registros quedan en %APPDATA%\\DiscordX. Puedes borrarlos a mano.",
         L"DiscordX uninstalled.\n\n"
         L"Data and logs remain in %APPDATA%\\DiscordX. You can delete them manually."),
      L"DiscordX", MB_OK | MB_ICONINFORMATION);
  }
}

static void IntegrateAsSingleApp(bool showMsg) {
  InstallOfficialDiscordIfMissing();
  InstallSelf(showMsg);
}

static void OptimizeDiscordDisk(bool showDialog) {
  wchar_t roaming[MAX_PATH] = {};
  if (GetEnvironmentVariableW(L"APPDATA", roaming, MAX_PATH) == 0) return;
  const std::wstring bases[] = {
    std::wstring(roaming) + L"\\discord",
    GetGovernedDiscordDataDir() + L"\\discord",
  };
  const wchar_t *dirs[] = { L"Cache", L"IndexedDB", L"Service Worker", L"blob_storage", L"Local Storage" };
  int compacted = 0;
  for (const auto &base : bases) {
    for (auto *sub : dirs) {
      std::wstring full = base + L"\\" + sub;
      if (GetFileAttributesW(full.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
      std::wstring cmd = L"compact.exe /c /s:\"" + full + L"\" /i /q";
      STARTUPINFOW si = {}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
      PROCESS_INFORMATION pi = {};
      if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, IDLE_PRIORITY_CLASS | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 15000);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        compacted++;
      }
    }
  }
  if (showDialog) {
    wchar_t msg[512];
    _snwprintf(msg, 512,
      Tr(L"Disco de Discord optimizado:\n- Carpetas frías comprimidas (NTFS): %d\n- Code Cache, GPUCache y binarios app-* intactos sin comprimir (arranque rápido).",
         L"Discord disk optimized:\n- Cold folders compressed (NTFS): %d\n- Code Cache, GPUCache and app-* binaries left uncompressed (fast startup)."),
      compacted);
    MessageBoxW(nullptr, msg, Tr(L"DiscordX — Disco", L"DiscordX — Disk"), MB_OK | MB_ICONINFORMATION);
  }
}

static void CloseDiscordCompletely() {
  for (DWORD pid : GetDiscordPids()) {
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (h) { TerminateProcess(h, 0); CloseHandle(h); }
  }
  ClearGovernedPid();
  g_governedFallbackAt = -1.0;
  g_governedFallbackPids.clear();
  g_roleCache.clear();
  g_zpc.clear();
}

static void ResetAllDiscordPolicies() {
  for (DWORD pid : GetDiscordPids()) {
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_SET_QUOTA | PROCESS_SET_INFORMATION, FALSE, pid);
    if (!h) continue;
    SetPriorityClass(h, NORMAL_PRIORITY_CLASS);
    SetEcoMode(h, false);
    SetMemoryPriority(h, MEMORY_PRIORITY_NORMAL);
    CloseHandle(h);
  }
}

static void ShutdownAll(const std::string &why) {
  if (g_keepAwake) { SetThreadExecutionState(ES_CONTINUOUS); g_keepAwake = false; }
  ResetAllDiscordPolicies();
  DxaLearn::Save();
  LogRow("salida", why);
}

// Rhythm diagnostic log (enabled only with DXA_LOG_RITMO).
static bool LogRitmoOn() {
  static const bool on = GetEnvironmentVariableW(L"DXA_LOG_RITMO", nullptr, 0) > 0;
  return on;
}
// Real compressibility per process role: each pass reads one random resident
// private page and compresses it with Windows' XPRESS codec; average samples.
namespace CompProbe {
  static double n[8] = {}, mean[8] = {}, msN = 0.0, msMean = 0.0;
  static double CostMs() { return msMean; }   // CPU ms per compressed page
  static double ownN = 0.0, ownMs = 0.0;
  static void Own(const uint8_t *page) {
    typedef LONG (NTAPI *PFN_S)(USHORT, PULONG, PULONG);
    typedef LONG (NTAPI *PFN_C)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, ULONG, PULONG, PVOID);
    typedef LONG (NTAPI *PFN_D)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG, PVOID);
    static HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    static PFN_S sz = reinterpret_cast<PFN_S>(GetProcAddress(nt, "RtlGetCompressionWorkSpaceSize"));
    static PFN_C co = reinterpret_cast<PFN_C>(GetProcAddress(nt, "RtlCompressBuffer"));
    static PFN_D de = reinterpret_cast<PFN_D>(GetProcAddress(nt, "RtlDecompressBufferEx"));
    static std::vector<uint8_t> w;
    ULONG a = 0, b = 0, f = 0, g = 0;
    if (!page || !sz || !co || !de) return;
    if (w.empty()) { if (sz(3, &a, &b) != 0) return; w.resize(std::max(a, b)); }
    uint8_t out[4096], back[4096];
    double c0 = 0.0;
    for (int turn = 0; turn < 2; turn++) {   // first turn warms DXA's code/memory; measure the second
      c0 = CpuMs();
      if (co(3, (PUCHAR)page, 4096, out, sizeof(out), 4096, &f, w.data()) < 0) return;
      de(3, back, sizeof(back), out, f, &g, w.data());
    }
    ownN += 1.0; ownMs += (std::max(0.0, CpuMs() - c0) - ownMs) / ownN;
  }
  typedef LONG (NTAPI *PFN_WsSize)(USHORT, PULONG, PULONG);
  typedef LONG (NTAPI *PFN_Comp)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, ULONG, PULONG, PVOID);
  static void Sample(HANDLE h, int role, const std::vector<ZpcRegRaw> &regs, const std::vector<uintptr_t> &res) {
    static PFN_Comp comp = nullptr;
    static std::vector<uint8_t> ws;
    static uint32_t rng = GetTickCount() | 1;
    if (!comp) {
      HMODULE nt = GetModuleHandleW(L"ntdll.dll");
      auto sz = reinterpret_cast<PFN_WsSize>(GetProcAddress(nt, "RtlGetCompressionWorkSpaceSize"));
      comp = reinterpret_cast<PFN_Comp>(GetProcAddress(nt, "RtlCompressBuffer"));
      ULONG a = 0, b = 0;
      if (!comp || !sz || sz(3 /*XPRESS*/, &a, &b) != 0) { comp = nullptr; return; }
      ws.resize(a);
    }
    if (res.empty()) return;
    rng = rng * 1664525u + 1013904223u;
    uintptr_t pa = res[(size_t)(((uint64_t)rng * res.size()) >> 32)];
    auto it = std::upper_bound(regs.begin(), regs.end(), pa, [](uintptr_t v, const ZpcRegRaw &r) { return v < r.base; });
    if (it != regs.begin()) {
      --it;
      if (pa >= it->base + it->size || it->type != MEM_PRIVATE) return;
    } else {
      MEMORY_BASIC_INFORMATION m = {};
      if (VirtualQueryEx(h, (LPCVOID)pa, &m, sizeof(m)) == 0 || m.State != MEM_COMMIT || m.Type != MEM_PRIVATE) return;
    }
    uint8_t in[4096], out[4096];
    SIZE_T rd = 0;
    if (!ReadProcessMemory(h, (LPCVOID)pa, in, sizeof(in), &rd) || rd != sizeof(in)) return;
    ULONG fin = sizeof(out);
    double c0 = NowSec();
    if (comp(3, in, sizeof(in), out, sizeof(out), 4096, &fin, ws.data()) < 0) fin = sizeof(out);
    msN += 1.0;
    msMean += ((NowSec() - c0) * 1000.0 - msMean) / msN;
    n[role] += 1.0;
    mean[role] += ((double)fin / sizeof(in) - mean[role]) / n[role];
  }
  static double Ratio(int role) {
    if (n[role] > 0.0) return mean[role];
    double N = 0.0, m = 0.0;
    for (int i = 0; i < 8; i++) { N += n[i]; m += n[i] * mean[i]; }
    return N > 0.0 ? m / N : 1.0;   // no measurement yet: do not assume any saving
  }
}

// Fraction of the last pass that really stopped occupying RAM: neither resident
// in Discord nor on the modified list (not compressed yet, or pinned by the GPU
// driver). Measured on the pages, not assumed.
static double FreedFraction(HANDLE h, const std::vector<uintptr_t> &batch) {
  size_t n = std::min(batch.size(), g_wsExBuf.size());
  if (n == 0) return 0.0;
  for (size_t i = 0; i < n; i++) {
    g_wsExBuf[i].VirtualAddress = (PVOID)batch[i * batch.size() / n];
    g_wsExBuf[i].VirtualAttributes.Flags = 0;
  }
  if (!QueryWorkingSetEx(h, g_wsExBuf.data(), (DWORD)(n * sizeof(PSAPI_WORKING_SET_EX_INFORMATION)))) return 0.0;
  size_t freed = 0;
  for (size_t i = 0; i < n; i++) {
    PageLoc l = PageLocation(g_wsExBuf[i].VirtualAttributes.Flags);
    freed += l != PageLoc::Resident && l != PageLoc::Modified;
  }
  return (double)freed / n;
}

// DXA CPU as part of the whole PC (what Task Manager shows), compared with the
// part of Discord's memory still in use. DXA runs on the core with the least
// accumulated work at startup; pin only this thread, not the process, because
// Discord is launched from here and would inherit the limit.
static int g_dxaCore = -1;
static void PinDxaToOneCore() {
  struct PerfInfo { LARGE_INTEGER idle, kernel, user, r1[2]; ULONG r2; };
  typedef LONG (NTAPI *PFN_Q)(ULONG, PVOID, ULONG, PULONG);
  auto q = reinterpret_cast<PFN_Q>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
  DWORD_PTR mine = 0, sys = 0;
  if (!q || !GetProcessAffinityMask(GetCurrentProcess(), &mine, &sys) || mine == 0) return;
  std::vector<PerfInfo> a(sizeof(DWORD_PTR) * 8);
  ULONG got = 0;
  if (q(8 /*SystemProcessorPerformanceInformation*/, a.data(), (ULONG)(a.size() * sizeof(PerfInfo)), &got) != 0) return;
  for (int i = 0; i < (int)(got / sizeof(PerfInfo)); i++)
    if (((mine >> i) & 1) && (g_dxaCore < 0 || a[i].idle.QuadPart > a[g_dxaCore].idle.QuadPart)) g_dxaCore = i;
  if (g_dxaCore >= 0 && !SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << g_dxaCore)) g_dxaCore = -1;
}

// CPU cost of the next pass, in ms of one core: DXA CPU plus, for every page
// Discord recovered since the last pass, recovering and recompressing it.
// Count actual refaults, not pages trimmed: memory Discord no longer uses must
// not slow DXA. Per-page costs are measured on this PC. busy = cores used by all
// of Discord since this process's last pass; compression/refault steals CPU from
// Discord only while Discord is using it.
static double PassNeedMs(const ZpcState &z, DWORD faultsNow, double busy = 0.0) {
  double back = std::min((double)(DWORD)(faultsNow - z.faultsAtPass), (double)std::max<int64_t>(0, z.lastGot));
  return z.needCpuMs + back * (FaultProbe::RefaultMs() + busy * CompProbe::ownMs);   // returned pages at the measured Discord-page cost
}

static double Busy(const ZpcState &z, double cpuAllSec, double now) {
  return z.cpuAtPass >= 0.0 && now > z.passAt ? std::max(0.0, cpuAllSec - z.cpuAtPass) / (now - z.passAt) : 0.0;
}
static double CpuSecOf(HANDLE h) {
  FILETIME c, e, k, u;
  if (!GetProcessTimes(h, &c, &e, &k, &u)) return 0.0;
  return (((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e7;
}

// Between passes DXA only checks each process's working set (microseconds).
// Window, call and game state are checked only when a pass is due.
struct Look { DWORD pid = 0; HANDLE h = nullptr; double ws = 0.0; DWORD faults = 0; bool media = false; };
static std::vector<Look> g_look;
static bool g_lookMedia = false;
static double g_lookMem = 1.0, g_lookMs = 0.0, g_lookN = 0.0;
// DXA CPU ms not yet paid by any pass (looks and work between passes).
static double g_unpaidMs = 0.0;

// Next wake, whichever comes first:
//  - pass: when any process's loss reaches the cost of its pass;
//  - look: Discord can grow unannounced. At the measured growth rate gv, the
//    unobserved loss is gv * t^2 / 2; look when that equals the look cost.
static double NextWait(double now, double lookMs) {
  static double growSum = 0.0, growMs = 0.0, growLast = 0.0, prevWs = -1.0, prevAt = 0.0;
  double totWs = 0.0;
  for (const auto &k : g_look) totWs += k.ws;
  if (prevWs >= 0.0 && now > prevAt) {
    double dms = (now - prevAt) * 1000.0, up = std::max(0.0, totWs - prevWs) / g_lookMem;
    growSum += up; growMs += dms; growLast = up / dms;
  }
  double gvMB = growMs > 0.0 ? std::max(growLast, growSum / growMs) * g_lookMem : 0.0;
  double wsEnd = 0.0, waitAll = -1.0;
  for (const auto &k : g_look) {
    auto it = g_zpc.find(k.pid);
    if (it == g_zpc.end()) continue;
    const ZpcState &z = it->second;
    wsEnd += z.lossAt >= 0.0 ? z.lossWs : k.ws;
    if ((k.media && g_lookMedia) || z.lossAt < 0.0 || z.passAt < 0.0 || z.Quiet(k.faults)) continue;
    // ws*t + g*t^2/2 = remaining loss
    double R = std::max(0.0, PassNeedMs(z, std::max(k.faults, z.faultsAtPass)) - z.loss) * g_lookMem;
    double w = std::max(z.lossWs, 4.0 / 1024.0);
    double t = 2.0 * R / (w + std::sqrt(w * w + 2.0 * gvMB * R));
    if (waitAll < 0.0 || t < waitAll) waitAll = t;
  }
  prevWs = wsEnd; prevAt = NowSec();
  static int idleTicks = 0;
  double gv = growMs > 0.0 ? std::max(growLast, growSum / growMs) : 0.0;
  if (gv > 0.0) {
    idleTicks = 0;
    double look = std::sqrt(2.0 * lookMs / gv);
    // Looking every t costs lookMs/t and leaves gv*t/2 unseen; this is the
    // minimum of the sum. Do not sleep until the predicted pass: sudden growth
    // must still be seen.
    waitAll = -1.0;
    double nowS = NowSec();
    for (const auto &k : g_look) {
      auto it = g_zpc.find(k.pid);
      if (it == g_zpc.end() || (k.media && g_lookMedia) || it->second.lossAt < 0.0) continue;
      double left = it->second.LookEveryMs(lookMs, g_lookMem) - (nowS - it->second.lossAt) * 1000.0;
      if (waitAll < 0.0 || left < waitAll) waitAll = left;
    }
    if (waitAll < 0.0 || waitAll > 1e200) waitAll = look;
    waitAll = std::max(waitAll, 0.0);
  } else if (waitAll < 0.0) { idleTicks++; waitAll = std::max(lookMs, 1.0) * idleTicks; }
  return waitAll;
}

static double CpuAllSec() {
  double t = 0.0;
  for (const auto &k : g_look) if (k.h) t += CpuSecOf(k.h);
  return t;
}

// true = nothing to do yet; the next look is scheduled.
static bool LightLook() {
  if (g_look.empty() || g_discordPidSet.empty() || !g_dxaEnabled) return false;   // no Discord: full look to see if it returns or the app should close
  double now = NowSec(), c0 = CpuMs();
  if (g_managedJob) {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION ji = {};
    if (QueryInformationJobObject(g_managedJob, JobObjectBasicAccountingInformation, &ji, sizeof(ji), nullptr) &&
        ji.ActiveProcesses > 0 && ji.ActiveProcesses != g_discordPidSet.size() + g_jobOther) return false;
  }
  bool due = false;
  for (auto &k : g_look) {
    auto it = g_zpc.find(k.pid);
    if (it != g_zpc.end() && it->second.lossAt >= 0.0 && it->second.passAt >= 0.0 &&
        (now - it->second.lossAt) * 1000.0 < it->second.LookEveryMs(g_lookMs, g_lookMem)) continue;   // the cost is waking up, not one more sample
    PROCESS_MEMORY_COUNTERS pm = {}; pm.cb = sizeof(pm);
    if (!k.h || it == g_zpc.end() || WaitForSingleObject(k.h, 0) == WAIT_OBJECT_0 || !GetProcessMemoryInfo(k.h, &pm, sizeof(pm))) return false;
    k.ws = pm.WorkingSetSize / 1048576.0; k.faults = pm.PageFaultCount;
    if (k.media && g_lookMedia) continue;
    ZpcState &z = it->second;
    z.AddLoss(now, k.ws, g_lookMem);
    due = due || z.passAt < 0.0 || (!z.Quiet(k.faults) && z.loss >= PassNeedMs(z, k.faults) && z.loss >= PassNeedMs(z, k.faults, Busy(z, CpuAllSec(), now)));
  }
  if (due) return false;
  g_lookN += 1.0;
  double spent = std::max(0.0, CpuMs() - c0);
  g_lookMs += (spent - g_lookMs) / g_lookN;
  g_unpaidMs += spent;
  SetTimer(g_hwnd, TIMER_DXA, (UINT)std::clamp(NextWait(now, g_lookMs), 1.0, (double)USER_TIMER_MAXIMUM), nullptr);
  return true;
}

// If Discord exits, DXA finds out immediately even if the next look is far away.
static void CALLBACK OnDiscordExit(PVOID, BOOLEAN) { PostMessageW(g_hwnd, WM_TIMER, TIMER_DXA, 0); }
static void WatchExit(const std::vector<DWORD> &pids) {
  static DWORD pid = 0;
  static HANDLE proc = nullptr, wait = nullptr;
  if (proc && std::find(pids.begin(), pids.end(), pid) != pids.end()) return;
  if (wait) { UnregisterWaitEx(wait, nullptr); wait = nullptr; }
  if (proc) { CloseHandle(proc); proc = nullptr; }
  pid = pids.front();
  proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (proc) RegisterWaitForSingleObject(&wait, proc, OnDiscordExit, nullptr, INFINITE, WT_EXECUTEONLYONCE);
}

static void DxaTick() {
  if (LightLook()) return;
  double now = NowSec(), cpuNow = CpuMs();
  auto pids = GetDiscordPids();
  g_discordPidSet.clear();
  g_discordPidSet.insert(pids.begin(), pids.end());

  if (pids.empty()) {
    ClearGovernedPid();
    if (g_keepAwake) { SetThreadExecutionState(ES_CONTINUOUS); g_keepAwake = false; }
    g_currentState = "SLEEP";
    g_discordLoaded = false; g_bootFgTick = 0;
    g_lastWsMB = 0; g_lastPrivMB = 0; g_lastPrivResMB = 0;
    UpdateTooltip(0);
    // Discord just closed: restore fail-open (Discord resets it to 0 while
    // running) so the next start is not stuck even if DiscordX does not open it.
    if (g_discordSeenRunning && !g_failOpenAfterExit) g_failOpenAfterExit = EnsureUpdateFailOpen();
    if (g_singleAppCoupled && g_discordSeenRunning && !IsUpdaterRunning()) {
      if (g_discordGoneSince < 0) g_discordGoneSince = now;
      else if ((now - g_discordGoneSince) >= 4.0) {
        ShutdownAll("Discord cerrado (modo una sola app)");
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return;
      }
    }
    SetTimer(g_hwnd, TIMER_DXA, 2000, nullptr);
    return;
  }

  g_discordSeenRunning = true;
  g_discordGoneSince = -1.0;
  g_failOpenAfterExit = false;
  WatchExit(pids);

  std::vector<PSample> samples;
  samples.reserve(pids.size());
  double totWs = 0, totPriv = 0;
  for (DWORD pid : pids) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) continue;
    DWORD exitCode = 0;
    if (GetExitCodeProcess(h, &exitCode) && exitCode != STILL_ACTIVE) { CloseHandle(h); continue; }
    PROCESS_MEMORY_COUNTERS_EX pmc = {}; pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(h, reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc), sizeof(pmc))) { CloseHandle(h); continue; }
    FILETIME ftC, ftE, ftK, ftU;
    double cpuSec = 0.0, ageSec = 999.0;
    if (GetProcessTimes(h, &ftC, &ftE, &ftK, &ftU)) {
      ULARGE_INTEGER uk, uu, uc, un;
      uk.LowPart = ftK.dwLowDateTime; uk.HighPart = ftK.dwHighDateTime;
      uu.LowPart = ftU.dwLowDateTime; uu.HighPart = ftU.dwHighDateTime;
      uc.LowPart = ftC.dwLowDateTime; uc.HighPart = ftC.dwHighDateTime;
      FILETIME ftNow; GetSystemTimeAsFileTime(&ftNow);
      un.LowPart = ftNow.dwLowDateTime; un.HighPart = ftNow.dwHighDateTime;
      cpuSec = (uk.QuadPart + uu.QuadPart) / 1e7;
      if (un.QuadPart >= uc.QuadPart) ageSec = (un.QuadPart - uc.QuadPart) / 1e7;
    }
    CloseHandle(h);
    double wsMB = pmc.WorkingSetSize / 1048576.0;
    double privMB = pmc.PrivateUsage / 1048576.0;
    double cpuPct = 0.0, wsTrend = 0.0;
    auto pit = g_prevSampleAt.find(pid);
    if (pit != g_prevSampleAt.end()) {
      double dt = now - pit->second;
      if (dt > 0.0) {
        cpuPct = std::max(0.0, ((cpuSec - g_prevSampleCpu[pid]) / dt) * 100.0);
        wsTrend = wsMB - g_prevSampleWs[pid];
      }
    }
    g_prevSampleAt[pid] = now; g_prevSampleCpu[pid] = cpuSec; g_prevSampleWs[pid] = wsMB;
    PSample ps;
    ps.pid = pid; ps.role = ClassifyProcessRole(pid);
    ps.wsMB = wsMB; ps.privMB = privMB; ps.cpuSec = cpuSec;
    ps.cpuPct = cpuPct; ps.wsTrendMB = wsTrend; ps.ageSec = ageSec;
    ps.faults = pmc.PageFaultCount;
    totWs += wsMB; totPriv += privMB;
    samples.push_back(ps);
  }
  g_lastWsMB = totWs; g_lastPrivMB = totPriv;
  // Discord memory used to measure gains: committed memory, which does not shrink
  // when DXA trims. Measuring against resident made freeing 1 of 10 MB look like
  // 10% and kept DXA passing over an already empty Discord.
  const double totMem = std::max({ totPriv, totWs, 1.0 / 256.0 });

  if ((now - g_lastLogSampleAt) >= 60.0) { g_lastLogSampleAt = now; LogRow("muestra", ""); }
  if (!g_dxaEnabled) {
    g_currentState = "OFF";
    UpdateTooltip(totWs);
    SetTimer(g_hwnd, TIMER_DXA, 4000, nullptr);
    return;
  }
  // While Discord loads, DXA does not trim it or change its priority: trimmed
  // pages would be read back immediately, and lowering priority stretches the load.
  if (!g_discordLoaded) {
    g_discordLoaded = DiscordLoaded(g_discordPidSet);
    // Without a session the title stays "Discord". Treat it as loaded once the
    // user is active with Discord in front after the window appeared.
    if (!g_discordLoaded && DiscordForeground()) {
      if (g_bootFgTick == 0) g_bootFgTick = GetTickCount() | 1;
      LASTINPUTINFO li = { sizeof(li), 0 };
      g_discordLoaded = GetLastInputInfo(&li) && (LONG)(li.dwTime - g_bootFgTick) > 0;
    }
    if (!g_discordLoaded) {
      UpdateTooltip(totWs);
      SetTimer(g_hwnd, TIMER_DXA, 250, nullptr);
      return;
    }
    LogRow("estado", "Discord ha terminado de cargar: DXA empieza");
  }

  bool game = IsFullscreenGameActive();
  bool voice = DetectVoice(samples);
  bool inCall = SteadyCall(voice, now);
  bool visible = false;
  FindDiscordWindow(g_discordPidSet, visible);

  if (inCall != g_keepAwake) {
    g_keepAwake = inCall;
    SetThreadExecutionState(inCall ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS);
  }

  std::string newState = inCall ? (game ? "VOICE+GAME" : "VOICE")
                       : (visible ? "ACTIVE" : (game ? "BG+GAME" : "BACKGROUND"));
  if (newState != g_currentState) {
    LogRow("estado", g_currentState + " -> " + newState);
    g_currentState = newState;
  }

  // Activity by input edge (no fixed 3 s window): every new Windows input makes
  // this pass count as active.
  LASTINPUTINFO li = {};
  li.cbSize = sizeof(li);
  bool inputEdge = false;
  if (GetLastInputInfo(&li)) {
    if (g_lastInputTick == 0) g_lastInputTick = li.dwTime;
    else if (li.dwTime != g_lastInputTick) {
      g_lastInputTick = li.dwTime;
      inputEdge = true;
    }
  }
  bool userActive = visible && DiscordForeground() && inputEdge;
  g_stateIdx = inCall ? 3 : userActive ? 2 : visible ? 1 : 0;

  DWORD loadPct = 0; double availMB = 2000.0, totalMB = 8000.0;
  GetSystemMemory(loadPct, availMB, totalMB);

  double privResTot = 0.0;
  for (const auto &s : samples) {
    auto it = g_zpc.find(s.pid);
    if (it != g_zpc.end() && it->second.privResMB > 0.0) privResTot += it->second.privResMB;
    else privResTot += s.wsMB * 0.55;
  }
  g_lastPrivResMB = privResTot;

  // DxaLearn chooses the page-protection level per process (role + state) on this
  // PC. The drain remains complete until cold pages run out.
  FaultProbe::Measure();
  double passSum = 0.0, cpuAll = 0.0;
  for (const auto &s : samples) cpuAll += s.cpuSec;
  int64_t passPages = 0, refaults = 0;
  double preMs = std::max(0.0, CpuMs() - cpuNow);
  std::string procLog;

  for (const auto &s : samples) {
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_SET_QUOTA | PROCESS_SET_INFORMATION | PROCESS_VM_READ | PROCESS_VM_OPERATION, FALSE, s.pid);
    if (!h) continue;

    bool voiceCrit = (s.role == ProcRole::Main || s.role == ProcRole::Audio || s.role == ProcRole::VideoCapture || s.role == ProcRole::Network);
    bool deferrable = (s.role == ProcRole::Renderer || s.role == ProcRole::Gpu || s.role == ProcRole::Other);
    if (s.role == ProcRole::Crashpad) {
      SetPriorityClass(h, BELOW_NORMAL_PRIORITY_CLASS); SetEcoMode(h, true); SetMemoryPriority(h, MEMORY_PRIORITY_LOW);
    } else if (inCall) {
      SetPriorityClass(h, voiceCrit ? ABOVE_NORMAL_PRIORITY_CLASS : (game ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS));
      SetEcoMode(h, game && !voiceCrit);
      SetMemoryPriority(h, (game && !voiceCrit) ? MEMORY_PRIORITY_LOW : MEMORY_PRIORITY_NORMAL);
    } else if (!visible) {
      SetPriorityClass(h, deferrable ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
      SetEcoMode(h, deferrable);
      SetMemoryPriority(h, deferrable ? MEMORY_PRIORITY_LOW : MEMORY_PRIORITY_NORMAL);
    } else {
      SetPriorityClass(h, NORMAL_PRIORITY_CLASS); SetEcoMode(h, false); SetMemoryPriority(h, MEMORY_PRIORITY_NORMAL);
    }

    auto &st = g_zpc[s.pid];
    bool mediaProc = (s.role == ProcRole::Audio || s.role == ProcRole::VideoCapture);
    double ws = s.wsMB, priv = s.privMB;

    if ((voice || inCall) && mediaProc) {
      // During a call (or when voice is detected) audio/video pages are brought
      // back; this is the only deliberate exception to avoid cutting voice/video.
      // Everything else keeps draining without waits.
      if (!st.trimmed.empty()) {
        PageInPages(h, st.trimmed);
        st.trimmed.clear();
        ReadMem(h, ws, priv);
      }
    } else if (st.AddLoss(now, s.wsMB, totMem); st.passAt < 0.0 || (!st.Quiet(s.faults) && st.loss >= PassNeedMs(st, s.faults, Busy(st, cpuAll, now)))) {
      int roleIdx = std::clamp((int)s.role, 0, DxaLearn::ROLES - 1);
      int stIdx = std::clamp(g_stateIdx, 0, DxaLearn::STATES - 1);
      bool safe = inCall && voiceCrit;
      int arm = DxaLearn::Choose(roleIdx, stIdx, safe);
#ifdef DXA_SIN_PROTECCION
      arm = ZPC_HOT_MAX;
#endif
      uint8_t protect = (uint8_t)(arm + 1);
      double t0 = NowSec(), c0 = CpuMs();
      int64_t ref = 0;
      double freed = st.armPending >= 0 ? FreedFraction(h, st.batch) : 0.0;
      FaultProbe::Real(h, st.probePage);
      st.probePage = 0;
      int64_t got = mediaProc ? CompressPass(h, st, protect, ref, true) : FastPass(h, st);
      if (mediaProc && !st.batch.empty()) {
        g_probeRng = g_probeRng * 1664525u + 1013904223u;
        st.probePage = st.batch[(size_t)(((uint64_t)g_probeRng * st.batch.size()) >> 32)];
      }
      passPages += got;
      refaults += ref;
      ReadMem(h, ws, priv);
      double t1 = NowSec();
      double passMs = std::max(0.0, CpuMs() - c0);
      g_costWall += (t1 - t0) * 1000.0; g_costCpu += passMs;
      double cost = passMs + preMs + g_unpaidMs;
      g_unpaidMs = 0.0; passSum += passMs;
      // Evaluate the previous pass: what was trimmed and confirmed no longer in
      // RAM, at the refault cost of the region where the pages were.
      if (st.armPending >= 0) {
        double netMB = (double)st.gotPending * freed * 4.0 / 1024.0 * (1.0 - CompProbe::Ratio(st.ctxRole));
        double cpuMs = st.costPending + (double)ref * FaultProbe::RefaultMs();   // costPending: DXA + compression
        if (cpuMs > 0.0) DxaLearn::Update(st.ctxRole, st.ctxState, st.armPending, netMB / cpuMs);
      }
      CompProbe::Sample(h, roleIdx, st.regsCache, g_resident);
      st.armPending = -1;
      st.ctxRole = roleIdx; st.ctxState = stIdx;
      st.gotPending = got; st.costPending = cost + (double)got * CompProbe::CostMs();
      st.needCpuMs = cost;
      st.loss = 0.0; st.lossWs = ws; st.lossAt = t1;
      st.lastGot = got;
      {
        PROCESS_MEMORY_COUNTERS pf = {}; pf.cb = sizeof(pf);
        st.faultsAtPass = GetProcessMemoryInfo(h, &pf, sizeof(pf)) ? pf.PageFaultCount : s.faults;
      }
      st.cpuAtPass = cpuAll;
      st.passAt = now;
      if (LogRitmoOn()) {
        char pb[240];
        snprintf(pb, sizeof(pb), " [%lu r%d p%d %.0fms +%lld -%lld n%.0f d%.1f ws%.1f/%.1f]", (unsigned long)s.pid, (int)s.role, (int)protect, cost, (long long)got, (long long)ref, st.needCpuMs, 0.0, s.wsMB, ws);
        procLog += pb;
      }
    }
    CloseHandle(h);
  }

  for (auto it = g_zpc.begin(); it != g_zpc.end();) {
    if (!g_discordPidSet.count(it->first)) {
      g_roleCache.erase(it->first);
      it = g_zpc.erase(it);
    } else ++it;
  }

  double unlockedTotMB = passPages * 4.0 / 1024.0;
  g_zpcTotalMB += unlockedTotMB;
  if (LogRitmoOn() && unlockedTotMB >= 4.0) {
    char zbuf[160];
    snprintf(zbuf, sizeof(zbuf), "sacado %.0f MB | refallo=%.4f/%.4f ms | privRes=%.0f MB",
             unlockedTotMB, FaultProbe::soft.meanMs, FaultProbe::RefaultMs(), g_lastPrivResMB);
    LogRow("zpc", zbuf);
  }
  double privResAfter = 0.0;
  for (const auto &s : samples) {
    auto it = g_zpc.find(s.pid);
    if (it != g_zpc.end() && it->second.privResMB > 0.0) privResAfter += it->second.privResMB;
    else privResAfter += s.wsMB * 0.55;
  }
  if (privResAfter > 0.0) g_lastPrivResMB = privResAfter;

  // Each process sets its own pace from its CPU budget. Schedule the next sample
  // when the first process reaches its wait, using measured growth instead of a
  // fixed poll; a 2 ms poll wasted about half of DXA's CPU on empty samples.
  g_lookMedia = voice || inCall;
  g_lookMem = totMem;
  std::vector<Look> looks;
  for (const auto &x : samples) {
    Look k; k.pid = x.pid; k.ws = x.wsMB; k.faults = x.faults; k.media = x.role == ProcRole::Audio || x.role == ProcRole::VideoCapture;
    for (auto &o : g_look) if (o.pid == x.pid) { k.h = o.h; o.h = nullptr; }
    if (!k.h) k.h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, x.pid);
    looks.push_back(k);
  }
  for (auto &o : g_look) if (o.h) CloseHandle(o.h);
  g_look.swap(looks);
  double waitAll = NextWait(now, g_lookMs > 0.0 ? g_lookMs : preMs);
  double tickEnd = NowSec(), cpuEnd = CpuMs();
  // DXA applies the same accounting to itself: footprint * time versus the
  // measured cost of its last trim (trim plus paging its own pages back in).
  static double selfLoss = 0.0, selfAt = -1.0, selfWs = 0.0, selfNeed = 0.0, selfTrimMs = 0.0;
  static DWORD selfFaults = 0;
  PROCESS_MEMORY_COUNTERS me = {}; me.cb = sizeof(me);
  GetProcessMemoryInfo(GetCurrentProcess(), &me, sizeof(me));
  double meWs = me.WorkingSetSize / 1048576.0;
  if (selfAt >= 0.0) selfLoss += 0.5 * (selfWs + meWs) / totMem * (tickEnd - selfAt) * 1000.0;
  selfAt = tickEnd; selfWs = meWs;
  selfNeed = selfTrimMs + (me.PageFaultCount - selfFaults) * FaultProbe::soft.meanMs;
  if (selfLoss >= selfNeed) {
    FaultProbe::Release();
    std::vector<ULONG_PTR>().swap(g_wsRaw);
    std::vector<uintptr_t>().swap(g_resident);
    std::vector<uintptr_t>().swap(g_regAddr);
    std::vector<uintptr_t>().swap(g_nextBuf);
    for (auto &kv : g_zpc) {
      auto &t = kv.second.trimmed;
      if (t.capacity() > t.size() + t.size() / 4 + 1024) t.shrink_to_fit();
    }
    EmptyWorkingSet(GetCurrentProcess());
    selfTrimMs = std::max(0.0, CpuMs() - cpuEnd);
    GetProcessMemoryInfo(GetCurrentProcess(), &me, sizeof(me));
    selfFaults = me.PageFaultCount; selfLoss = 0.0; selfWs = me.WorkingSetSize / 1048576.0; selfAt = NowSec();
  }

  UpdateTooltip(g_lastPrivResMB > 0 ? g_lastPrivResMB : totWs);
  g_unpaidMs += std::max(0.0, CpuMs() - cpuNow - passSum - (passSum > 0.0 ? preMs : 0.0));
  if (LogRitmoOn()) {
    char rb[160];
    snprintf(rb, sizeof(rb), "tick %.1f ms (previo %.1f) | +%lld -%lld | espera %.0f ms | ws %.0f MB | real %.0f MB |",
             (tickEnd - now) * 1000.0, preMs, (long long)passPages, (long long)refaults, waitAll, totWs, 1e6 * (FaultProbe::CostMs(1.0) + CompProbe::CostMs()));
    char tb[120];
    snprintf(tb, sizeof(tb), " {miradas %.0f a %.3f ms | reloj %.0f cpu %.0f | comp %.4f}", g_lookN, g_lookMs, g_costWall, g_costCpu, CompProbe::ownMs); LogRow("ritmo", std::string(rb) + tb + procLog);
  }
  double waitMs = std::min(waitAll, (double)USER_TIMER_MAXIMUM);
  SetTimer(g_hwnd, TIMER_DXA, (UINT)std::max(1.0, waitMs), nullptr);
}

// Event wake: a Discord window state change triggers an immediate pass and
// clears the accumulated wait. System events only (not object events), so
// Chromium accessibility is not enabled.
static void CALLBACK DiscordWinEvent(HWINEVENTHOOK, DWORD ev, HWND hwnd, LONG idObj, LONG, DWORD, DWORD) {
  if (idObj != OBJID_WINDOW || !hwnd || !g_dxaEnabled) return;
  static bool fgWasDiscord = false;
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  bool isDiscord = g_discordPidSet.count(pid) != 0;
  bool relevant = isDiscord;
  if (ev == EVENT_SYSTEM_FOREGROUND) {
    relevant = isDiscord || fgWasDiscord;
    fgWasDiscord = isDiscord;
  }
  if (!relevant) return;
  if (LogRitmoOn()) LogRow("ritmo-evento", ev == EVENT_SYSTEM_FOREGROUND ? "primer plano" : "minimizar/restaurar");
  DxaLearn::Save();
  for (auto &kv : g_zpc) { kv.second.passAt = -1.0; }
  SetTimer(g_hwnd, TIMER_DXA, 1, nullptr);
}

// ---------------------------------------------------------------------------
// Updates: check GitHub releases, verify SHA-256, replace DiscordX.exe safely.
// ---------------------------------------------------------------------------
#ifndef DX_UPDATE_API_URL
#define DX_UPDATE_API_URL L"https://api.github.com/repos/jx-0-rx/DiscordX/releases/latest"
#endif

static constexpr DWORD UPDATE_CHECK_INTERVAL_SEC = 24 * 60 * 60;
static constexpr DWORD UPDATE_STARTUP_DELAY_MS = 15000;
static constexpr uint64_t UPDATE_MAX_BYTES = 64ULL * 1024 * 1024;

struct UpdateRelease {
  std::wstring version;
  std::wstring tag;
  std::wstring exeUrl;
  std::wstring sumsUrl;
  std::wstring digest;
  std::wstring htmlUrl;
};

struct UpdatePrefs {
  bool autoCheck = true;
  long long lastCheck = 0;
  std::wstring notifiedVersion;
};

static std::atomic<bool> g_updateChecking{false};
static std::atomic<bool> g_updateInstalling{false};
static UpdatePrefs g_updatePrefs;
static std::wstring g_updateApplyError;

static std::wstring GetTempDirPath() {
  wchar_t tmp[MAX_PATH] = {};
  if (GetTempPathW(MAX_PATH, tmp) == 0) return L"";
  std::wstring s = tmp;
  while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
  return s;
}

static void CleanupStaleUpdateFiles() {
  std::wstring tmp = GetTempDirPath();
  if (tmp.empty()) return;
  WIN32_FIND_DATAW fd = {};
  HANDLE hf = FindFirstFileW((tmp + L"\\DiscordX-updater-*.exe").c_str(), &fd);
  if (hf == INVALID_HANDLE_VALUE) return;
  FILETIME ftNow = {};
  GetSystemTimeAsFileTime(&ftNow);
  ULARGE_INTEGER now = {};
  now.LowPart = ftNow.dwLowDateTime;
  now.HighPart = ftNow.dwHighDateTime;
  do {
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    ULARGE_INTEGER wt = {};
    wt.LowPart = fd.ftLastWriteTime.dwLowDateTime;
    wt.HighPart = fd.ftLastWriteTime.dwHighDateTime;
    if (now.QuadPart > wt.QuadPart && (now.QuadPart - wt.QuadPart) > 10ULL * 10000000ULL)
      DeleteFileW((tmp + L"\\" + fd.cFileName).c_str());
  } while (FindNextFileW(hf, &fd));
  FindClose(hf);
}

static bool ParseVersion(const std::wstring &s, int out[4]) {
  out[0] = out[1] = out[2] = out[3] = 0;
  size_t i = 0;
  if (i < s.size() && (s[i] == L'v' || s[i] == L'V')) i++;
  if (i >= s.size()) return false;
  int part = 0;
  while (i < s.size() && part < 4) {
    if (s[i] < L'0' || s[i] > L'9') return false;
    long val = 0;
    int digits = 0;
    while (i < s.size() && s[i] >= L'0' && s[i] <= L'9') {
      if (digits >= 9) return false;
      val = val * 10 + (s[i] - L'0');
      digits++;
      i++;
    }
    out[part++] = (int)val;
    if (i < s.size() && s[i] == L'.') {
      i++;
      if (i >= s.size()) return false;
      continue;
    }
    break;
  }
  return part > 0 && i == s.size();
}

static int CompareVersionArrays(const int a[4], const int b[4]) {
  for (int i = 0; i < 4; i++) {
    if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
  }
  return 0;
}

static int CompareVersions(const std::wstring &a, const std::wstring &b) {
  int va[4], vb[4];
  if (!ParseVersion(a, va) || !ParseVersion(b, vb)) return 0;
  return CompareVersionArrays(va, vb);
}

static bool IsHex64(const std::string &s) {
  if (s.size() != 64) return false;
  for (char ch : s) {
    if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return false;
  }
  return true;
}

static std::string LowerAscii(std::string s) {
  for (char &ch : s) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
  return s;
}

static bool EqualsNoCaseAscii(const std::string &a, const char *b) {
  size_t n = strlen(b);
  if (a.size() != n) return false;
  for (size_t i = 0; i < n; i++) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
    if (x != y) return false;
  }
  return true;
}

static bool ParseSha256Sums(const std::string &text, std::string &hashOut) {
  size_t pos = 0;
  if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
      (unsigned char)text[2] == 0xBF) pos = 3;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    pos = (nl == std::string::npos) ? text.size() : nl + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t a = 0;
    while (a < line.size() && (line[a] == ' ' || line[a] == '\t')) a++;
    if (a >= line.size()) continue;
    size_t b = a;
    while (b < line.size() && line[b] != ' ' && line[b] != '\t') b++;
    std::string hash = line.substr(a, b - a);
    if (!IsHex64(hash)) continue;
    while (b < line.size() && (line[b] == ' ' || line[b] == '\t')) b++;
    if (b < line.size() && line[b] == '*') b++;
    std::string name = line.substr(b);
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.pop_back();
    size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    if (EqualsNoCaseAscii(name, "DiscordX.exe")) {
      hashOut = LowerAscii(hash);
      return true;
    }
  }
  return false;
}

static bool Sha256File(const std::wstring &path, std::string &hexOut) {
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  HCRYPTPROV prov = 0;
  HCRYPTHASH hash = 0;
  bool ok = false;
  if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
    if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
      std::vector<BYTE> buf(64 * 1024);
      bool readOk = true;
      for (;;) {
        DWORD rd = 0;
        if (!ReadFile(f, buf.data(), (DWORD)buf.size(), &rd, nullptr)) { readOk = false; break; }
        if (rd == 0) break;
        if (!CryptHashData(hash, buf.data(), rd, 0)) { readOk = false; break; }
      }
      if (readOk) {
        BYTE digest[32] = {};
        DWORD len = sizeof(digest);
        if (CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0) && len == sizeof(digest)) {
          static const char HEX[] = "0123456789abcdef";
          hexOut.clear();
          hexOut.reserve(64);
          for (BYTE b : digest) {
            hexOut.push_back(HEX[b >> 4]);
            hexOut.push_back(HEX[b & 15]);
          }
          ok = true;
        }
      }
      CryptDestroyHash(hash);
    }
    CryptReleaseContext(prov, 0);
  }
  CloseHandle(f);
  return ok;
}

struct ExeVersionInfo {
  std::wstring productName;
  std::wstring productVersion;
  bool ok = false;
};

static ExeVersionInfo ReadExeVersionInfo(const std::wstring &path) {
  ExeVersionInfo vi;
  DWORD dummy = 0;
  DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
  if (!size) return vi;
  std::vector<BYTE> data(size);
  if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return vi;
  VS_FIXEDFILEINFO *fi = nullptr;
  UINT len = 0;
  if (VerQueryValueW(data.data(), L"\\", (LPVOID*)&fi, &len) && fi) {
    wchar_t buf[64] = {};
    swprintf(buf, 64, L"%u.%u.%u.%u",
             (unsigned)HIWORD(fi->dwProductVersionMS), (unsigned)LOWORD(fi->dwProductVersionMS),
             (unsigned)HIWORD(fi->dwProductVersionLS), (unsigned)LOWORD(fi->dwProductVersionLS));
    vi.productVersion = buf;
  }
  struct LangCp { WORD lang; WORD cp; };
  LangCp *tr = nullptr;
  UINT trLen = 0;
  if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", (LPVOID*)&tr, &trLen) &&
      tr && trLen >= sizeof(LangCp)) {
    wchar_t key[128] = {};
    swprintf(key, 128, L"\\StringFileInfo\\%04x%04x\\ProductName", tr[0].lang, tr[0].cp);
    wchar_t *val = nullptr;
    UINT vlen = 0;
    if (VerQueryValueW(data.data(), key, (LPVOID*)&val, &vlen) && val) vi.productName = val;
  }
  vi.ok = !vi.productVersion.empty() && !vi.productName.empty();
  return vi;
}

// Minimal JSON reader for GitHub's release payload. It skips unknown fields
// without needing a full DOM, so release notes can contain anything.
namespace MiniJson {
  struct Cur { const std::string *s; size_t i; };
  static void Ws(Cur &c) {
    while (c.i < c.s->size() && (unsigned char)(*c.s)[c.i] <= ' ') c.i++;
  }
  static int HexVal(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
  }
  static void Utf8Append(std::string &out, unsigned cp) {
    if (cp < 0x80) out.push_back((char)cp);
    else if (cp < 0x800) {
      out.push_back((char)(0xC0 | (cp >> 6)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back((char)(0xE0 | (cp >> 12)));
      out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
      out.push_back((char)(0xF0 | (cp >> 18)));
      out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    }
  }
  static bool Str(Cur &c, std::string &out) {
    Ws(c);
    if (c.i >= c.s->size() || (*c.s)[c.i] != '"') return false;
    c.i++;
    out.clear();
    while (c.i < c.s->size()) {
      unsigned char ch = (unsigned char)(*c.s)[c.i++];
      if (ch == '"') return true;
      if (ch == '\\') {
        if (c.i >= c.s->size()) return false;
        char e = (*c.s)[c.i++];
        switch (e) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            if (c.i + 4 > c.s->size()) return false;
            unsigned cp = 0;
            for (int k = 0; k < 4; k++) {
              int v = HexVal((*c.s)[c.i++]);
              if (v < 0) return false;
              cp = cp * 16 + (unsigned)v;
            }
            if (cp >= 0xD800 && cp <= 0xDBFF && c.i + 6 <= c.s->size() &&
                (*c.s)[c.i] == '\\' && (*c.s)[c.i + 1] == 'u') {
              size_t save = c.i;
              c.i += 2;
              unsigned lo = 0;
              bool ok = true;
              for (int k = 0; k < 4; k++) {
                int v = HexVal((*c.s)[c.i++]);
                if (v < 0) { ok = false; break; }
                lo = lo * 16 + (unsigned)v;
              }
              if (ok && lo >= 0xDC00 && lo <= 0xDFFF)
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
              else
                c.i = save;
            }
            Utf8Append(out, cp);
            break;
          }
          default: return false;
        }
      } else {
        out.push_back((char)ch);
      }
    }
    return false;
  }
  static bool Num(Cur &c) {
    size_t start = c.i;
    if (c.i < c.s->size() && (*c.s)[c.i] == '-') c.i++;
    size_t d0 = c.i;
    while (c.i < c.s->size() && (*c.s)[c.i] >= '0' && (*c.s)[c.i] <= '9') c.i++;
    if (c.i == d0) return false;
    if (c.i < c.s->size() && (*c.s)[c.i] == '.') {
      c.i++;
      size_t f0 = c.i;
      while (c.i < c.s->size() && (*c.s)[c.i] >= '0' && (*c.s)[c.i] <= '9') c.i++;
      if (c.i == f0) return false;
    }
    if (c.i < c.s->size() && ((*c.s)[c.i] == 'e' || (*c.s)[c.i] == 'E')) {
      c.i++;
      if (c.i < c.s->size() && ((*c.s)[c.i] == '+' || (*c.s)[c.i] == '-')) c.i++;
      size_t e0 = c.i;
      while (c.i < c.s->size() && (*c.s)[c.i] >= '0' && (*c.s)[c.i] <= '9') c.i++;
      if (c.i == e0) return false;
    }
    return c.i > start;
  }
  static bool Skip(Cur &c, int depth = 0) {
    if (depth > 64) return false;
    Ws(c);
    if (c.i >= c.s->size()) return false;
    char ch = (*c.s)[c.i];
    if (ch == '"') {
      std::string tmp;
      return Str(c, tmp);
    }
    if (ch == '{') {
      c.i++;
      Ws(c);
      if (c.i < c.s->size() && (*c.s)[c.i] == '}') { c.i++; return true; }
      for (;;) {
        std::string key;
        if (!Str(c, key)) return false;
        Ws(c);
        if (c.i >= c.s->size() || (*c.s)[c.i] != ':') return false;
        c.i++;
        if (!Skip(c, depth + 1)) return false;
        Ws(c);
        if (c.i >= c.s->size()) return false;
        if ((*c.s)[c.i] == ',') { c.i++; continue; }
        if ((*c.s)[c.i] == '}') { c.i++; return true; }
        return false;
      }
    }
    if (ch == '[') {
      c.i++;
      Ws(c);
      if (c.i < c.s->size() && (*c.s)[c.i] == ']') { c.i++; return true; }
      for (;;) {
        if (!Skip(c, depth + 1)) return false;
        Ws(c);
        if (c.i >= c.s->size()) return false;
        if ((*c.s)[c.i] == ',') { c.i++; continue; }
        if ((*c.s)[c.i] == ']') { c.i++; return true; }
        return false;
      }
    }
    if (ch == 't' && c.s->compare(c.i, 4, "true") == 0) { c.i += 4; return true; }
    if (ch == 'f' && c.s->compare(c.i, 5, "false") == 0) { c.i += 5; return true; }
    if (ch == 'n' && c.s->compare(c.i, 4, "null") == 0) { c.i += 4; return true; }
    return Num(c);
  }
}

struct ParsedRelease {
  std::string tag;
  std::string htmlUrl;
  std::string exeUrl;
  std::string sumsUrl;
  std::string exeDigest;
};

static bool ParseLatestReleaseJson(const std::string &json, ParsedRelease &out) {
  using namespace MiniJson;
  Cur c{ &json, 0 };
  Ws(c);
  if (c.i >= json.size() || json[c.i] != '{') return false;
  c.i++;
  bool haveTag = false, haveExe = false;
  Ws(c);
  if (c.i < json.size() && json[c.i] == '}') return false;
  for (;;) {
    std::string key;
    if (!Str(c, key)) return false;
    Ws(c);
    if (c.i >= json.size() || json[c.i] != ':') return false;
    c.i++;
    Ws(c);
    if (key == "tag_name") {
      if (!Str(c, out.tag)) return false;
      haveTag = true;
    } else if (key == "html_url") {
      if (!Str(c, out.htmlUrl)) return false;
    } else if (key == "assets") {
      if (c.i >= json.size() || json[c.i] != '[') return false;
      c.i++;
      Ws(c);
      if (c.i < json.size() && json[c.i] == ']') {
        c.i++;
      } else {
        for (;;) {
          Ws(c);
          if (c.i >= json.size() || json[c.i] != '{') return false;
          c.i++;
          std::string name, url, digest;
          Ws(c);
          if (c.i < json.size() && json[c.i] == '}') {
            c.i++;
          } else {
            for (;;) {
              std::string ak;
              if (!Str(c, ak)) return false;
              Ws(c);
              if (c.i >= json.size() || json[c.i] != ':') return false;
              c.i++;
              Ws(c);
              if (ak == "name") {
                if (!Str(c, name)) return false;
              } else if (ak == "browser_download_url") {
                if (!Str(c, url)) return false;
              } else if (ak == "digest") {
                if (c.i < json.size() && json[c.i] == '"') {
                  if (!Str(c, digest)) return false;
                } else if (!Skip(c)) {
                  return false;
                }
              } else if (!Skip(c)) {
                return false;
              }
              Ws(c);
              if (c.i >= json.size()) return false;
              if (json[c.i] == ',') { c.i++; continue; }
              if (json[c.i] == '}') { c.i++; break; }
              return false;
            }
          }
          if (name == "DiscordX.exe") {
            out.exeUrl = url;
            out.exeDigest = digest;
            haveExe = true;
          } else if (name == "SHA256SUMS.txt") {
            out.sumsUrl = url;
          }
          Ws(c);
          if (c.i >= json.size()) return false;
          if (json[c.i] == ',') { c.i++; continue; }
          if (json[c.i] == ']') { c.i++; break; }
          return false;
        }
      }
    } else if (!Skip(c)) {
      return false;
    }
    Ws(c);
    if (c.i >= json.size()) return false;
    if (json[c.i] == ',') { c.i++; continue; }
    if (json[c.i] == '}') { c.i++; break; }
    return false;
  }
  return haveTag && haveExe;
}

enum UpdateNetResult {
  NET_OK = 0,
  NET_NO_CONNECTION,
  NET_BLOCKED,
  NET_BAD_REPLY,
  NET_TOO_BIG,
  NET_NO_DISK,
  NET_CANCELLED
};

static const char *NetResultName(UpdateNetResult r) {
  switch (r) {
    case NET_OK: return "ok";
    case NET_NO_CONNECTION: return "sin conexion";
    case NET_BLOCKED: return "conexion bloqueada o interceptada";
    case NET_BAD_REPLY: return "respuesta inesperada";
    case NET_TOO_BIG: return "respuesta demasiado grande";
    case NET_NO_DISK: return "no se pudo guardar";
    case NET_CANCELLED: return "cancelado";
  }
  return "error";
}

static bool UpdateUrlAllowed(const std::wstring &url) {
  URL_COMPONENTS u = {};
  u.dwStructSize = sizeof(u);
  wchar_t host[256] = {}, path[2048] = {}, extra[1024] = {};
  u.lpszHostName = host; u.dwHostNameLength = 256;
  u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
  u.lpszExtraInfo = extra; u.dwExtraInfoLength = 1024;
  if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &u)) return false;
  if (u.nScheme == INTERNET_SCHEME_HTTPS) return true;
#ifdef DX_ALLOW_INSECURE_UPDATES_FOR_TESTS
  if (u.nScheme == INTERNET_SCHEME_HTTP) return true;
#endif
  return false;
}

struct HttpHandles {
  HINTERNET s = nullptr, c = nullptr, r = nullptr;
  ~HttpHandles() {
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
  }
};

static UpdateNetResult OpenGet(const std::wstring &url, const std::wstring &headers, HttpHandles &h,
                               DWORD &status, uint64_t &contentLength) {
  status = 0;
  contentLength = 0;
  if (!UpdateUrlAllowed(url)) return NET_BAD_REPLY;
  URL_COMPONENTS u = {};
  u.dwStructSize = sizeof(u);
  wchar_t host[256] = {}, path[2048] = {}, extra[1024] = {};
  u.lpszHostName = host; u.dwHostNameLength = 256;
  u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
  u.lpszExtraInfo = extra; u.dwExtraInfoLength = 1024;
  if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &u)) return NET_BAD_REPLY;
  std::wstring target = path[0] ? path : L"/";
  if (extra[0]) {
    target += L"?";
    target += extra;
  }
  std::wstring ua = L"DiscordX/" + GetAppVersion();
  h.s = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!h.s) return NET_NO_CONNECTION;
  DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
  WinHttpSetOption(h.s, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
  WinHttpSetTimeouts(h.s, 10000, 10000, 15000, 30000);
  h.c = WinHttpConnect(h.s, host, u.nPort, 0);
  if (!h.c) {
    DWORD e = GetLastError();
    return e == ERROR_WINHTTP_SECURE_FAILURE ? NET_BLOCKED : NET_NO_CONNECTION;
  }
  h.r = WinHttpOpenRequest(h.c, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                           u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
  if (!h.r) return NET_NO_CONNECTION;
  const wchar_t *hdr = headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str();
  DWORD hdrLen = headers.empty() ? 0 : (DWORD)-1;
  if (!WinHttpSendRequest(h.r, hdr, hdrLen, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(h.r, nullptr)) {
    DWORD e = GetLastError();
    LogRow("actualizacion", "error de red " + std::to_string(e));
    return e == ERROR_WINHTTP_SECURE_FAILURE ? NET_BLOCKED : NET_NO_CONNECTION;
  }
  DWORD n = sizeof(status);
  if (!WinHttpQueryHeaders(h.r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &n, WINHTTP_NO_HEADER_INDEX))
    return NET_BAD_REPLY;
  DWORD len = 0;
  n = sizeof(len);
  if (WinHttpQueryHeaders(h.r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                          WINHTTP_HEADER_NAME_BY_INDEX, &len, &n, WINHTTP_NO_HEADER_INDEX))
    contentLength = len;
  if (status != 200) {
    LogRow("actualizacion", "GitHub respondio " + std::to_string(status));
    return NET_BAD_REPLY;
  }
  return NET_OK;
}

static UpdateNetResult HttpGetString(const std::wstring &url, const std::wstring &headers,
                                     size_t maxBytes, std::string &out,
                                     std::atomic<bool> *cancel = nullptr) {
  out.clear();
  HttpHandles h;
  DWORD status = 0;
  uint64_t len = 0;
  UpdateNetResult nr = OpenGet(url, headers, h, status, len);
  if (nr != NET_OK) return nr;
  if (len > maxBytes) return NET_TOO_BIG;
  std::vector<char> buf(64 * 1024);
  for (;;) {
    if (cancel && cancel->load()) return NET_CANCELLED;
    DWORD rd = 0;
    if (!WinHttpReadData(h.r, buf.data(), (DWORD)buf.size(), &rd)) {
      DWORD e = GetLastError();
      LogRow("actualizacion", "error de red " + std::to_string(e));
      return e == ERROR_WINHTTP_SECURE_FAILURE ? NET_BLOCKED : NET_NO_CONNECTION;
    }
    if (rd == 0) break;
    if (out.size() + rd > maxBytes) return NET_TOO_BIG;
    out.append(buf.data(), rd);
  }
  return NET_OK;
}

static UpdateNetResult HttpDownloadFile(const std::wstring &url, const std::wstring &path,
                                        const std::wstring &headers, std::atomic<uint64_t> *got,
                                        std::atomic<uint64_t> *total, std::atomic<bool> *cancel,
                                        uint64_t maxBytes) {
  HttpHandles h;
  DWORD status = 0;
  uint64_t len = 0;
  UpdateNetResult nr = OpenGet(url, headers, h, status, len);
  if (nr != NET_OK) return nr;
  if (len > maxBytes) return NET_TOO_BIG;
  if (total) total->store(len);
  HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return NET_NO_DISK;
  std::vector<uint8_t> buf(256 * 1024);
  UpdateNetResult out = NET_OK;
  for (;;) {
    if (cancel && cancel->load()) { out = NET_CANCELLED; break; }
    DWORD rd = 0, wr = 0;
    if (!WinHttpReadData(h.r, buf.data(), (DWORD)buf.size(), &rd)) {
      DWORD e = GetLastError();
      LogRow("actualizacion", "error de red " + std::to_string(e));
      out = e == ERROR_WINHTTP_SECURE_FAILURE ? NET_BLOCKED : NET_NO_CONNECTION;
      break;
    }
    if (rd == 0) {
      if (len && got && got->load() != len) out = NET_NO_CONNECTION;
      break;
    }
    if (got) {
      uint64_t next = got->load() + rd;
      if (next > maxBytes) { out = NET_TOO_BIG; break; }
      got->store(next);
    }
    if (!WriteFile(f, buf.data(), rd, &wr, nullptr) || wr != rd) {
      out = NET_NO_DISK;
      break;
    }
  }
  CloseHandle(f);
  if (out != NET_OK) DeleteFileW(path.c_str());
  return out;
}

struct UpdateState {
  std::mutex mx;
  UpdateRelease release;
  bool hasRelease = false;
  UpdateNetResult lastNet = NET_OK;
};

// Intentionally never destroyed: a detached check thread may still be finishing
// when the process exits.
static UpdateState &UState() {
  static UpdateState *s = new UpdateState();
  return *s;
}

static bool GetAvailableUpdate(UpdateRelease &out) {
  UpdateState &st = UState();
  std::lock_guard<std::mutex> lock(st.mx);
  if (!st.hasRelease) return false;
  out = st.release;
  return true;
}

static std::wstring UpdateNetErrorText(UpdateNetResult nr) {
  switch (nr) {
    case NET_NO_CONNECTION:
      return Tr(L"No se pudo conectar con GitHub. Comprueba tu conexión a internet.",
                L"Could not connect to GitHub. Check your internet connection.");
    case NET_BLOCKED:
      return Tr(L"Esta red bloquea o intercepta la conexión con GitHub.",
                L"This network blocks or intercepts the connection to GitHub.");
    case NET_TOO_BIG:
      return Tr(L"La respuesta de GitHub es demasiado grande.", L"The response from GitHub is too large.");
    case NET_NO_DISK:
      return Tr(L"No se pudo guardar la actualización. Comprueba que haya espacio en el disco.",
                L"Could not save the update. Check that there is free disk space.");
    case NET_CANCELLED:
      return Tr(L"Operación cancelada.", L"Operation cancelled.");
    default:
      return Tr(L"GitHub no respondió como se esperaba. Prueba dentro de un rato.",
                L"GitHub did not respond as expected. Try again later.");
  }
}

static UpdateNetResult FetchLatestRelease(UpdateRelease &out) {
  std::string body;
  const std::wstring headers = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
  UpdateNetResult nr = HttpGetString(DX_UPDATE_API_URL, headers, 1024 * 1024, body);
  if (nr != NET_OK) return nr;
  ParsedRelease pr;
  if (!ParseLatestReleaseJson(body, pr)) {
    LogRow("actualizacion", "respuesta de GitHub no valida");
    return NET_BAD_REPLY;
  }
  std::wstring tag = Utf8ToW(pr.tag);
  std::wstring version = tag;
  if (!version.empty() && (version[0] == L'v' || version[0] == L'V')) version.erase(0, 1);
  int v[4] = {};
  if (!ParseVersion(version, v)) {
    LogRow("actualizacion", "tag de version no valido");
    return NET_BAD_REPLY;
  }
  std::wstring exeUrl = Utf8ToW(pr.exeUrl);
  if (exeUrl.empty() || !UpdateUrlAllowed(exeUrl)) {
    LogRow("actualizacion", "URL de descarga no valida");
    return NET_BAD_REPLY;
  }
  std::wstring sumsUrl = Utf8ToW(pr.sumsUrl);
  if (!sumsUrl.empty() && !UpdateUrlAllowed(sumsUrl)) {
    LogRow("actualizacion", "URL de SHA256SUMS no valida");
    return NET_BAD_REPLY;
  }
  std::wstring digest = Utf8ToW(pr.exeDigest);
  std::string digestAscii = WToUtf8(digest);
  bool hasDigest = digestAscii.rfind("sha256:", 0) == 0 && IsHex64(digestAscii.substr(7));
  if (sumsUrl.empty() && !hasDigest) {
    LogRow("actualizacion", "release sin SHA256SUMS.txt ni digest SHA-256");
    return NET_BAD_REPLY;
  }
  out.version = version;
  out.tag = tag;
  out.exeUrl = exeUrl;
  out.sumsUrl = sumsUrl;
  out.digest = hasDigest ? digest : L"";
  out.htmlUrl = Utf8ToW(pr.htmlUrl);
  return NET_OK;
}

static std::wstring UpdatePrefsPath() {
  return GetDataDir() + L"\\update.txt";
}

static void LoadUpdatePrefs() {
  g_updatePrefs = UpdatePrefs();
  std::ifstream f(UpdatePrefsPath().c_str(), std::ios::binary);
  std::string line;
  while (f && std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("auto=", 0) == 0) {
      g_updatePrefs.autoCheck = line.substr(5) != "0";
    } else if (line.rfind("last=", 0) == 0) {
      g_updatePrefs.lastCheck = std::atoll(line.c_str() + 5);
    } else if (line.rfind("notified=", 0) == 0) {
      g_updatePrefs.notifiedVersion = Utf8ToW(line.substr(9));
    }
  }
}

static void SaveUpdatePrefs() {
  std::ofstream f(UpdatePrefsPath().c_str(), std::ios::binary | std::ios::trunc);
  if (!f) return;
  f << "auto=" << (g_updatePrefs.autoCheck ? "1" : "0") << "\n";
  f << "last=" << g_updatePrefs.lastCheck << "\n";
  f << "notified=" << WToUtf8(g_updatePrefs.notifiedVersion) << "\n";
}

static void ScheduleNextUpdateCheck() {
  if (!g_hwnd) return;
  KillTimer(g_hwnd, TIMER_UPDATE);
  if (!g_updatePrefs.autoCheck) return;
  long long now = (long long)std::time(nullptr);
  long long elapsed = now - g_updatePrefs.lastCheck;
  long long remain = (long long)UPDATE_CHECK_INTERVAL_SEC - elapsed;
  DWORD delay;
  if (g_updatePrefs.lastCheck <= 0 || elapsed < 0 || remain <= 0) {
    delay = UPDATE_STARTUP_DELAY_MS;
  } else {
    long long ms = remain * 1000LL;
    if (ms < 5000) ms = 5000;
    delay = (DWORD)std::min<long long>(ms, (long long)USER_TIMER_MAXIMUM);
  }
  SetTimer(g_hwnd, TIMER_UPDATE, delay, nullptr);
}

namespace UpdateInstall {
  enum Result {
    RUNNING = 0,
    DONE,
    CANCELLED,
    NO_CONNECTION,
    BLOCKED,
    BAD_REPLY,
    BAD_HASH,
    BAD_VERSION,
    NO_DISK,
    STAGE_FAILED
  };
  static const char *NAMES[] = {
    "en curso", "instalada", "cancelada", "sin conexion", "conexion bloqueada o interceptada",
    "respuesta inesperada", "hash SHA-256 no valido", "version del ejecutable no valida",
    "no se pudo guardar", "no se pudo preparar el archivo"
  };
  static std::atomic<uint64_t> got{0}, total{0};
  static std::atomic<int> phase{0};
  static std::atomic<bool> cancel{false};
  static std::atomic<int> result{RUNNING};
  static HWND label = nullptr, bar = nullptr, button = nullptr;
  static std::wstring preparedStaging;
  static std::wstring targetVersion;

  static Result FromNet(UpdateNetResult nr) {
    switch (nr) {
      case NET_OK: return DONE;
      case NET_NO_CONNECTION: return NO_CONNECTION;
      case NET_BLOCKED: return BLOCKED;
      case NET_CANCELLED: return CANCELLED;
      case NET_NO_DISK: return NO_DISK;
      default: return BAD_REPLY;
    }
  }

  static Result Work(const UpdateRelease &rel) {
    phase = 0;
    preparedStaging.clear();
    targetVersion = rel.version;
    std::wstring tmp = GetTempDirPath();
    if (tmp.empty()) return NO_DISK;
    std::wstring dir = tmp + L"\\DiscordX-Update-" + std::to_wstring(GetCurrentProcessId()) +
                       L"-" + std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(dir.c_str(), nullptr)) return NO_DISK;
    std::wstring exePath = dir + L"\\DiscordX.exe";
    std::wstring sumsPath = dir + L"\\SHA256SUMS.txt";
    auto cleanup = [&]() {
      DeleteFileW(exePath.c_str());
      DeleteFileW(sumsPath.c_str());
      RemoveDirectoryW(dir.c_str());
    };
    auto fail = [&](Result r, const char *why) {
      LogRow("actualizacion", std::string("descarga fallida: ") + why);
      cleanup();
      return r;
    };

    std::string expected;
    if (!rel.sumsUrl.empty()) {
      std::string sums;
      UpdateNetResult nr = HttpGetString(rel.sumsUrl, L"", 64 * 1024, sums, &cancel);
      if (nr != NET_OK) return fail(FromNet(nr), NetResultName(nr));
      if (!ParseSha256Sums(sums, expected)) return fail(BAD_REPLY, "SHA256SUMS.txt sin DiscordX.exe");
    }
    std::string apiDigest;
    {
      std::string d = WToUtf8(rel.digest);
      if (d.rfind("sha256:", 0) == 0 && IsHex64(d.substr(7))) apiDigest = LowerAscii(d.substr(7));
    }
    if (!apiDigest.empty()) {
      if (!expected.empty() && expected != apiDigest)
        return fail(BAD_HASH, "SHA256SUMS y digest de GitHub no coinciden");
      if (expected.empty()) expected = apiDigest;
    }
    if (expected.empty()) return fail(BAD_REPLY, "sin hash SHA-256");
    if (cancel) return fail(CANCELLED, "cancelado");

    phase = 1;
    got = 0;
    total = 0;
    UpdateNetResult nr = HttpDownloadFile(rel.exeUrl, exePath, L"", &got, &total, &cancel, UPDATE_MAX_BYTES);
    if (cancel) return fail(CANCELLED, "cancelado");
    if (nr != NET_OK) return fail(FromNet(nr), NetResultName(nr));

    phase = 2;
    std::string actual;
    if (!Sha256File(exePath, actual)) return fail(NO_DISK, "no se pudo leer el archivo descargado");
    if (actual != expected) return fail(BAD_HASH, "hash SHA-256 no coincide");

    ExeVersionInfo vi = ReadExeVersionInfo(exePath);
    int want[4] = {}, have[4] = {};
    if (!vi.ok || _wcsicmp(vi.productName.c_str(), L"DiscordX") != 0 ||
        !ParseVersion(vi.productVersion, have) || !ParseVersion(rel.version, want) ||
        CompareVersionArrays(have, want) != 0) {
      return fail(BAD_VERSION, "version o producto del ejecutable no coincide");
    }

    if (cancel) return fail(CANCELLED, "cancelado");
    phase = 3;
    wchar_t self[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH))
      return fail(STAGE_FAILED, "no se pudo leer la ruta de DiscordX.exe");
    std::wstring staging = std::wstring(self) + L".new";
    if (!CopyFileW(exePath.c_str(), staging.c_str(), FALSE)) {
      DWORD err = GetLastError();
      if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) {
        DeleteFileW(staging.c_str());
        if (!CopyFileW(exePath.c_str(), staging.c_str(), FALSE)) {
          std::string why = "no se pudo copiar a la carpeta de DiscordX (error " +
                            std::to_string(GetLastError()) + ")";
          return fail(STAGE_FAILED, why.c_str());
        }
      } else {
        std::string why = "no se pudo copiar a la carpeta de DiscordX (error " +
                          std::to_string(err) + ")";
        return fail(STAGE_FAILED, why.c_str());
      }
    }
    std::string stagedHash;
    if (!Sha256File(staging, stagedHash) || stagedHash != expected) {
      DeleteFileW(staging.c_str());
      return fail(STAGE_FAILED, "la copia preparada no coincide");
    }
    if (cancel) {
      DeleteFileW(staging.c_str());
      cleanup();
      return CANCELLED;
    }
    cleanup();
    preparedStaging = staging;
    LogRow("actualizacion", "v" + WToUtf8(rel.version) + " descargada y verificada");
    return DONE;
  }

  static LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
      case WM_TIMER: {
        if (result != RUNNING) { DestroyWindow(w); return 0; }
        wchar_t t[192];
        int ph = phase.load();
        if (ph == 0) {
          wcscpy(t, Tr(L"Conectando con GitHub...", L"Connecting to GitHub..."));
        } else if (ph == 1) {
          uint64_t g = got.load(), tot = total.load();
          if (tot > 0) {
            _snwprintf(t, 192, Tr(L"Descargando DiscordX v%s: %.1f de %.1f MB",
                                  L"Downloading DiscordX v%s: %.1f of %.1f MB"),
                       targetVersion.c_str(), g / 1048576.0, tot / 1048576.0);
          } else if (g > 0) {
            _snwprintf(t, 192, Tr(L"Descargando DiscordX v%s: %.1f MB",
                                  L"Downloading DiscordX v%s: %.1f MB"),
                       targetVersion.c_str(), g / 1048576.0);
          } else {
            _snwprintf(t, 192, Tr(L"Descargando DiscordX v%s...", L"Downloading DiscordX v%s..."),
                       targetVersion.c_str());
          }
          if (tot > 0) SendMessageW(bar, PBM_SETPOS, (WPARAM)std::min<uint64_t>(100, g * 100 / tot), 0);
        } else if (ph == 2) {
          wcscpy(t, Tr(L"Comprobando SHA-256 y versión...", L"Checking SHA-256 and version..."));
          SendMessageW(bar, PBM_SETPOS, 100, 0);
        } else {
          wcscpy(t, Tr(L"Preparando la actualización...", L"Preparing the update..."));
          SendMessageW(bar, PBM_SETPOS, 100, 0);
        }
        wchar_t old[192] = {};
        GetWindowTextW(label, old, 192);
        if (wcscmp(old, t) != 0) SetWindowTextW(label, t);
        return 0;
      }
      case WM_COMMAND:
        if (LOWORD(wp) != IDCANCEL) break;
        // fallthrough
      case WM_CLOSE:
        if (phase < 3) {
          cancel = true;
          EnableWindow(button, FALSE);
        }
        return 0;
      case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    return DefWindowProcW(w, m, wp, lp);
  }

  static Result RunOnce(const UpdateRelease &rel, bool silent) {
    got = 0;
    total = 0;
    cancel = false;
    result = RUNNING;
    phase = 0;
    preparedStaging.clear();
    targetVersion = rel.version;
    if (silent) {
      Result r = Work(rel);
      result = r;
      return r;
    }
    HINSTANCE hi = GetModuleHandleW(nullptr);
    INITCOMMONCONTROLSEX ic = { sizeof(ic), ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&ic);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Proc;
    wc.hInstance = hi;
    wc.lpszClassName = L"DiscordXActualizar";
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    const DWORD style = WS_CAPTION | WS_SYSMENU;
    RECT rc = { 0, 0, 440, 130 };
    AdjustWindowRect(&rc, style, FALSE);
    int W = rc.right - rc.left, H = rc.bottom - rc.top;
    HWND w = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName,
                             Tr(L"Actualizar DiscordX", L"Update DiscordX"), style,
                             (GetSystemMetrics(SM_CXSCREEN) - W) / 2,
                             (GetSystemMetrics(SM_CYSCREEN) - H) / 2,
                             W, H, nullptr, nullptr, hi, nullptr);
    label = CreateWindowExW(0, L"STATIC", Tr(L"Conectando con GitHub...", L"Connecting to GitHub..."),
                            WS_CHILD | WS_VISIBLE, 20, 18, 400, 20, w, nullptr, hi, nullptr);
    bar = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE,
                          20, 46, 400, 14, w, nullptr, hi, nullptr);
    button = CreateWindowExW(0, L"BUTTON", Tr(L"Cancelar", L"Cancel"),
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP, 330, 80, 90, 30, w,
                             (HMENU)(INT_PTR)IDCANCEL, hi, nullptr);
    NONCLIENTMETRICSW nm = {};
    nm.cbSize = sizeof(nm);
    HFONT font = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(nm), &nm, 0)
                   ? CreateFontIndirectW(&nm.lfMessageFont) : nullptr;
    if (font) for (HWND h : { label, button }) SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    SetTimer(w, 1, 100, nullptr);
    std::thread worker([rel]() { result = Work(rel); });
    MSG msg;
    while (IsWindow(w) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
      if (!IsDialogMessageW(w, &msg)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }
    if (IsWindow(w)) {
      cancel = true;
      DestroyWindow(w);
      PostQuitMessage(0);
    }
    worker.join();
    if (font) DeleteObject(font);
    Result r = (Result)result.load();
    if (cancel && r == DONE) {
      DeleteFileW(preparedStaging.c_str());
      preparedStaging.clear();
      return CANCELLED;
    }
    return r;
  }

  static std::wstring PreparedStaging() { return preparedStaging; }
}

static std::wstring UpdateInstallErrorText(UpdateInstall::Result r) {
  switch (r) {
    case UpdateInstall::NO_CONNECTION: return UpdateNetErrorText(NET_NO_CONNECTION);
    case UpdateInstall::BLOCKED: return UpdateNetErrorText(NET_BLOCKED);
    case UpdateInstall::BAD_REPLY: return UpdateNetErrorText(NET_BAD_REPLY);
    case UpdateInstall::NO_DISK: return UpdateNetErrorText(NET_NO_DISK);
    case UpdateInstall::BAD_HASH:
      return Tr(L"El archivo descargado no superó la comprobación SHA-256, así que no se ha instalado.",
                L"The downloaded file failed the SHA-256 check, so it was not installed.");
    case UpdateInstall::BAD_VERSION:
      return Tr(L"El archivo descargado no corresponde a la versión esperada, así que no se ha instalado.",
                L"The downloaded file does not match the expected version, so it was not installed.");
    case UpdateInstall::STAGE_FAILED:
      return Tr(L"No se pudo preparar la actualización en la carpeta de DiscordX. Comprueba que esa carpeta permita escribir.",
                L"Could not prepare the update in DiscordX's folder. Check that the folder is writable.");
    default:
      return Tr(L"No se pudo instalar la actualización.", L"Could not install the update.");
  }
}

static void UpdateInstalledVersionRegistry(const std::wstring &target, const std::wstring &version) {
  if (version.empty()) return;
  if (_wcsicmp(target.c_str(), GetInstalledExe().c_str()) != 0) return;
  HKEY k = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiscordX",
                    0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
  RegSetValueExW(k, L"DisplayVersion", 0, REG_SZ, (const BYTE*)version.c_str(),
                 (DWORD)((version.size() + 1) * sizeof(wchar_t)));
  RegCloseKey(k);
}

static bool ApplyUpdateAndRestart(const std::wstring &staging, const std::wstring &version) {
  g_updateApplyError.clear();
  wchar_t self[MAX_PATH] = {};
  if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) {
    g_updateApplyError = Tr(L"No se pudo preparar la actualización.", L"Could not prepare the update.");
    DeleteFileW(staging.c_str());
    return false;
  }
  std::wstring tmp = GetTempDirPath();
  if (tmp.empty()) {
    g_updateApplyError = Tr(L"No se pudo preparar la actualización.", L"Could not prepare the update.");
    DeleteFileW(staging.c_str());
    return false;
  }
  std::wstring helper = tmp + L"\\DiscordX-updater-" + std::to_wstring(GetCurrentProcessId()) +
                        L"-" + std::to_wstring(GetTickCount64()) + L".exe";
  if (!CopyFileW(self, helper.c_str(), FALSE)) {
    DWORD err = GetLastError();
    g_updateApplyError = std::wstring(Tr(L"No se pudo preparar el actualizador (error ",
                                          L"Could not prepare the updater (error ")) +
                           std::to_wstring(err) + L").";
    DeleteFileW(staging.c_str());
    LogRow("actualizacion", "no se pudo copiar el actualizador (error " + std::to_string(err) + ")");
    return false;
  }
  std::wstring cmd = L"\"" + helper + L"\" --aplicar-actualizacion " +
                     std::to_wstring(GetCurrentProcessId()) +
                     L" \"" + self + L"\" \"" + staging + L"\" \"" + g_relaunchArgs +
                     L"\" \"" + version + L"\"";
  STARTUPINFOW si = {};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi = {};
  if (!CreateProcessW(helper.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                      nullptr, tmp.c_str(), &si, &pi)) {
    DWORD err = GetLastError();
    DeleteFileW(helper.c_str());
    DeleteFileW(staging.c_str());
    g_updateApplyError = std::wstring(Tr(L"No se pudo iniciar el actualizador (error ",
                                          L"Could not start the updater (error ")) +
                           std::to_wstring(err) + L").";
    LogRow("actualizacion", "no se pudo iniciar el actualizador (error " + std::to_string(err) + ")");
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  LogRow("actualizacion", "v" + WToUtf8(version) + " lista; reiniciando para instalarla");
  return true;
}

static int RunUpdateHelper() {
  int argc = 0;
  LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv || argc < 5) {
    if (argv) LocalFree(argv);
    return 1;
  }
  DWORD parentPid = (DWORD)wcstoul(argv[2], nullptr, 10);
  std::wstring target = argv[3];
  std::wstring staging = argv[4];
  std::wstring extra = argc > 5 ? argv[5] : L"";
  std::wstring version = argc > 6 ? argv[6] : L"";
  LocalFree(argv);
  HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
  if (parent) {
    WaitForSingleObject(parent, 15000);
    CloseHandle(parent);
  }
  bool replaced = false;
  DWORD lastErr = 0;
  for (int i = 0; i < 100; i++) {
    if (MoveFileExW(staging.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      replaced = true;
      break;
    }
    lastErr = GetLastError();
    Sleep(100);
  }
  std::wstring dir = target;
  size_t slash = dir.find_last_of(L"\\/");
  if (slash != std::wstring::npos) dir.resize(slash); else dir.clear();
  auto launch = [&](DWORD &errOut) -> bool {
    std::wstring cmd = L"\"" + target + L"\"";
    if (!extra.empty()) cmd += L" " + extra;
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(target.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr,
                        dir.empty() ? nullptr : dir.c_str(), &si, &pi)) {
      errOut = GetLastError();
      return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    errOut = 0;
    return true;
  };
  if (replaced) {
    UpdateInstalledVersionRegistry(target, version);
    LogRow("actualizacion", "instalada correctamente" +
                                (version.empty() ? std::string() : " (v" + WToUtf8(version) + ")") +
                                "; reiniciando DiscordX");
    DWORD launchErr = 0;
    if (!launch(launchErr)) {
      LogRow("actualizacion", "no se pudo reiniciar DiscordX (error " + std::to_string(launchErr) + ")");
      wchar_t msg[512] = {};
      _snwprintf(msg, 512, Tr(L"DiscordX se actualizó, pero no se pudo reiniciar (error %lu).\n\nÁbrelo de nuevo.",
                              L"DiscordX was updated, but it could not restart (error %lu).\n\nOpen it again."),
                 (unsigned long)launchErr);
      MessageBoxW(nullptr, msg, L"DiscordX", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    }
  } else {
    LogRow("actualizacion", "no se pudo reemplazar DiscordX.exe (error " + std::to_string(lastErr) + ")");
    DeleteFileW(staging.c_str());
    wchar_t msg[512] = {};
    _snwprintf(msg, 512, Tr(L"No se pudo instalar la actualización (error %lu).\n\nDiscordX seguirá funcionando con la versión actual.",
                            L"Could not install the update (error %lu).\n\nDiscordX will keep working with the current version."),
               (unsigned long)lastErr);
    MessageBoxW(nullptr, msg, L"DiscordX", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    DWORD launchErr = 0;
    launch(launchErr);
  }
  wchar_t selfPath[MAX_PATH] = {};
  if (GetModuleFileNameW(nullptr, selfPath, MAX_PATH))
    MoveFileExW(selfPath, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
  return replaced ? 0 : 1;
}

static bool ConfirmInstallUpdate(const UpdateRelease &rel) {
  std::wstring msg = L"DiscordX v" + rel.version +
                     Tr(L" está disponible.\nTienes la v", L" is available.\nYou have v") +
                     GetAppVersion() + L".\n\n" +
                     Tr(L"¿Descargar e instalar la actualización ahora? DiscordX se reiniciará al terminar.",
                        L"Download and install the update now? DiscordX will restart when finished.");
  return MessageBoxW(nullptr, msg.c_str(), L"DiscordX",
                     MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) == IDYES;
}

static void ShowUpdateBalloon(const UpdateRelease &rel) {
  NOTIFYICONDATAW ni = g_nid;
  ni.uFlags = NIF_INFO;
  ni.dwInfoFlags = NIIF_INFO;
  ni.uTimeout = 10000;
  std::wstring title = Tr(L"Actualización disponible", L"Update available");
  std::wstring text = L"DiscordX v" + rel.version +
                      Tr(L" está disponible. Haz clic aquí para instalarla.",
                         L" is available. Click here to install it.");
  wcsncpy(ni.szInfoTitle, title.c_str(), 63);
  ni.szInfoTitle[63] = 0;
  wcsncpy(ni.szInfo, text.c_str(), 255);
  ni.szInfo[255] = 0;
  Shell_NotifyIconW(NIM_MODIFY, &ni);
}

static void PromptInstallUpdate(const UpdateRelease &rel) {
  if (g_updateInstalling.exchange(true)) return;
  g_updatePrefs.notifiedVersion = rel.version;
  SaveUpdatePrefs();
  bool exitNow = false;
  if (ConfirmInstallUpdate(rel)) {
    UpdateInstall::Result r = UpdateInstall::RunOnce(rel, false);
    if (r == UpdateInstall::DONE) {
      std::wstring staging = UpdateInstall::PreparedStaging();
      if (ApplyUpdateAndRestart(staging, rel.version)) {
        exitNow = true;
        ShutdownAll("actualizar a v" + WToUtf8(rel.version));
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
      } else {
        MessageBoxW(nullptr, g_updateApplyError.c_str(), L"DiscordX",
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
      }
    } else if (r != UpdateInstall::CANCELLED) {
      LogRow("actualizacion", std::string("instalacion fallida: ") + UpdateInstall::NAMES[r]);
      MessageBoxW(nullptr, UpdateInstallErrorText(r).c_str(), L"DiscordX",
                  MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    }
  }
  if (!exitNow) g_updateInstalling = false;
}

static void StartUpdateCheck(bool manual, bool silent = false) {
  bool expected = false;
  if (!g_updateChecking.compare_exchange_strong(expected, true)) {
    if (manual && !silent)
      MessageBoxW(nullptr, Tr(L"Ya se están buscando actualizaciones.", L"Already checking for updates."),
                  L"DiscordX", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    return;
  }
  g_updatePrefs.lastCheck = (long long)std::time(nullptr);
  SaveUpdatePrefs();
  ScheduleNextUpdateCheck();
  LogRow("actualizacion", "comprobando actualizaciones");
  std::thread([manual, silent]() {
    UpdateRelease rel;
    UpdateNetResult nr = FetchLatestRelease(rel);
    bool available = false;
    if (nr == NET_OK) {
      if (CompareVersions(rel.version, GetAppVersion()) > 0) {
        available = true;
        LogRow("actualizacion", "disponible v" + WToUtf8(rel.version) + " (tienes v" +
                                    WToUtf8(GetAppVersion()) + ")");
      } else {
        LogRow("actualizacion", "sin actualizaciones (v" + WToUtf8(GetAppVersion()) + ")");
      }
    } else {
      LogRow("actualizacion", std::string("error al comprobar: ") + NetResultName(nr));
    }
    UpdateState &st = UState();
    {
      std::lock_guard<std::mutex> lock(st.mx);
      if (available) {
        st.release = rel;
        st.hasRelease = true;
      } else if (nr == NET_OK) {
        st.release = UpdateRelease();
        st.hasRelease = false;
      }
      st.lastNet = nr;
    }
    g_updateChecking = false;
    PostMessageW(g_hwnd, WM_UPDATE_EVENT,
                 (WPARAM)(available ? 1 : (nr == NET_OK ? 0 : 2)),
                 (LPARAM)((manual ? 1 : 0) | (silent ? 2 : 0)));
  }).detach();
}

static void OnUpdateCheckDone(int outcome, bool manual, bool silent) {
  if (outcome == 1) {
    UpdateRelease rel;
    if (!GetAvailableUpdate(rel)) return;
    if (manual) {
      if (!silent) PromptInstallUpdate(rel);
    } else if (g_updatePrefs.notifiedVersion != rel.version) {
      g_updatePrefs.notifiedVersion = rel.version;
      SaveUpdatePrefs();
      ShowUpdateBalloon(rel);
    }
  } else if (outcome == 0) {
    if (manual && !silent) {
      std::wstring msg = L"DiscordX v" + GetAppVersion() +
                         Tr(L" ya es la última versión.", L" is already the latest version.");
      MessageBoxW(nullptr, msg.c_str(), L"DiscordX",
                  MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    }
  } else {
    UpdateNetResult nr;
    {
      UpdateState &st = UState();
      std::lock_guard<std::mutex> lock(st.mx);
      nr = st.lastNet;
    }
    if (manual && !silent) {
      std::wstring msg = std::wstring(Tr(L"No se pudo comprobar si hay actualizaciones.\n\n",
                                         L"Could not check for updates.\n\n")) +
                         UpdateNetErrorText(nr);
      MessageBoxW(nullptr, msg.c_str(), L"DiscordX",
                  MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    }
  }
}

static void InitUpdateSystem() {
  LoadUpdatePrefs();
  wchar_t self[MAX_PATH] = {};
  if (GetModuleFileNameW(nullptr, self, MAX_PATH))
    DeleteFileW((std::wstring(self) + L".new").c_str());
  CleanupStaleUpdateFiles();
  ScheduleNextUpdateCheck();
  SetTimer(g_hwnd, TIMER_TEMP_CLEANUP, 12000, nullptr);
}

static int RunUpdateCli(bool checkOnly, bool silent) {
  UpdateRelease rel;
  UpdateNetResult nr = FetchLatestRelease(rel);
  if (nr != NET_OK) {
    LogRow("actualizacion", std::string("error al comprobar: ") + NetResultName(nr));
    if (!silent) {
      std::wstring msg = std::wstring(Tr(L"No se pudo comprobar si hay actualizaciones.\n\n",
                                         L"Could not check for updates.\n\n")) +
                         UpdateNetErrorText(nr);
      MessageBoxW(nullptr, msg.c_str(), L"DiscordX",
                  MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    }
    return 1;
  }
  if (CompareVersions(rel.version, GetAppVersion()) <= 0) {
    LogRow("actualizacion", "sin actualizaciones (v" + WToUtf8(GetAppVersion()) + ")");
    if (!silent) {
      std::wstring msg = L"DiscordX v" + GetAppVersion() +
                         Tr(L" ya es la última versión.", L" is already the latest version.");
      MessageBoxW(nullptr, msg.c_str(), L"DiscordX",
                  MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    }
    return 0;
  }
  LogRow("actualizacion", "disponible v" + WToUtf8(rel.version) + " (tienes v" +
                              WToUtf8(GetAppVersion()) + ")");
  if (checkOnly) {
    if (!silent) {
      std::wstring msg = L"DiscordX v" + rel.version +
                         Tr(L" está disponible.\nTienes la v", L" is available.\nYou have v") +
                         GetAppVersion() + L".";
      MessageBoxW(nullptr, msg.c_str(), L"DiscordX",
                  MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    }
    return 0;
  }
  if (!silent && !ConfirmInstallUpdate(rel)) return 0;
  UpdateInstall::Result r = UpdateInstall::RunOnce(rel, silent);
  if (r != UpdateInstall::DONE) {
    if (r != UpdateInstall::CANCELLED) {
      LogRow("actualizacion", std::string("instalacion fallida: ") + UpdateInstall::NAMES[r]);
      if (!silent)
        MessageBoxW(nullptr, UpdateInstallErrorText(r).c_str(), L"DiscordX",
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    }
    return r == UpdateInstall::CANCELLED ? 0 : 1;
  }
  std::wstring staging = UpdateInstall::PreparedStaging();
  if (!ApplyUpdateAndRestart(staging, rel.version)) {
    if (!silent)
      MessageBoxW(nullptr, g_updateApplyError.c_str(), L"DiscordX",
                  MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
  }
  return 0;
}

static void ShowMonitor() {
  DWORD load = 0; double avail = 0, total = 0;
  GetSystemMemory(load, avail, total);
  PROCESS_MEMORY_COUNTERS_EX me = {}; me.cb = sizeof(me);
  GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&me), sizeof(me));
  double myRamMB = me.WorkingSetSize / 1048576.0;
  const std::wstring version = GetAppVersion();

  std::wstringstream ss;
  ss << std::fixed << std::setprecision(1);
  ss << L"DiscordX " << version << L"\n"
     << Tr(L"Motor: DXA v21 (Nativo C++ unificado - 0 ms CLR)\n",
           L"Engine: DXA v21 (unified native C++ - 0 ms CLR)\n")
     << Tr(L"Estado: ", L"State: ") << Utf8ToW(g_currentState)
     << Tr(L" | Modo una sola app: ", L" | Single-app mode: ")
     << (g_singleAppCoupled ? Tr(L"Sí", L"Yes") : Tr(L"no", L"No")) << L"\n\n"
     << Tr(L"Discord RAM privada estimada: ", L"Estimated Discord private RAM: ") << g_lastPrivResMB << L" MB | Commit: " << g_lastPrivMB << L" MB\n"
     << Tr(L"DiscordX.exe RAM propia: ", L"DiscordX.exe own RAM: ") << myRamMB << L" MB\n"
     << Tr(L"RAM libre del PC: ", L"PC free RAM: ") << (int)avail << L" MB " << Tr(L"de ", L"of ") << (int)total << L" MB (" << load << Tr(L"% en uso)\n", L"% used)\n")
     << Tr(L"Compresor DXA: total ", L"DXA compressor: total ") << (int)g_zpcTotalMB << Tr(L" MB | drenaje continuo sin umbrales\n\n", L" MB | continuous drain without thresholds\n\n")
     << Tr(L"Registro: ", L"Log: ") << GetDataDir() << L"\\dxa-log.csv";
  const std::wstring title = L"Monitor DiscordX " + version + L" - DXA v21";
  MessageBoxW(nullptr, ss.str().c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
}

static void ShowTrayMenu(HWND hwnd) {
  HMENU m = CreatePopupMenu();
  AppendMenuW(m, MF_STRING, IDM_OPEN, Tr(L"Abrir Discord de DiscordX", L"Open DiscordX's Discord"));
  AppendMenuW(m, MF_STRING, IDM_OPEN_OFFICIAL, Tr(L"Abrir Discord oficial (sin DiscordX)", L"Open official Discord (without DiscordX)"));
  const std::wstring monitorLabel = L"Monitor DiscordX " + GetAppVersion() + L"...";
  AppendMenuW(m, MF_STRING, IDM_MONITOR, monitorLabel.c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING | (g_dxaEnabled ? MF_CHECKED : 0), IDM_TOGGLE_DXA, Tr(L"DXA activo", L"DXA active"));
  AppendMenuW(m, MF_STRING | (g_singleAppCoupled ? MF_CHECKED : 0), IDM_TOGGLE_COUPLED, Tr(L"Modo una sola app (salir al cerrar Discord)", L"Single-app mode (exit when Discord closes)"));
  AppendMenuW(m, MF_STRING | (IsLaunchAtLoginEnabled() ? MF_CHECKED : 0), IDM_TOGGLE_LOGIN, Tr(L"Iniciar con Windows (--hidden)", L"Start with Windows (--hidden)"));
  AppendMenuW(m, MF_STRING, IDM_INSTALL, Tr(L"Instalar DiscordX (copia + accesos directos)", L"Install DiscordX (copy + shortcuts)"));
  AppendMenuW(m, MF_STRING, IDM_DISK_OPT, Tr(L"Optimizar caches frias de disco", L"Optimize cold disk caches"));
  AppendMenuW(m, MF_STRING, IDM_OPEN_LOG, Tr(L"Abrir registro DXA (CSV)", L"Open DXA log (CSV)"));
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  UpdateRelease available;
  const bool hasUpdate = GetAvailableUpdate(available);
  const bool checking = g_updateChecking.load();
  std::wstring updateLabel;
  if (g_updateInstalling) {
    updateLabel = Tr(L"Instalando actualización...", L"Installing update...");
  } else if (hasUpdate) {
    updateLabel = std::wstring(Tr(L"Instalar actualización v", L"Install update v")) + available.version;
  } else if (checking) {
    updateLabel = Tr(L"Buscando actualizaciones...", L"Checking for updates...");
  } else {
    updateLabel = Tr(L"Buscar actualizaciones", L"Check for updates");
  }
  UINT updateFlags = MF_STRING;
  if (g_updateInstalling || (checking && !hasUpdate)) updateFlags |= MF_GRAYED;
  AppendMenuW(m, updateFlags, IDM_CHECK_UPDATE, updateLabel.c_str());
  if (hasUpdate && !available.htmlUrl.empty())
    AppendMenuW(m, MF_STRING, IDM_UPDATE_NOTES, Tr(L"Ver novedades de la actualización", L"View release notes"));
  AppendMenuW(m, MF_STRING | (g_updatePrefs.autoCheck ? MF_CHECKED : 0), IDM_AUTO_UPDATE,
              Tr(L"Buscar actualizaciones automáticamente", L"Check for updates automatically"));
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  HMENU lang = CreatePopupMenu();
  AppendMenuW(lang, MF_STRING | (!g_english ? MF_CHECKED : 0), IDM_LANG_ES, L"Español");
  AppendMenuW(lang, MF_STRING | (g_english ? MF_CHECKED : 0), IDM_LANG_EN, L"English");
  AppendMenuW(m, MF_POPUP, (UINT_PTR)lang, Tr(L"Idioma", L"Language"));
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, IDM_CLOSE_DISCORD, Tr(L"Cerrar el Discord de DiscordX", L"Close DiscordX's Discord"));
  AppendMenuW(m, MF_STRING, IDM_EXIT, Tr(L"Salir de DiscordX", L"Exit DiscordX"));

  POINT pt;
  GetCursorPos(&pt);
  SetForegroundWindow(hwnd);
  TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
  DestroyMenu(m);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_TIMER:
      if (wp == TIMER_DXA) DxaTick();
      else if (wp == TIMER_UPDATE) { KillTimer(hwnd, TIMER_UPDATE); StartUpdateCheck(false); }
      else if (wp == TIMER_TEMP_CLEANUP) { KillTimer(hwnd, TIMER_TEMP_CLEANUP); CleanupStaleUpdateFiles(); }
      return 0;
    case WM_TRAYICON:
      if (lp == WM_LBUTTONUP) LaunchOfficialDiscord(false);
      else if (lp == WM_RBUTTONUP) ShowTrayMenu(hwnd);
      else if (lp == NIN_BALLOONUSERCLICK) {
        UpdateRelease rel;
        if (GetAvailableUpdate(rel)) PromptInstallUpdate(rel);
      }
      return 0;
    case WM_UPDATE_COMMAND:
      StartUpdateCheck(true);
      return 0;
    case WM_UPDATE_EVENT:
      OnUpdateCheckDone((int)wp, (lp & 1) != 0, (lp & 2) != 0);
      return 0;
    case WM_COMMAND:
      switch (LOWORD(wp)) {
        case IDM_OPEN: LaunchOfficialDiscord(false); break;
        case IDM_OPEN_OFFICIAL: LaunchUngovernedDiscord(); break;
        case IDM_MONITOR: ShowMonitor(); break;
        case IDM_LANG_ES: SetLanguage(false); break;
        case IDM_LANG_EN: SetLanguage(true); break;
        case IDM_CHECK_UPDATE: {
          UpdateRelease rel;
          if (GetAvailableUpdate(rel)) PromptInstallUpdate(rel);
          else StartUpdateCheck(true);
          break;
        }
        case IDM_AUTO_UPDATE:
          g_updatePrefs.autoCheck = !g_updatePrefs.autoCheck;
          SaveUpdatePrefs();
          ScheduleNextUpdateCheck();
          break;
        case IDM_UPDATE_NOTES: {
          UpdateRelease rel;
          if (GetAvailableUpdate(rel) && !rel.htmlUrl.empty())
            ShellExecuteW(nullptr, L"open", rel.htmlUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
          break;
        }
        case IDM_TOGGLE_DXA:
          g_dxaEnabled = !g_dxaEnabled;
          if (!g_dxaEnabled) ResetAllDiscordPolicies();
          SetTimer(hwnd, TIMER_DXA, 1, nullptr);
          break;
        case IDM_TOGGLE_COUPLED: g_singleAppCoupled = !g_singleAppCoupled; break;
        case IDM_TOGGLE_LOGIN: SetLaunchAtLogin(!IsLaunchAtLoginEnabled()); break;
        case IDM_INSTALL: IntegrateAsSingleApp(true); break;
        case IDM_DISK_OPT: OptimizeDiscordDisk(true); break;
        case IDM_OPEN_LOG: {
          std::wstring lp2 = GetDataDir() + L"\\dxa-log.csv";
          ShellExecuteW(nullptr, L"open", lp2.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
          break;
        }
        case IDM_CLOSE_DISCORD: CloseDiscordCompletely(); break;
        case IDM_EXIT:
          ShutdownAll("salir de DiscordX");
          Shell_NotifyIconW(NIM_DELETE, &g_nid);
          PostQuitMessage(0);
          break;
      }
      return 0;
    case WM_QUERYENDSESSION:
      ShutdownAll("apagado de Windows");
      return TRUE;
    case WM_DESTROY:
      Shell_NotifyIconW(NIM_DELETE, &g_nid);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

// DiscordX is already running: ask that instance to open Discord so DXA governs it.
static bool AskRunningInstanceToOpen() {
  for (int i = 0; i < 60; i++) {
    if (HWND w = FindWindowW(L"DiscordXNativeClass", nullptr)) {
      DWORD pid = 0;
      GetWindowThreadProcessId(w, &pid);
      AllowSetForegroundWindow(pid);
      return PostMessageW(w, WM_COMMAND, IDM_OPEN, 0) != FALSE;
    }
    Sleep(50);   // still starting
  }
  return false;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR lpCmd, int) {
  std::string cmd = lpCmd ? lpCmd : "";
  LoadLanguage(cmd);
  if (cmd.find("--aplicar-actualizacion") != std::string::npos) return RunUpdateHelper();
  bool startHidden = cmd.find("--hidden") != std::string::npos;
  bool doInstall = cmd.find("--instalar") != std::string::npos;
  const bool doUninstall = cmd.find("--desinstalar") != std::string::npos;
  const bool portable = cmd.find("--portable") != std::string::npos;
  const bool silent = cmd.find("--silent") != std::string::npos;
  const bool doUpdate = cmd.find("--actualizar") != std::string::npos || cmd.find("--update") != std::string::npos;
  const bool doCheckUpdate = cmd.find("--comprobar-actualizacion") != std::string::npos ||
                             cmd.find("--check-update") != std::string::npos;
  g_startHidden = startHidden;
  g_singleAppCoupled = !startHidden;
  g_relaunchArgs.clear();
  auto addRelaunch = [&](const wchar_t *arg) {
    if (!g_relaunchArgs.empty()) g_relaunchArgs += L" ";
    g_relaunchArgs += arg;
  };
  if (startHidden) addRelaunch(L"--hidden");
  if (portable) addRelaunch(L"--portable");
  if (cmd.find("--no-wincomp") != std::string::npos) addRelaunch(L"--no-wincomp");
  if (cmd.find("--lang=en") != std::string::npos) addRelaunch(L"--lang=en");
  else if (cmd.find("--lang=es") != std::string::npos) addRelaunch(L"--lang=es");

  if (cmd.find("--version") != std::string::npos) {
    const std::wstring version = GetAppVersion();
    const std::wstring msg = L"DiscordX " + version +
      Tr(L"\nDXA v21\n\nNo oficial, sin relacion con Discord Inc.",
         L"\nDXA v21\n\nUnofficial, not affiliated with Discord Inc.");
    MessageBoxW(nullptr, msg.c_str(), L"DiscordX", MB_OK | MB_ICONINFORMATION);
    return 0;
  }

  if (doUninstall) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    UninstallSelf(!silent);
    CoUninitialize();
    return 0;
  }

  if (doUpdate || doCheckUpdate) {
    if (doUpdate) {
      if (HWND w = FindWindowW(L"DiscordXNativeClass", nullptr)) {
        if (PostMessageW(w, WM_UPDATE_COMMAND, 0, 0)) return 0;
      }
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const int rc = RunUpdateCli(doCheckUpdate, silent);
    CoUninitialize();
    return rc;
  }

  bool installThenRun = false;
  if (!startHidden && !doInstall && !portable && !silent && !IsInstalled()) {
    if (MessageBoxW(nullptr,
          Tr(L"DiscordX no está instalado.\n\n"
             L"¿Instalarlo ahora? También se instalará Discord si falta.\n\n"
             L"Si prefieres usarlo sin instalar, pulsa No.",
             L"DiscordX is not installed.\n\n"
             L"Install it now? Discord will also be installed if missing.\n\n"
             L"If you prefer to run it without installing, press No."),
          L"DiscordX", MB_YESNO | MB_ICONQUESTION) == IDYES) {
      doInstall = true;
      installThenRun = true;
    }
  }

  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (doInstall) {
    IntegrateAsSingleApp(!silent && !installThenRun);
    if (installThenRun) {
      const std::wstring installed = GetInstalledExe();
      if (GetFileAttributesW(installed.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ShellExecuteW(nullptr, L"open", installed.c_str(), nullptr, GetInstallDir().c_str(), SW_SHOWNORMAL);
      }
    }
    CoUninitialize();
    return 0;
  }

  // Stable single-instance name; change it with the engine generation (v21), not
  // with every patch.
  g_mutex = CreateMutexW(nullptr, TRUE, L"Local\\DiscordX-Launcher-v21");
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    if (!startHidden && !AskRunningInstanceToOpen()) LaunchOfficialDiscord(false);
    if (g_mutex) CloseHandle(g_mutex);
    CoUninitialize();
    return 0;
  }

  // Attach a Discord instance left open by a previous DiscordX run before
  // deciding whether a new instance is needed.
  EnsureManagedJob();
  AttachGovernedToJob(FindGovernedDiscordPids());

  // Fast boot at t=0, before loading models, tray or logs.
  if (!startHidden) {
    LaunchOfficialDiscord(false);
    std::wstring exe, dir;
    if (!FindLatestDiscordExe(exe, dir) && !AnyDiscordExeRunning()) {   // no Discord: nothing to do
      if (g_mutex) CloseHandle(g_mutex);
      CoUninitialize();
      return 1;
    }
  }

  bool noWinComp = cmd.find("--no-wincomp") != std::string::npos;
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (ntdll && !noWinComp) pNtUnlockVirtualMemory = reinterpret_cast<PFN_NtUnlockVirtualMemory>(GetProcAddress(ntdll, "NtUnlockVirtualMemory"));
  FaultProbe::Release();
  FaultProbe::Measure();

  EnablePrivilege(L"SeIncreaseWorkingSetPrivilege");
  EnablePrivilege(L"SeIncreaseBasePriorityPrivilege");
  LogRow("inicio", "DiscordX Nativo C++ (DXA v21 — 0 ms CLR)");

  WNDCLASSEXW wc = {};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hInst;
  wc.lpszClassName = L"DiscordXNativeClass";
  RegisterClassExW(&wc);
  g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"DiscordX", 0, 0, 0, 0, 0, nullptr, nullptr, hInst, nullptr);

  g_icon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
  if (!g_icon) g_icon = LoadIconW(nullptr, IDI_APPLICATION);
  g_nid.cbSize = sizeof(g_nid);
  g_nid.hWnd = g_hwnd;
  g_nid.uID = 1;
  g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  g_nid.uCallbackMessage = WM_TRAYICON;
  g_nid.hIcon = g_icon;
  _snwprintf(g_nid.szTip, 128, L"DiscordX %s (DXA v21)", GetAppVersion().c_str());
  g_nid.szTip[127] = 0;
  Shell_NotifyIconW(NIM_ADD, &g_nid);

  g_evHookFg = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, DiscordWinEvent,
                               0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
  g_evHookMin = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, DiscordWinEvent,
                                0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
  InitUpdateSystem();
  PinDxaToOneCore();
  SetTimer(g_hwnd, TIMER_DXA, 1, nullptr);
  EmptyWorkingSet(GetCurrentProcess());

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  if (g_evHookFg) UnhookWinEvent(g_evHookFg);
  if (g_evHookMin) UnhookWinEvent(g_evHookMin);
  if (g_mutex) CloseHandle(g_mutex);
  CoUninitialize();
  return 0;
}
