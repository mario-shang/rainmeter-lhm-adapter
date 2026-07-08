// lhm_list -- enumerate the sensors published by the resident LHM host via
// shared memory (LhmShared.h). No CLR, no LhmBridge, no LibreHardwareMonitor --
// it just opens Local\LHMAdapter_Sensors read-only and prints a live snapshot.
// This is the "HWiNFO sensor list" view: the ids / names / units / values a
// skin or user picks from. Run lhm_host.exe first.
//
// Usage: lhm_list.exe
#include "LhmShared.h"

#include <windows.h>
#include <cstdio>
#include <cstdint>

int wmain() {
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, lhm::kShmName);
    if (!hMap) {
        fwprintf(stderr, L"host not running (cannot open %ls).\nRun lhm_host.exe first.\n",
                 lhm::kShmName);
        return 1;
    }
    auto* hdr = static_cast<const lhm::ShmHeader*>(
        MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0));
    if (!hdr) {
        fwprintf(stderr, L"MapViewOfFile failed (%lu).\n", GetLastError());
        CloseHandle(hMap);
        return 1;
    }
    if (hdr->magic != lhm::kShmMagic || hdr->version != lhm::kShmVersion) {
        fwprintf(stderr, L"protocol mismatch (magic=%u version=%u).\n",
                 hdr->magic, hdr->version);
        UnmapViewOfFile(hdr);
        CloseHandle(hMap);
        return 1;
    }

    static lhm::ShmSensor snap[lhm::kShmCapacity];
    uint32_t count = 0;
    if (!lhm::SnapshotAll(hdr, snap, lhm::kShmCapacity, &count)) {
        fwprintf(stderr, L"could not take a consistent snapshot (host mid-update?).\n");
        UnmapViewOfFile(hdr);
        CloseHandle(hMap);
        return 1;
    }

    wprintf(L"LHM host: pid=%-6llu  sensors=%-3u  refresh=%llums  updated %llums ago\n",
            (unsigned long long)hdr->pid, count,
            (unsigned long long)hdr->refreshMs,
            (unsigned long long)(GetTickCount64() - hdr->lastUpdateTick));
    wprintf(L"%-12s %-12s %-30s %-8s %12s\n",
            L"ID", L"HwType", L"Sensor", L"Unit", L"Value");
    wprintf(L"------------ ------------ ------------------------------ -------- ----------\n");
    for (uint32_t i = 0; i < count; ++i) {
        const lhm::ShmSensor& s = snap[i];
        const wchar_t* unit = lhm::UnitSuffix((lhm::SensorUnit)s.unit);
        wprintf(L"%-12u %-12.12ls %-30.30ls %-8ls %12.2f\n",
                s.sensorId, s.hardwareType, s.sensorName, unit, s.value);
    }
    wprintf(L"\n%u sensors. Use these IDs as HWiNFOSensorId= in Rainmeter skins.\n", count);

    UnmapViewOfFile(hdr);
    CloseHandle(hMap);
    return 0;
}