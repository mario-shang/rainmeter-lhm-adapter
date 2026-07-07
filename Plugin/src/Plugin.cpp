// Rainmeter LHM Adapter Plugin
//
// Emulates the HWiNFO plugin interface for Rainmeter, reading sensors from
// LibreHardwareMonitor via an in-process .NET CLR host + LhmBridge, and mapping
// HWiNFO numeric sensor IDs (FNV-1a of the LHM sensor tuple) via sensor_map.ini.
//
// Uses the MODERN Rainmeter plugin API (Rainmeter 3.0+/4.x):
//   Initialize(void** data, void* rm)  -- rm reads options via RmReadString;
//                                         *data stores per-measure state.
//   Update(void* data) / Reload / GetString / Finalize(void* data)
// The legacy 5-arg Initialize(HMODULE,UINT,...) signature is NOT used: modern
// Rainmeter calls the 1-(rm)-arg form, and mixing signatures yields garbage
// section/iniFile pointers (the Phase 3B crash root cause).

#define RAINMETER_PLUGIN_EXPORTS
#include "RainmeterPluginApi.h"
#include "SensorMap.h"
#include "LhmLibClient.h"

#include <windows.h>
#include <string>
#include <mutex>
#include <memory>
#include <cstdint>
#include <cstdarg>

// --- Per-measure state (plugin-owned, stored in *data) ---

struct MeasureData {
    uint32_t sensorId = 0;
    uint32_t sensorInstance = 0;
    double cachedValue = 0.0;
    std::wstring cachedString;
    const SensorMapping* mapping = nullptr;  // into g_sensorMap (global)
};

// --- Global state ---

// One LHM client + sensor map shared across all measures. The bridge refreshes
// readings at most every 250 ms (see LhmBridge).
// LHM client is a leaked heap allocation (never destroyed): its destructor calls
// Shutdown(), which blocks on the MTA worker thread -- running that under the
// loader lock (DllMain PROCESS_DETACH / static cleanup) deadlocks. Leaking keeps
// the CLR/LHM alive for the process lifetime (no re-host on skin refresh) and
// lets the OS reclaim everything at exit.
static LhmLibClient& LhmClient() {
    static LhmLibClient* p = new LhmLibClient();
    return *p;
}
static SensorMap g_sensorMap;
static std::mutex g_mutex;   // serializes plugin calls (Rainmeter is single-threaded per skin, but be safe)
static std::wstring g_configPath;

// --- Rm* API resolution (Rainmeter.dll, or the host EXE for the test harness) ---

static PFN_RmReadString g_RmReadString = nullptr;
static bool g_rmResolved = false;

static void ResolveRm() {
    if (g_rmResolved) return;
    g_rmResolved = true;
    HMODULE mods[2] = { GetModuleHandleW(L"Rainmeter.dll"), GetModuleHandleW(nullptr) };
    for (HMODULE h : mods) {
        if (!h) continue;
        auto p = reinterpret_cast<PFN_RmReadString>(GetProcAddress(h, "RmReadString"));
        if (p) { g_RmReadString = p; break; }
    }
}

// Read a string option for measure `rm`. Returns `def` if the API/option is
// unavailable. The result is valid only until the next Rm* call.
static const wchar_t* RmReadStr(void* rm, const wchar_t* option, const wchar_t* def) {
    if (!g_RmReadString || !rm) return def;
    return g_RmReadString(rm, option, def, /*formula=*/0);
}

// --- Helpers ---

static uint32_t ParseUint(const wchar_t* s) {
    uint32_t v = 0;
    if (!s) return 0;
    while (*s >= L'0' && *s <= L'9') { v = v * 10u + (uint32_t)(*s - L'0'); ++s; }
    return v;
}

static std::wstring GetDefaultConfigPath() {
    wchar_t appData[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) > 0) {
        std::wstring p = appData;
        p += L"\\Rainmeter\\Plugins\\LHMAdapter\\sensor_map.ini";
        return p;
    }
    return L"sensor_map.ini";
}

static bool EnvFlag(const wchar_t* name) {
    return GetEnvironmentVariableW(name, nullptr, 0) != 0;
}

// --- Diagnostic trace (Phase 3B). Append-only %LOCALAPPDATA%\lhm_plugin_trace.log;
// opened/closed per call so the line is on disk even if Rainmeter is torn down by a
// crash (WER) right after -- last logged step == crash site. Best-effort, never throws.
static void Trace(const wchar_t* fmt, ...) {
    wchar_t path[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    if (wcscat_s(path, MAX_PATH, L"\\lhm_plugin_trace.log") != 0) return;
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    wchar_t body[1024];
    va_list args; va_start(args, fmt);
    int blen = _vsnwprintf_s(body, 1024, _TRUNCATE, fmt, args);
    va_end(args);
    if (blen < 0) blen = 0;
    SYSTEMTIME st; GetLocalTime(&st);
    DWORD tid = GetCurrentThreadId();
    wchar_t line[1200];
    int ll = swprintf_s(line, 1200,
        L"[%04d-%02d-%02d %02d:%02d:%02d.%03d tid=%lu] %s\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        st.wMilliseconds, (unsigned long)tid, body);
    if (ll > 0) {
        char buf[2400];
        int u8 = WideCharToMultiByte(CP_UTF8, 0, line, ll, buf, (int)sizeof(buf), nullptr, nullptr);
        if (u8 > 0) { DWORD wr; WriteFile(h, buf, (DWORD)u8, &wr, nullptr); }
    }
    CloseHandle(h);
}

// --- Plugin exports (modern Rainmeter API) ---

RM_EXPORT void Initialize(void** data, void* rm) {
    std::lock_guard<std::mutex> lock(g_mutex);

    Trace(L"Initialize entry rm=%p", rm);
    ResolveRm();

    // Diagnostic do-nothing stub: still allocate minimal state so
    // Update/Finalize are well-formed. Tests pure DLL-load + API wiring.
    if (EnvFlag(L"LHM_STUB")) {
        Trace(L"  STUB mode: minimal data, no CLR, no options");
        *data = new MeasureData();
        return;
    }

    // Lazy-init the LHM client on first measure. LHM_DISABLE_CLR=1 skips CLR
    // hosting (Update returns 0) but option reads still run.
    if (!LhmClient().IsAvailable() && !EnvFlag(L"LHM_DISABLE_CLR")) {
        Trace(L"  g_lhmClient.Initialize (boot CLR) BEFORE");
        LhmClient().Initialize();
        Trace(L"  g_lhmClient.Initialize (boot CLR) AFTER available=%d",
              LhmClient().IsAvailable() ? 1 : 0);
    } else if (EnvFlag(L"LHM_DISABLE_CLR")) {
        Trace(L"  LHM_DISABLE_CLR=1: CLR host skipped");
    }

    auto* m = new MeasureData();

    // Lazy-load the sensor map on first measure.
    if (g_sensorMap.Count() == 0) {
        const wchar_t* cfg = RmReadStr(rm, L"LHMAdapterConfig", L"");
        if (cfg && cfg[0]) {
            g_configPath = cfg;  // copy now: pointer invalidated by next Rm* call
        } else {
            g_configPath = GetDefaultConfigPath();
        }
        Trace(L"  config=%s", g_configPath.c_str());
        g_sensorMap.LoadFromFile(g_configPath.c_str());
        Trace(L"  sensor_map count=%u", (unsigned)g_sensorMap.Count());
    }

    const wchar_t* sid = RmReadStr(rm, L"HWiNFOSensorId", L"0");
    m->sensorId = ParseUint(sid);  // parse before next Rm* call
    m->sensorInstance = ParseUint(RmReadStr(rm, L"HWiNFOSensorInstance", L"0"));
    Trace(L"  sensorId=%u instance=%u", (unsigned)m->sensorId, (unsigned)m->sensorInstance);

    m->mapping = g_sensorMap.Lookup(m->sensorId);
    Trace(L"  mapping=%d", m->mapping ? 1 : 0);

    *data = m;
    Trace(L"Initialize exit");
}

RM_EXPORT double Update(void* data) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto* m = static_cast<MeasureData*>(data);
    if (!m) return 0.0;

    if (m->mapping && LhmClient().IsAvailable()) {
        double value = LhmClient().QuerySensorValue(
            m->mapping->hardwareType,
            m->mapping->hardwareName,
            m->mapping->sensorType,
            m->mapping->sensorName);
        m->cachedValue = value;
        wchar_t buf[64];
        swprintf_s(buf, 64, L"%.1f", value);
        m->cachedString = buf;
    }
    return m->cachedValue;
}

RM_EXPORT void Reload(void* data, void* rm, double* maxValue) {
    (void)maxValue;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto* m = static_cast<MeasureData*>(data);
    if (!m) return;

    m->sensorId = ParseUint(RmReadStr(rm, L"HWiNFOSensorId", L"0"));
    m->sensorInstance = ParseUint(RmReadStr(rm, L"HWiNFOSensorInstance", L"0"));
    if (!g_configPath.empty()) {
        g_sensorMap.LoadFromFile(g_configPath.c_str());
    }
    m->mapping = g_sensorMap.Lookup(m->sensorId);
}

RM_EXPORT const wchar_t* GetString(void* data, int flags) {
    (void)flags;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto* m = static_cast<MeasureData*>(data);
    if (!m) return L"";

    if (!m->mapping) {
        wchar_t buf[32];
        swprintf_s(buf, 32, L"%u", (unsigned)m->sensorId);
        m->cachedString = buf;
    }
    return m->cachedString.c_str();
}

RM_EXPORT void Finalize(void* data) {
    std::lock_guard<std::mutex> lock(g_mutex);
    Trace(L"Finalize entry");
    auto* m = static_cast<MeasureData*>(data);
    delete m;
    // The CLR/LHM client is kept alive for the process (cheap; avoids
    // re-hosting on skin refresh). Process exit reclaims it.
}

// --- DLL entry point ---

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}