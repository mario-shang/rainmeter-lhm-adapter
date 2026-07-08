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
//
// Robustness: any failure (CLR host unavailable, sensor_map.ini missing, or an
// unknown HWiNFOSensorId) degrades to Update()==0 and GetString()=="" without
// crashing. A best-effort hint is written to Rainmeter.log via RmLog (or the
// legacy LSLog) when resolvable; otherwise logging is silently skipped.

#define RAINMETER_PLUGIN_EXPORTS
#include "RainmeterPluginApi.h"
#include "SensorMap.h"
#include "LhmLibClient.h"

#include <windows.h>
#include <string>
#include <mutex>
#include <memory>
#include <cstdint>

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
static bool g_sensorMapLoaded = false;  // lazy-load attempted once (success or failure)

// --- Rainmeter API resolution (RmReadString + RmLog/LSLog) ---
//
// Rainmeter.dll exports the Rm* accessors and RmLog; the standalone test harness
// exports only RmReadString. All are resolved at runtime with GetProcAddress so
// the plugin links no Rainmeter import library. Anything not found is silently
// skipped: the plugin degrades to returning 0 / empty strings and never crashes.

static PFN_RmReadString g_RmReadString = nullptr;
static PFN_RmLog g_RmLog = nullptr;       // modern: void RmLog(void* rm, int level, const wchar_t*)
static PFN_LSLog g_LSLog = nullptr;      // legacy: void LSLog(int level, const wchar_t*)
static bool g_rmResolved = false;

static void ResolveRainmeterApi() {
    if (g_rmResolved) return;
    g_rmResolved = true;
    // Rainmeter.dll first (the real host); then this module, since the test
    // harness exposes RmReadString via GetModuleHandle(NULL).
    HMODULE mods[2] = { GetModuleHandleW(L"Rainmeter.dll"), GetModuleHandleW(nullptr) };
    for (HMODULE h : mods) {
        if (!h) continue;
        if (!g_RmReadString)
            g_RmReadString = reinterpret_cast<PFN_RmReadString>(GetProcAddress(h, "RmReadString"));
        if (!g_RmLog)
            g_RmLog = reinterpret_cast<PFN_RmLog>(GetProcAddress(h, "RmLog"));
        if (!g_LSLog)
            g_LSLog = reinterpret_cast<PFN_LSLog>(GetProcAddress(h, "LSLog"));
        if (g_RmReadString && g_RmLog) break;  // modern API fully resolved
    }
}

// Read a string option for measure `rm`. Returns `def` if the API/option is
// unavailable. The result is valid only until the next Rm* call.
static const wchar_t* RmReadStr(void* rm, const wchar_t* option, const wchar_t* def) {
    if (!g_RmReadString || !rm) return def;
    return g_RmReadString(rm, option, def, /*formula=*/0);
}

// Best-effort log line to Rainmeter.log. Prefers the modern RmLog(rm, ...); falls
// back to the legacy LSLog(level, ...). Silently does nothing if neither is
// resolved (e.g. under the standalone test harness, which exports no logger).
static void RmLogLine(void* rm, int level, const wchar_t* message) {
    if (g_RmLog && rm) { g_RmLog(rm, level, message); return; }
    if (g_LSLog)       { g_LSLog(level, message); }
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

// --- Plugin exports (modern Rainmeter API) ---

RM_EXPORT void Initialize(void** data, void* rm) {
    std::lock_guard<std::mutex> lock(g_mutex);

    ResolveRainmeterApi();

    // Lazy-init the LHM client on first measure (boots the CLR + opens the LHM
    // Computer). On failure IsAvailable() stays false: every later Update
    // returns 0 and GetString returns "" -- never crashes.
    if (!LhmClient().IsAvailable()) {
        if (!LhmClient().Initialize()) {
            RmLogLine(rm, RMLOG_WARNING,
                L"LHM Adapter: failed to initialize the CLR host / LibreHardwareMonitor; values will be unavailable.");
        }
    }

    auto* m = new MeasureData();

    // Lazy-load the sensor map once. A missing/empty file is non-fatal: every
    // measure's Lookup returns nullptr and Update/GetString degrade gracefully.
    if (!g_sensorMapLoaded) {
        g_sensorMapLoaded = true;
        const wchar_t* cfg = RmReadStr(rm, L"LHMAdapterConfig", L"");
        if (cfg && cfg[0]) {
            g_configPath = cfg;  // copy now: pointer invalidated by next Rm* call
        } else {
            g_configPath = GetDefaultConfigPath();
        }
        bool loaded = g_sensorMap.LoadFromFile(g_configPath.c_str());
        if (!loaded || g_sensorMap.Count() == 0) {
            RmLogLine(rm, RMLOG_WARNING,
                L"LHM Adapter: sensor_map.ini not found or empty; HWiNFOSensorId values cannot be resolved.");
        }
    }

    const wchar_t* sid = RmReadStr(rm, L"HWiNFOSensorId", L"0");
    m->sensorId = ParseUint(sid);  // parse before next Rm* call
    m->sensorInstance = ParseUint(RmReadStr(rm, L"HWiNFOSensorInstance", L"0"));

    m->mapping = g_sensorMap.Lookup(m->sensorId);
    if (!m->mapping) {
        RmLogLine(rm, RMLOG_WARNING,
            L"LHM Adapter: no sensor_map.ini entry for this HWiNFOSensorId.");
    }

    *data = m;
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
    // No mapping (sensor_map.ini missing / id not found) or no CLR host: return
    // an empty string rather than a stale or fabricated value.
    if (!m || !m->mapping) return L"";
    return m->cachedString.c_str();
}

RM_EXPORT void Finalize(void* data) {
    std::lock_guard<std::mutex> lock(g_mutex);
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