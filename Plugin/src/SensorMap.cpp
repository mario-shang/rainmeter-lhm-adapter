#include "SensorMap.h"
#include <fstream>
#include <sstream>
#include <algorithm>

// Helper: trim whitespace from a wstring (in-place)
static void Trim(std::wstring& s) {
    // Left trim
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), [](wchar_t ch) {
        return ch != L' ' && ch != L'\t' && ch != L'\r';
    }));
    // Right trim
    s.erase(std::find_if(s.rbegin(), s.rend(), [](wchar_t ch) {
        return ch != L' ' && ch != L'\t' && ch != L'\r';
    }).base(), s.end());
}

// Helper: split a wstring by delimiter
static std::vector<std::wstring> Split(const std::wstring& s, wchar_t delimiter) {
    std::vector<std::wstring> parts;
    std::wstringstream ss(s);
    std::wstring item;
    while (std::getline(ss, item, delimiter)) {
        parts.push_back(item);
    }
    // std::getline skips trailing empty tokens — restore them
    // Count delimiters to know how many parts we expect
    size_t delimCount = std::count(s.begin(), s.end(), delimiter);
    while (parts.size() < delimCount + 1) {
        parts.push_back(L"");
    }
    return parts;
}

bool SensorMap::LoadFromFile(const wchar_t* filePath) {
    Clear();

    std::wifstream file(filePath);
    if (!file.is_open()) {
        return false;
    }

    // Read the file line by line
    std::wstring line;
    bool inSensorsSection = false;

    while (std::getline(file, line)) {
        Trim(line);

        // Skip empty lines and comments
        if (line.empty() || line[0] == L';' || line[0] == L'#') {
            continue;
        }

        // Section header
        if (line[0] == L'[') {
            // Check if this is the [Sensors] section
            std::wstring section = line;
            // Convert to lower for case-insensitive comparison
            std::transform(section.begin(), section.end(), section.begin(), ::towlower);
            inSensorsSection = (section == L"[sensors]");
            continue;
        }

        // Parse key=value lines only in the [Sensors] section
        if (inSensorsSection) {
            ParseLine(line);
        }
    }

    return true;
}

bool SensorMap::ParseLine(const std::wstring& line) {
    // Find the '=' separator
    size_t eqPos = line.find(L'=');
    if (eqPos == std::wstring::npos) {
        return false;
    }

    // Parse sensor ID (left side of =)
    std::wstring idStr = line.substr(0, eqPos);
    Trim(idStr);
    if (idStr.empty()) {
        return false;
    }

    uint32_t sensorId = 0;
    try {
        sensorId = static_cast<uint32_t>(std::stoull(idStr));
    } catch (...) {
        return false;
    }

    // Parse WMI parameters (right side of =)
    // Format: HardwareType|HardwareName|SensorType|SensorName
    std::wstring valueStr = line.substr(eqPos + 1);
    Trim(valueStr);

    std::vector<std::wstring> parts = Split(valueStr, L'|');
    if (parts.size() != 4) {
        return false;
    }

    for (auto& part : parts) {
        Trim(part);
    }

    SensorMapping mapping;
    mapping.sensorId = sensorId;
    mapping.hardwareType = parts[0];
    mapping.hardwareName = parts[1];
    mapping.sensorType = parts[2];
    mapping.sensorName = parts[3];

    m_mappings.push_back(std::move(mapping));
    return true;
}

const SensorMapping* SensorMap::Lookup(uint32_t sensorId) const {
    for (const auto& mapping : m_mappings) {
        if (mapping.sensorId == sensorId) {
            return &mapping;
        }
    }
    return nullptr;
}

const SensorMapping* SensorMap::GetAt(size_t index) const {
    if (index >= m_mappings.size()) return nullptr;
    return &m_mappings[index];
}

void SensorMap::Clear() {
    m_mappings.clear();
}
