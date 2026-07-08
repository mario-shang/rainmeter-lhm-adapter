#pragma once

#include <string>
#include <vector>
#include <cstdint>

// Stores the LHM WMI query parameters for a single sensor.
// Maps one HWiNFO sensor ID to the four WMI filter fields.
struct SensorMapping {
    uint32_t sensorId = 0;
    std::wstring hardwareType;   // e.g. CPU, GpuNvidia, SuperIO
    std::wstring hardwareName;   // e.g. AMD Ryzen 5 3600 (can be empty)
    std::wstring sensorType;     // e.g. Temperature, Load, Fan
    std::wstring sensorName;     // e.g. CPU Package, GPU Core

    bool operator==(const SensorMapping& other) const {
        return sensorId == other.sensorId
            && hardwareType == other.hardwareType
            && hardwareName == other.hardwareName
            && sensorType == other.sensorType
            && sensorName == other.sensorName;
    }

    bool operator!=(const SensorMapping& other) const {
        return !(*this == other);
    }
};

// Reads the sensor_map.ini file and provides lookup by HWiNFO sensor ID.
//
// File format:
//   [Sensors]
//   <sensor_id> = <HardwareType>|<HardwareName>|<SensorType>|<SensorName>
//
// Example:
//   1234567890 = CPU||Temperature|CPU Package
//   0987654321 = GpuNvidia||Temperature|GPU Core
class SensorMap {
public:
    SensorMap() = default;
    ~SensorMap() = default;

    // Load mappings from an INI file path.
    // Returns true on success, false if the file could not be read.
    // Clears any previously loaded mappings before loading.
    bool LoadFromFile(const wchar_t* filePath);

    // Look up a sensor mapping by HWiNFO sensor ID.
    // Returns nullptr if not found.
    const SensorMapping* Lookup(uint32_t sensorId) const;

    // Indexed access over loaded mappings (0..Count()-1). nullptr if out of range.
    const SensorMapping* GetAt(size_t index) const;

    // Number of loaded mappings.
    size_t Count() const { return m_mappings.size(); }

    // Clear all mappings.
    void Clear();

private:
    // Parse a single "key = value" line from the INI file.
    // Returns true if the line was successfully parsed as a sensor mapping.
    bool ParseLine(const std::wstring& line);

    std::vector<SensorMapping> m_mappings;
};
