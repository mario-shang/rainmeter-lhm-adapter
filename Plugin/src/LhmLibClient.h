#pragma once

#include <string>

// LhmLibClient -- loads LibreHardwareMonitorLib.dll by hosting the .NET CLR
// from the native plugin process and driving the LHM Computer/Sensor API
// through a small managed bridge assembly (LhmBridge.dll).
//
// This replaces the Phase 1 WMI client (LhmWmiClient). The public interface
// is intentionally a subset of the old client so Plugin.cpp needs minimal
// changes:
//   Initialize()          -- boot the CLR, load LhmBridge, open LHM Computer
//   Shutdown()            -- close the Computer (the CLR itself stays loaded)
//   QuerySensorValue(...) -- return a single sensor reading
//   IsAvailable()         -- true once Initialize succeeded
//
// How it works:
//   1. CorBindToRuntimeEx (mscoree.dll) starts the .NET Framework 4 runtime
//      and yields ICorRuntimeHost.
//   2. ICorRuntimeHost::GetDefaultDomain gives the default AppDomain, which
//      is consumed through the mscorlib type library (#import mscorlib.tlb).
//   3. _AppDomain::CreateInstanceFrom loads LhmBridge.dll and constructs
//      LhmAdapter.Bridge; the resulting managed object is driven through
//      System.Type.InvokeMember (reflection), so the native side only ever
//      marshals strings and doubles.
//
// No admin rights are required for the CLR hosting itself; whether a given
// sensor is readable without elevation depends on the LHM hardware driver
// (see docs/architecture.md).
class LhmLibClient {
public:
    LhmLibClient();
    ~LhmLibClient();

    LhmLibClient(const LhmLibClient&) = delete;
    LhmLibClient& operator=(const LhmLibClient&) = delete;

    // Boot the CLR, load LhmBridge.dll (expected beside HWiNFO.dll) and open
    // the LHM Computer against the LibreHardwareMonitorLib.dll located by
    // FindLhmLibPath(). Idempotent: returns the cached result on repeat calls.
    bool Initialize();

    // Close the LHM Computer. The CLR cannot be unloaded, so the runtime
    // remains in the host process until Rainmeter exits.
    void Shutdown();

    // Return the current value of the sensor identified by the four matching
    // fields. Empty hardwareType/hardwareName act as wildcards. Returns 0.0
    // if the sensor is not found or the client is unavailable.
    double QuerySensorValue(
        const std::wstring& hardwareType,
        const std::wstring& hardwareName,
        const std::wstring& sensorType,
        const std::wstring& sensorName);

    // Enumerate every sensor in the opened Computer tree and return them as
    // newline-separated "HardwareType|HardwareName|SensorType|SensorName"
    // tuples (no trailing newline). Empty if unavailable. The generate_map
    // tool hashes each tuple (FNV-1a, UTF-8) to a sensor ID and writes
    // sensor_map.ini through the same enumeration path GetValue matches.
    std::wstring ListSensors();
void Update();

    // True once Initialize() has successfully opened the LHM Computer.
    bool IsAvailable() const;

private:
    struct Impl;
    Impl* m_impl = nullptr;
};