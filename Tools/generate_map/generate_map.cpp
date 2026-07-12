// generate_map -- native sensor-map generator (Phase 3, Plan B).
//
// Reuses LhmLibClient (the SAME CLR host + LhmBridge assembly the Rainmeter
// plugin loads) to enumerate every LHM sensor via Bridge.ListSensors(), then
// writes sensor_map.ini: HWiNFO-compatible numeric IDs (FNV-1a 32-bit over the
// UTF-8 of "HardwareType|HardwareName|SensorType|SensorName") mapped to those
// tuples. Because the scanner and the plugin share one enumeration path, the
// IDs are guaranteed to match what the plugin's GetValue looks up. No WMI,
// no pythonnet.
//
// Usage:
//   generate_map.exe [output_path]
//   (default: sensor_map.ini in the current directory)
//
// Enumerating the sensor LIST (names/types) usually needs no Administrator;
// live CPU-temperature VALUES require LHM's kernel driver (run elevated).
#include "LhmLibClient.h"

#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <windows.h>
#include <cwchar>

namespace {

struct SensorEntry {
    uint32_t id = 0;
    std::wstring hwType, hwName, sensorType, sensorName;
    std::wstring line;  // "hwType|hwName|sensorType|sensorName"
};

// FNV-1a 32-bit over the UTF-8 encoding of `s`. Matches the Python generator
// (combined = f"{hw}|{hw}|{st}|{sn}", hashed per UTF-8 byte) so IDs are stable
// across the two tools and across reboots (independent of runtime handles).
uint32_t Fnv1a32(const std::wstring& s) {
    uint32_t h = 0x811c9dc5u;
    const uint32_t prime = 0x01000193u;
    if (!s.empty()) {
        int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(),
                                     (int)s.size(), nullptr, 0, nullptr, nullptr);
        if (len > 0) {
            std::string utf8(len, '\0');
            WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(),
                               utf8.data(), len, nullptr, nullptr);
            for (unsigned char b : utf8) {
                h ^= b;
                h *= prime;
            }
            return h;
        }
        // Fallback: treat as ASCII byte-wise.
        for (wchar_t c : s) {
            h ^= (unsigned char)(c & 0xFF);
            h *= prime;
        }
    }
    return h;
}

// Encode a wide string to UTF-8.
std::string ToUtf8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(),
                                  nullptr, 0, nullptr, nullptr);
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(),
                       out.data(), len, nullptr, nullptr);
    return out;
}

std::vector<std::wstring> Split(const std::wstring& s, wchar_t delim) {
    std::vector<std::wstring> parts;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == delim) {
            parts.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return parts;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const wchar_t* outPath = (argc > 1) ? argv[1] : L"sensor_map.ini";

    wprintf(L"LHM Sensor Map Generator (native, Plan B)\n");
    wprintf(L"==========================================\n\n");

    LhmLibClient client;
    if (!client.Initialize()) {
        wprintf(L"FAILED: Initialize() returned false.\n");
        wprintf(L"  - Is LibreHardwareMonitorLib.dll at the expected path?\n");
        wprintf(L"  - Is LhmBridge.dll beside this executable?\n");
        wprintf(L"  - Set LHM_LIB_PATH to override the LHM library location.\n");
        return 1;
    }
    wprintf(L"Initialize OK (CLR + LhmBridge + LHM Computer open).\n\n");

    client.Update();
    Sleep(300);
    client.Update();
    Sleep(300);
    client.Update();
    std::wstring blob = client.ListSensors();
    client.Shutdown();

    if (blob.empty()) {
        wprintf(L"WARNING: no sensors enumerated. Is LHM detecting hardware?\n");
        wprintf(L"Some sensors require Administrator (kernel driver).\n");
        return 1;
    }

    // Parse newline-separated tuples.
    std::vector<SensorEntry> sensors;
    std::vector<uint32_t> seenIds;
    size_t start = 0;
    while (true) {
        size_t nl = blob.find(L'\n', start);
        std::wstring line = (nl == std::wstring::npos)
            ? blob.substr(start)
            : blob.substr(start, nl - start);
        if (!line.empty()) {
            auto parts = Split(line, L'|');
            if (parts.size() == 4) {
                SensorEntry e;
                e.hwType = parts[0];
                e.hwName = parts[1];
                e.sensorType = parts[2];
                e.sensorName = parts[3];
                e.line = line;
                e.id = Fnv1a32(line);
                bool dup = false;
                for (uint32_t id : seenIds) {
                    if (id == e.id) { dup = true; break; }
                }
                if (dup) {
                    wprintf(L"WARNING: hash collision for ID %u: %s\n",
                            e.id, line.c_str());
                } else {
                    seenIds.push_back(e.id);
                    sensors.push_back(std::move(e));
                }
            } else {
                wprintf(L"WARNING: malformed line (%zu fields): %s\n",
                        parts.size(), line.c_str());
            }
        }
        if (nl == std::wstring::npos) break;
        start = nl + 1;
    }

    if (sensors.empty()) {
        wprintf(L"WARNING: no valid sensors parsed.\n");
        return 1;
    }

    // Sort: hwType, sensorType, sensorName (case-insensitive) for readability.
    std::sort(sensors.begin(), sensors.end(),
              [](const SensorEntry& a, const SensorEntry& b) {
        int c = _wcsicmp(a.hwType.c_str(), b.hwType.c_str());
        if (c != 0) return c < 0;
        c = _wcsicmp(a.sensorType.c_str(), b.sensorType.c_str());
        if (c != 0) return c < 0;
        return _wcsicmp(a.sensorName.c_str(), b.sensorName.c_str()) < 0;
    });

    // Build the INI text (UTF-8, LF).
    std::string out;
    out.append("; LHM Sensor Map for Rainmeter HWiNFO Adapter\n");
    {
        SYSTEMTIME st; GetLocalTime(&st);
        char ts[64];
        snprintf(ts, sizeof(ts), "%04d-%02d-%02d %02d:%02d:%02d",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        out.append("; Generated: ").append(ts).append("\n");
    }
    out.append("; Total sensors: ").append(std::to_string(sensors.size())).append("\n");
    out.append(";\n");
    out.append("; Format:\n");
    out.append(";   <HWiNFOSensorId> = <HardwareType>|<HardwareName>|<SensorType>|<SensorName>\n");
    out.append(";\n");
    out.append("; Copy this file to:\n");
    out.append(";   %APPDATA%\\Rainmeter\\Plugins\\LHMAdapter\\sensor_map.ini\n");
    out.append(";\n");
    out.append("[Sensors]\n");

    std::wstring lastHw;
    for (const auto& e : sensors) {
        if (_wcsicmp(e.hwType.c_str(), lastHw.c_str()) != 0) {
            lastHw = e.hwType;
            out.append("\n; --- ").append(ToUtf8(e.hwType)).append(" ---\n");
        }
        char idbuf[16];
        snprintf(idbuf, sizeof(idbuf), "%u = ", e.id);
        out.append(idbuf).append(ToUtf8(e.line)).append("\n");
    }

    HANDLE hFile = CreateFileW(outPath, GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        wprintf(L"ERROR: cannot write %s\n", outPath);
        return 1;
    }
    DWORD written = 0;
    WriteFile(hFile, out.data(), (DWORD)out.size(), &written, nullptr);
    CloseHandle(hFile);

    wprintf(L"Found %zu sensors.\n\n", sensors.size());
    wprintf(L"Sensor List:\n");
    wprintf(L"------------\n");
    for (const auto& e : sensors) {
        wprintf(L"  [%s] %s - %s: %s (ID: %u)\n",
                e.hwType.c_str(), e.hwName.c_str(),
                e.sensorType.c_str(), e.sensorName.c_str(), e.id);
    }
    wprintf(L"\nSensor map written to: %s\n", outPath);
    wprintf(L"\nNext steps:\n");
    wprintf(L"  1. Review the generated sensor_map.ini\n");
    wprintf(L"  2. .\\install.ps1   (copies HWiNFO.dll + LhmBridge.dll + sensor_map.ini)\n");
    wprintf(L"  3. Load your HWiNFO skin in Rainmeter (run as Admin for CPU temp).\n");
    return 0;
}