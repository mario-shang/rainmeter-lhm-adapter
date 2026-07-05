#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <utility>
#include <cstdint>
#include <windows.h>
#include <comdef.h>
#include <Wbemidl.h>

// Queries the LibreHardwareMonitor WMI namespace for sensor data.
//
// Uses raw COM (IWbemServices) -- no .NET dependency.
// WMI namespace: root\LibreHardwareMonitor
// WMI classes: Hardware, Sensor
//
// Key properties on Hardware:
//   HardwareType (string) -- e.g. "CPU", "GpuNvidia", "SuperIO"
//   Name         (string) -- e.g. "AMD Ryzen 5 3600", "NVIDIA GeForce RTX 3060"
//
// Key properties on Sensor:
//   Name        (string) -- e.g. "CPU Package", "GPU Core"
//   SensorType  (string) -- e.g. "Temperature", "Load", "Fan", "Voltage"
//   Value       (real)   -- current sensor reading
//   Identifier  (string) -- unique sensor identifier within the hardware tree
//   Parent      (string) -- WMI __PATH to parent hardware node
//   Index       (uint32) -- sensor index within parent
class LhmWmiClient {
public:
    LhmWmiClient();
    ~LhmWmiClient();

    // Initialize COM and connect to the LHM WMI namespace.
    // Also builds the hardware lookup map.
    bool Initialize();

    // Release COM resources.
    void Shutdown();

    // Query a single sensor value by matching HardwareType, HardwareName,
    // SensorType, and SensorName.
    //
    // The HardwareName field can be empty -- in that case, any hardware name
    // matching the HardwareType and sensor fields will match.
    //
    // Returns the sensor value on success, 0.0 if not found or error.
    double QuerySensorValue(
        const std::wstring& hardwareType,
        const std::wstring& hardwareName,
        const std::wstring& sensorType,
        const std::wstring& sensorName);

    // Enumerate all sensors in the LHM namespace.
    struct SensorInfo {
        std::wstring hardwareType;
        std::wstring hardwareName;
        std::wstring sensorType;
        std::wstring sensorName;
        double value = 0.0;
    };

    std::vector<SensorInfo> EnumerateSensors();

    // Check if the LHM WMI namespace is available.
    bool IsAvailable() const { return m_connected; }

    // Rebuild the hardware lookup map (call after LHM restart).
    void RefreshHardwareMap();

private:
    // Execute a WQL query and return the enumerator.
    IEnumWbemClassObject* ExecuteQuery(const std::wstring& query);

    // Extract a string property from a WMI object.
    std::wstring GetStringProperty(IWbemClassObject* obj, const wchar_t* name);

    // Extract a numeric property from a WMI object.
    double GetNumericProperty(IWbemClassObject* obj, const wchar_t* name);

    // Build the hardware lookup map by enumerating all Hardware objects.
    // Maps __PATH -> (HardwareType, Name).
    void BuildHardwareMap();

    // Look up hardware type and name from a Sensor's Parent __PATH.
    // Returns true if found, fills hwType and hwName.
    bool LookupHardware(const std::wstring& parentPath,
                        std::wstring& hwType, std::wstring& hwName);

    // Escape special characters in a WQL string literal.
    static std::wstring WqlEscape(const std::wstring& input);

    bool m_initialized = false;
    bool m_connected = false;
    IWbemLocator* m_locator = nullptr;
    IWbemServices* m_services = nullptr;

    // Hardware lookup: __PATH -> (HardwareType, Name)
    std::unordered_map<std::wstring, std::pair<std::wstring, std::wstring>> m_hardwareMap;
};
