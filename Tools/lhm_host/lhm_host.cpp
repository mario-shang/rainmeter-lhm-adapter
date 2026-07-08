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