// Rainmeter LHM Adapter Plugin -- THIN CLIENT (out-of-process host).
//
// Reads sensor values from a shared-memory table written by the resident
// LhmHost.exe (see LhmShared.h). No CLR, no LhmBridge, no LibreHardwareMonitor,
// no sensor_map.ini in the Rainmeter process -- zero .NET in Rainmeter, so no
// loader-lock hazard. The host runs elevated (kernel-driver sensors); Rainmeter
// may run non-elevated and still read every value the host publishes.
//
// Modern Rainmeter API: Initialize(void** data, void* rm) + Rm* accessors.
//
// Robustness: if the host is not running, the mapping is absent, or a sensor id
// is not in the table, Update returns 0 and GetString returns "" -- never
// crashes. The plugin lazily (re)opens the mapping on each Update until the host
// appears, so start order does not matter.

#define RAINMETER_PLUGIN_EXPORTS
#include "RainmeterPluginApi.h"
#include "LhmShared.h"

#include <windows.h>
#include <string>
#include <mutex>
#include <cstdint>

// --- Per-measure state (plugin-owned, stored in *data) ---

struct MeasureData {
    uint32_t sensorId = 0;
    double cachedValue = 0.0;
    std::wstring cachedString;
};

// --- Global state ---

static std::mutex g_mutex;
static HANDLE g_shmMap = nullptr;            // file-mapping handle (read-only)
static const lhm::ShmHeader* g_shm = nullptr;  // mapped view (read-only)
static bool g_shmIncompatible = false;       // host protocol mismatch (give up)

// --- Rainmeter API resolution (RmReadString + RmLog/LSLog) ---

static PFN_RmReadString g_RmReadString = nullptr;
static PFN_RmLog g_RmLog = nullptr;       // modern: void RmLog(void* rm, int level, const wchar_t*)
static PFN_LSLog g_LSLog = nullptr;      // legacy: void LSLog(int level, const wchar_t*)
static bool g_rmResolved = false;

static void ResolveRainmeterApi() {
    if (g_rmResolved) return;
    g_rmResolved = true;
    HMODULE mods[2] = { GetModuleHandleW(L"Rainmeter.dll"), GetModuleHandleW(nullptr) };
    for (HMODULE h : mods) {
        if (!h) continue;
        if (!g_RmReadString)
            g_RmReadString = reinterpret_cast<PFN_RmReadString>(GetProcAddress(h, "RmReadString"));
        if (!g_RmLog)
            g_RmLog = reinterpret_cast<PFN_RmLog>(GetProcAddress(h, "RmLog"));
        if (!g_LSLog)
            g_LSLog = reinterpret_cast<PFN_LSLog>(GetProcAddress(h, "LSLog"));
        if (g_RmReadString && g_RmLog) break;
    }
}

static const wchar_t* RmReadStr(void* rm, const wchar_t* option, const wchar_t* def) {
    if (!g_RmReadString || !rm) return def;
    return g_RmReadString(rm, option, def, /*formula=*/0);
}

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

// Lazily open the host's shared memory (read-only). Called on Update/Initialize
// until mapped, so the plugin connects once the host starts. No-op once mapped
// or once an incompatible host was seen.
static void EnsureShm(void* rm) {
    if (g_shm || g_shmIncompatible) return;
    if (!g_shmMap) {
        g_shmMap = OpenFileMappingW(FILE_MAP_READ, FALSE, lhm::kShmName);
        if (!g_shmMap) return;  // host not running yet
    }
    auto* p = static_cast<const lhm::ShmHeader*>(
        MapViewOfFile(g_shmMap, FILE_MAP_READ, 0, 0, 0));
    if (!p) {
        CloseHandle(g_shmMap);
        g_shmMap = nullptr;
        return;
    }
    if (p->magic != lhm::kShmMagic || p->version != lhm::kShmVersion) {
        UnmapViewOfFile(p);
        CloseHandle(g_shmMap);
        g_shmMap = nullptr;
        g_shmIncompatible = true;
        RmLogLine(rm, RMLOG_ERROR,
            L"LHM Adapter: host shared-memory protocol mismatch; ignoring host.");
        return;
    }
    g_shm = p;
    RmLogLine(rm, RMLOG_NOTICE,
        L"LHM Adapter: connected to LHM host shared memory.");
}

// --- Plugin exports (modern Rainmeter API) ---

RM_EXPORT void Initialize(void** data, void* rm) {
    std::lock_guard<std::mutex> lock(g_mutex);
    ResolveRainmeterApi();
    EnsureShm(rm);
    auto* m = new MeasureData();
    const wchar_t* sid = RmReadStr(rm, L"HWiNFOSensorId", L"0");
    m->sensorId = ParseUint(sid);
    *data = m;
}

RM_EXPORT double Update(void* data) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto* m = static_cast<MeasureData*>(data);
    if (!m) return 0.0;
    EnsureShm(nullptr);  // rm unavailable in Update; RmLogLine tolerates null
    double v = 0.0;
    if (g_shm && lhm::ReadSensor(g_shm, m->sensorId, &v)) {
        m->cachedValue = v;
        wchar_t buf[64];
        swprintf_s(buf, 64, L"%.1f", v);
        m->cachedString = buf;
    }
    return m->cachedValue;
}

RM_EXPORT void Reload(void* data, void* rm, double* maxValue) {
    (void)maxValue;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto* m = static_cast<MeasureData*>(data);
    if (!m) return;
    EnsureShm(rm);
    m->sensorId = ParseUint(RmReadStr(rm, L"HWiNFOSensorId", L"0"));
}

RM_EXPORT const wchar_t* GetString(void* data, int flags) {
    (void)flags;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto* m = static_cast<MeasureData*>(data);
    if (!m) return L"";
    // Empty until a value was read (host down / sensor not found / not yet refreshed).
    return m->cachedString.c_str();
}

RM_EXPORT void Finalize(void* data) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto* m = static_cast<MeasureData*>(data);
    delete m;
    // The shared-memory mapping is kept for the process lifetime (cheap; shared
    // by all measures). Process exit reclaims it.
}

// --- DLL entry point ---

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}