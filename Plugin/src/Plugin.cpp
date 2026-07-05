// Rainmeter LHM Adapter Plugin
//
// This DLL emulates the HWiNFO plugin interface for Rainmeter.
// Instead of reading HWiNFO shared memory, it loads the LibreHardwareMonitorLib .NET library via an in-process
// CLR host and maps HWiNFO numeric sensor IDs to LHM sensor identifiers.
//
// Rainmeter plugin entry points:
//   Initialize  — called once per measure on skin load/refresh
//   Update      — called every Update cycle to get the sensor value
//   Reload      — called when the skin is refreshed
//   GetString   — called to retrieve a string value (optional)
//   Finalize    — called when the measure is destroyed
//
// Measure config in Rainmeter skin:
//   [Measure]
//   Measure=Plugin
//   Plugin=HWiNFO.dll
//   HWiNFOSensorId=1234567890
//   HWiNFOSensorInstance=0

#define RAINMETER_PLUGIN_EXPORTS
#include "RainmeterPluginApi.h"
#include "SensorMap.h"
#include "LhmLibClient.h"

#include <windows.h>
#include <string>
#include <unordered_map>
#include <mutex>

// ─── Per-measure state ─────────────────────────────────────────────────────

struct MeasureData {
    uint32_t sensorId = 0;
    uint32_t sensorInstance = 0;
    double cachedValue = 0.0;
    std::wstring cachedString;
    const SensorMapping* mapping = nullptr;  // pointer into SensorMap (owned globally)
};

// ─── Global state ──────────────────────────────────────────────────────────

// We use a single LHM client shared across all measures. The bridge
// refreshes sensor readings at most every 250 ms (see LhmBridge).
static LhmLibClient g_lhmClient;
static SensorMap g_sensorMap;
static std::unordered_map<UINT, MeasureData> g_measures;
static std::mutex g_mutex;  // protects g_measures (Rainmeter may call from multiple threads)

// Configuration file path
static std::wstring g_configPath;

// ─── Helper: build config file path ────────────────────────────────────────

// TODO: On real Windows, this should read from:
//   %APPDATA%\Rainmeter\Plugins\LHMAdapter\sensor_map.ini
// For now we also support an explicit path passed via the skin measure's
// LHMAdapterConfig option, falling back to a default relative path.
static std::wstring GetDefaultConfigPath() {
    wchar_t appData[MAX_PATH] = {0};
    // TODO: Use SHGetFolderPath or knownfolder API on real Windows
    if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) > 0) {
        std::wstring path = appData;
        path += L"\\Rainmeter\\Plugins\\LHMAdapter\\sensor_map.ini";
        return path;
    }
    return L"sensor_map.ini";
}

static void LoadConfig(const std::wstring& path) {
    // TODO: On actual Windows, create directory if it doesn't exist
    g_configPath = path;
    g_sensorMap.LoadFromFile(path.c_str());
}

// ─── Plugin Exports ────────────────────────────────────────────────────────

RM_EXPORT UINT RMAPI Initialize(
    HMODULE instance,
    UINT id,
    const wchar_t* iniFile,
    const wchar_t* section,
    const wchar_t* measure) {

    std::lock_guard<std::mutex> lock(g_mutex);

    // Lazy-init the LHM client on first measure
    if (!g_lhmClient.IsAvailable()) {
        // TODO: Log warning if LHM init fails
        g_lhmClient.Initialize();
    }

    // Lazy-load config on first measure (if not already loaded)
    if (g_sensorMap.Count() == 0) {
        // Check if the measure section specifies an explicit config path
        // Rainmeter skin format:
        //   LHMAdapterConfig=C:\path\to\sensor_map.ini
        wchar_t buffer[4096] = {0};
        DWORD len = GetPrivateProfileStringW(
            section, L"LHMAdapterConfig", L"", buffer, 4096, iniFile);

        if (len > 0) {
            LoadConfig(buffer);
        } else {
            LoadConfig(GetDefaultConfigPath());
        }
    }

    MeasureData data;

    // Read HWiNFOSensorId from the measure's INI section
    data.sensorId = GetPrivateProfileIntW(
        section, L"HWiNFOSensorId", 0, iniFile);

    // Read HWiNFOSensorInstance (defaults to 0)
    data.sensorInstance = GetPrivateProfileIntW(
        section, L"HWiNFOSensorInstance", 0, iniFile);

    // Look up the mapping
    data.mapping = g_sensorMap.Lookup(data.sensorId);

    // TODO: Log warning if mapping not found for this sensorId
    //       Rainmeter debug log: RmLog(LOG_WARNING, L"...");

    g_measures[id] = std::move(data);
    return id;  // Return the measure ID on success, 0 on failure
}

RM_EXPORT double RMAPI Update(UINT id) {
    std::lock_guard<std::mutex> lock(g_mutex);

    auto it = g_measures.find(id);
    if (it == g_measures.end()) {
        return 0.0;
    }

    MeasureData& data = it->second;

    if (data.mapping && g_lhmClient.IsAvailable()) {
        // Query LHM for the sensor value
        double value = g_lhmClient.QuerySensorValue(
            data.mapping->hardwareType,
            data.mapping->hardwareName,
            data.mapping->sensorType,
            data.mapping->sensorName);

        data.cachedValue = value;

        // Update cached string representation
        wchar_t buf[64];
        swprintf_s(buf, 64, L"%.1f", value);
        data.cachedString = buf;
    }

    return data.cachedValue;
}

RM_EXPORT void RMAPI Reload(
    UINT id,
    const wchar_t* iniFile,
    const wchar_t* section,
    const wchar_t* measure) {

    std::lock_guard<std::mutex> lock(g_mutex);

    auto it = g_measures.find(id);
    if (it == g_measures.end()) {
        return;
    }

    MeasureData& data = it->second;

    // Re-read sensor ID and instance from the skin
    data.sensorId = GetPrivateProfileIntW(
        section, L"HWiNFOSensorId", 0, iniFile);

    data.sensorInstance = GetPrivateProfileIntW(
        section, L"HWiNFOSensorInstance", 0, iniFile);

    // Re-load config (it may have changed)
    if (!g_configPath.empty()) {
        g_sensorMap.LoadFromFile(g_configPath.c_str());
    }

    data.mapping = g_sensorMap.Lookup(data.sensorId);
}

RM_EXPORT const wchar_t* RMAPI GetString(UINT id, int flags) {
    std::lock_guard<std::mutex> lock(g_mutex);

    auto it = g_measures.find(id);
    if (it == g_measures.end()) {
        return L"";
    }

    MeasureData& data = it->second;

    // If the sensor has no mapping, return the sensor ID as string
    if (!data.mapping) {
        wchar_t buf[32];
        swprintf_s(buf, 32, L"%u", data.sensorId);
        data.cachedString = buf;
    }

    return data.cachedString.c_str();
}

RM_EXPORT void RMAPI Finalize(HMODULE instance, UINT id) {
    std::lock_guard<std::mutex> lock(g_mutex);

    g_measures.erase(id);

    // If this was the last measure, clean up WMI
    if (g_measures.empty()) {
        g_lhmClient.Shutdown();
        g_sensorMap.Clear();
    }
}

// ─── DLL Entry Point ──────────────────────────────────────────────────────

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hModule);
            break;
        case DLL_PROCESS_DETACH:
            // Clean up if Finalize wasn't called for all measures
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_measures.clear();
                g_lhmClient.Shutdown();
                g_sensorMap.Clear();
            }
            break;
        case DLL_THREAD_ATTACH:
        case DLL_THREAD_DETACH:
            break;
    }
    return TRUE;
}
