// lhm_host -- resident out-of-process LHM host for the Rainmeter HWiNFO adapter.
//
// Boots the .NET CLR + LibreHardwareMonitor by reusing LhmLibClient (the SAME
// host generate_map uses), loads sensor_map.ini, and on a timer queries every
// mapped sensor. It publishes the FULL sensor table -- HWiNFO numeric id, the
// LHM 4-tuple, unit, and live value -- into a shared-memory region (LhmShared.h)
// that the thin HWiNFO.dll plugin and any native client (lhm_list) read. This is
// the "sensor list" an HWiNFO skin enumerates, plus the value path it looks up.
//
// Usage:
//   lhm_host.exe [sensor_map.ini] [-refresh <ms>]
//   (default map: ./sensor_map.ini; default refresh: 1000 ms)
//
// Run elevated for CPU core temperature/clocks. Ctrl-C stops it cleanly.
#include "LhmShared.h"
#include "LhmLibClient.h"
#include "SensorMap.h"

#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>
#include <cmath>

namespace {

struct MappedSensor {
    uint32_t sensorId = 0;
    const SensorMapping* mapping = nullptr;  // owned by SensorMap for the run
};

struct Args {
    std::wstring mapPath = L"sensor_map.ini";
    uint32_t refreshMs = 1000;
};

Args ParseArgs(int argc, wchar_t** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        std::wstring s = argv[i];
        if ((s == L"-refresh" || s == L"--refresh") && i + 1 < argc) {
            uint32_t r = 0;
            for (wchar_t c : std::wstring(argv[++i]))
                if (c >= L'0' && c <= L'9') r = r * 10u + (uint32_t)(c - L'0');
            if (r > 0) a.refreshMs = r;
        } else if (s.size() > 0 && s[0] != L'-') {
            a.mapPath = s;
        }
    }
    return a;
}

volatile LONG g_stop = 0;
BOOL WINAPI OnCtrl(DWORD type) {
    (void)type;
    InterlockedExchange(&g_stop, 1);
    return TRUE;
}

void CopyWStr(wchar_t* dst, size_t cap, const std::wstring& src) {
    if (cap == 0) return;
    if (src.empty()) { dst[0] = 0; return; }
    wcsncpy_s(dst, cap, src.c_str(), _TRUNCATE);
}

// ---- HWiNFO VSB registry writer ----
// HWiNFO Sidebar Gadget output publishes sensors to HKCU\SOFTWARE\HWiNFO64\VSB
// as REG_SZ values Sensor<N>/Label<N>/Value<N>/ValueRaw<N>. Registry-based skins
// (SilverAzazel Gadgets) read these via Rainmeter Measure=Registry and enumerate
// them with `reg query` (Gadgets Settings.lua parses that dump). Mirroring the
// layout makes those skins see us as HWiNFO with no skin changes; the user maps
// our indices in HWiNFO.inc just as they would for real HWiNFO.
const wchar_t* kVsbSubKey = L"SOFTWARE\\HWiNFO64\\VSB";
HKEY g_vsb = nullptr;

bool VsbOpen() {
    if (g_vsb) return true;
    // Open or create the key without deleting it first. If another process
    // (e.g. Rainmeter's Measure=Registry) holds an open handle, RegDeleteKeyW
    // would mark the key for deletion and the subsequent RegCreateKeyExW would
    // fail with ERROR_ACCESS_DENIED -- leaving g_vsb NULL and all VSB writes
    // silently skipped. Instead we just open/create and overwrite values; any
    // stale entries beyond the current sensor count are harmless (skins read
    // only the indices they are configured for).
    DWORD disp = 0;
    LSTATUS rc = RegCreateKeyExW(HKEY_CURRENT_USER, kVsbSubKey, 0, nullptr, 0,
                                 KEY_SET_VALUE, nullptr, &g_vsb, &disp);
    return rc == ERROR_SUCCESS;
}

static void VsbSetStr(const wchar_t* name, const std::wstring& s) {
    if (!g_vsb) return;
    RegSetValueExW(g_vsb, name, 0, REG_SZ, (const BYTE*)s.c_str(),
                   (DWORD)((s.size() + 1) * sizeof(wchar_t)));
}

// Create all four values once, grouped per sensor, so `reg query` lists them
// consecutively (the Gadgets parser expects Sensor,Label,Value,ValueRaw adjacent).
void VsbWriteEntry(uint32_t n, const std::wstring& sensor, const std::wstring& label) {
    std::wstring b;
    b  = L"Sensor";   b += std::to_wstring(n); VsbSetStr(b.c_str(), sensor);
    b  = L"Label";    b += std::to_wstring(n); VsbSetStr(b.c_str(), label);
    b  = L"Value";    b += std::to_wstring(n); VsbSetStr(b.c_str(), L"0");
    b  = L"ValueRaw"; b += std::to_wstring(n); VsbSetStr(b.c_str(), L"0");
}

// Refresh only the live values; Sensor/Label keep their slot and order.
void VsbUpdateValue(uint32_t n, const std::wstring& value, const std::wstring& valueRaw) {
    std::wstring b;
    b  = L"Value";    b += std::to_wstring(n); VsbSetStr(b.c_str(), value);
    b  = L"ValueRaw"; b += std::to_wstring(n); VsbSetStr(b.c_str(), valueRaw);
}

std::wstring FormatRaw(double v) {
    wchar_t buf[32];
    if (std::isfinite(v) && v == std::floor(v)) swprintf_s(buf, 32, L"%.0f", v);
    else                                        swprintf_s(buf, 32, L"%.2f", v);
    return buf;
}

std::wstring FormatValue(double v, lhm::SensorUnit u) {
    return FormatRaw(v) + L" " + std::wstring(lhm::UnitSuffix(u));
}

std::wstring HardwareClass(const std::wstring& ht) {
    if (ht.rfind(L"Gpu", 0) == 0)  return L"GPU";
    if (ht == L"Cpu")              return L"CPU";
    if (ht == L"Memory")           return L"RAM";
    if (ht == L"Network")          return L"Network";
    if (ht == L"Motherboard")      return L"Motherboard";
    if (ht == L"Storage")          return L"Storage";
    return ht.empty() ? L"Sensor" : ht;
}

std::wstring FormatSensor(const SensorMapping& m) {
    // HWiNFO-like: "CPU [#0]: Intel Core i7-7700K: Temperature"
    return HardwareClass(m.hardwareType) + L" [#0]: " + m.hardwareName +
           L": " + m.sensorType;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    Args args = ParseArgs(argc, argv);
    wprintf(L"LHM Host (out-of-process)\n");
    wprintf(L"  map:     %ls\n", args.mapPath.c_str());
    wprintf(L"  refresh: %u ms\n", args.refreshMs);
    fflush(stdout);

    SensorMap map;
    if (!map.LoadFromFile(args.mapPath.c_str()) || map.Count() == 0) {
        fwprintf(stderr, L"ERROR: cannot load sensor_map.ini or it is empty: %ls\n",
                 args.mapPath.c_str());
        return 1;
    }
    wprintf(L"Loaded %zu sensor mappings.\n", map.Count());

    std::vector<MappedSensor> sensors;
    for (size_t i = 0; i < map.Count(); ++i) {
        const SensorMapping* m = map.GetAt(i);
        if (m) sensors.push_back({m->sensorId, m});
    }
    if (sensors.empty()) {
        fwprintf(stderr, L"ERROR: no sensors after parsing.\n");
        return 1;
    }
    if (sensors.size() > lhm::kShmCapacity) {
        wprintf(L"WARNING: %zu sensors exceed capacity %u; truncating.\n",
                sensors.size(), lhm::kShmCapacity);
        sensors.resize(lhm::kShmCapacity);
    }

    LhmLibClient client;
    wprintf(L"Initializing CLR + LibreHardwareMonitor...\n");
    fflush(stdout);
    if (!client.Initialize()) {
        fwprintf(stderr, L"ERROR: CLR/LHM initialization failed.\n");
        fwprintf(stderr, L"  Is LhmBridge.dll beside this exe and LibreHardwareMonitorLib.dll present?\n");
        return 1;
    }
    wprintf(L"LHM ready.\n");

    const size_t bytes = lhm::ShmBytes(lhm::kShmCapacity);
    HANDLE hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                     0, (DWORD)bytes, lhm::kShmName);
    DWORD mapErr = GetLastError();
    if (!hMap) {
        fwprintf(stderr, L"ERROR: CreateFileMapping failed (%lu).\n", mapErr);
        client.Shutdown();
        return 1;
    }
    if (mapErr == ERROR_ALREADY_EXISTS) {
        fwprintf(stderr, L"ERROR: %ls already exists -- another LHM host is running,\n", lhm::kShmName);
        fwprintf(stderr, L"       or Rainmeter holds a stale mapping. Stop other lhm_host / restart Rainmeter.\n");
        CloseHandle(hMap);
        client.Shutdown();
        return 1;
    }
    auto* hdr = static_cast<lhm::ShmHeader*>(
        MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, bytes));
    if (!hdr) {
        fwprintf(stderr, L"ERROR: MapViewOfFile failed (%lu).\n", GetLastError());
        CloseHandle(hMap);
        client.Shutdown();
        return 1;
    }

    // Immutable header + per-sensor metadata (set once; only values refresh).
    hdr->magic = lhm::kShmMagic;
    hdr->version = lhm::kShmVersion;
    hdr->capacity = lhm::kShmCapacity;
    hdr->count = (uint32_t)sensors.size();
    hdr->refreshMs = args.refreshMs;
    hdr->pid = (uint64_t)GetCurrentProcessId();
    hdr->sequence = 0;
    hdr->lastUpdateTick = GetTickCount64();
    lhm::ShmSensor* tbl = lhm::Sensors(hdr);
    for (size_t i = 0; i < sensors.size(); ++i) {
        const SensorMapping* m = sensors[i].mapping;
        lhm::ShmSensor& e = tbl[i];
        e.sensorId = m->sensorId;
        e.unit = (uint32_t)lhm::UnitFromType(m->sensorType.c_str());
        e.value = 0.0;
        CopyWStr(e.hardwareType, 32, m->hardwareType);
        CopyWStr(e.hardwareName, 64, m->hardwareName);
        CopyWStr(e.sensorType,  32, m->sensorType);
        CopyWStr(e.sensorName,  64, m->sensorName);
    }

    // Publish to the HWiNFO VSB registry so registry-based skins (e.g. Gadgets)
    // read us as HWiNFO. Values are refreshed each tick below.
    if (VsbOpen()) {
        for (size_t i = 0; i < sensors.size(); ++i) {
            const SensorMapping* m = sensors[i].mapping;
            VsbWriteEntry((uint32_t)i, FormatSensor(*m), m->sensorName);
        }
        wprintf(L"Publishing %zu sensors to HKCU\\SOFTWARE\\HWiNFO64\\VSB (HWiNFO VSB).\n",
                sensors.size());
    } else {
        fwprintf(stderr, L"WARNING: could not open VSB registry key (err=%ld).\n",
                 GetLastError());
    }
    SetConsoleCtrlHandler(OnCtrl, TRUE);
    wprintf(L"Hosting %u sensors (id + 4-tuple + unit + value) at %ls (Ctrl-C to stop).\n",
            hdr->count, lhm::kShmName);
    fflush(stdout);

    uint64_t refreshNo = 0;
    while (g_stop == 0) {
        lhm::WriterBegin(hdr);
        for (size_t i = 0; i < sensors.size(); ++i) {
            const SensorMapping* m = sensors[i].mapping;
            tbl[i].value = client.QuerySensorValue(
                m->hardwareType, m->hardwareName, m->sensorType, m->sensorName);
        }
        hdr->count = (uint32_t)sensors.size();
        hdr->lastUpdateTick = GetTickCount64();
        lhm::WriterEnd(hdr);

        // Refresh HWiNFO VSB registry values (outside the seqlock window).
        for (size_t i = 0; i < sensors.size(); ++i) {
            double v = tbl[i].value;
            VsbUpdateValue((uint32_t)i,
                           FormatValue(v, (lhm::SensorUnit)tbl[i].unit),
                           FormatRaw(v));
        }

        if ((++refreshNo % 5) == 0) {
            wprintf(L"refresh #%llu: %u sensors updated\n",
                    (unsigned long long)refreshNo, (uint32_t)sensors.size());
            fflush(stdout);
        }
        Sleep(args.refreshMs);
    }

    UnmapViewOfFile(hdr);
    CloseHandle(hMap);
    client.Shutdown();
    wprintf(L"Stopped.\n");
    return 0;
}
