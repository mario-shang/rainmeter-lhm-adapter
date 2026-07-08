// LhmShared.h -- shared-memory protocol between the out-of-process LHM host
// (LhmHost.exe) and its native clients (the thin HWiNFO.dll plugin, lhm_list).
//
// The host is the SOLE writer. It publishes a fixed table of sensor records,
// each carrying its HWiNFO numeric id, the LHM 4-tuple (for enumeration /
// display), a unit, and the live value. Readers take a consistent snapshot with
// a seqlock. This is the "sensor list" an HWiNFO skin or tool enumerates, plus
// the value path the plugin looks up by HWiNFOSensorId.
//
// Target: x64 (strong store ordering; the Interlocked op on `sequence` is a
// full barrier and MSVC volatile loads are acquire under /volatile:ms).
#pragma once
#ifndef LHM_SHARED_H
#define LHM_SHARED_H

#include <cstdint>
#include <cstddef>
#include <windows.h>

namespace lhm {

inline constexpr const wchar_t* kShmName    = L"Local\\LHMAdapter_Sensors";
inline constexpr uint32_t       kShmMagic    = 0x4C484D41u;  // 'LHMA'
inline constexpr uint32_t       kShmVersion  = 2u;           // v2: full sensor table
inline constexpr uint32_t       kShmCapacity = 256u;         // max sensors

enum SensorUnit : uint32_t {
    UnitRaw = 0, UnitCelsius, UnitPercent, UnitRPM, UnitWatt,
    UnitMHz, UnitVolt, UnitMB, UnitKBs, UnitFlag
};

inline SensorUnit UnitFromType(const wchar_t* t) {
    if (!t || !*t) return UnitRaw;
    if (_wcsicmp(t, L"Temperature") == 0) return UnitCelsius;
    if (_wcsicmp(t, L"Load")       == 0) return UnitPercent;
    if (_wcsicmp(t, L"Fan")        == 0) return UnitRPM;
    if (_wcsicmp(t, L"Power")      == 0) return UnitWatt;
    if (_wcsicmp(t, L"Clock")      == 0) return UnitMHz;
    if (_wcsicmp(t, L"Voltage")    == 0) return UnitVolt;
    if (_wcsicmp(t, L"SmallData") == 0 || _wcsicmp(t, L"Data") == 0) return UnitMB;
    if (_wcsicmp(t, L"Throughput") == 0) return UnitKBs;
    if (_wcsicmp(t, L"Control")    == 0) return UnitFlag;
    return UnitRaw;
}
inline const wchar_t* UnitSuffix(SensorUnit u) {
    switch (u) {
        case UnitCelsius: return L"\u00B0C";   // degree-C
        case UnitPercent: return L"%";
        case UnitRPM:     return L"RPM";
        case UnitWatt:    return L"W";
        case UnitMHz:     return L"MHz";
        case UnitVolt:    return L"V";
        case UnitMB:      return L"MB";
        case UnitKBs:     return L"KB/s";
        case UnitFlag:     return L"%";
        default:           return L"";
    }
}

#pragma pack(push, 8)
struct ShmHeader {
    uint32_t magic;            // kShmMagic
    uint32_t version;          // kShmVersion
    uint32_t capacity;         // array slots (kShmCapacity)
    uint32_t count;            // valid entries (<= capacity)
    uint64_t sequence;         // seqlock: even = stable, odd = writer mid-update
    uint64_t refreshMs;        // host refresh interval (info)
    uint64_t lastUpdateTick;   // GetTickCount64() at last refresh (stale watchdog)
    uint64_t pid;              // host process id (diagnostics)
};

struct ShmSensor {
    uint32_t sensorId;         // HWiNFO numeric id (FNV-1a of the 4-tuple)
    uint32_t unit;             // SensorUnit
    double   value;            // latest reading
    wchar_t  hardwareType[32];
    wchar_t  hardwareName[64];
    wchar_t  sensorType[32];
    wchar_t  sensorName[64];
};
#pragma pack(pop)

inline constexpr size_t ShmBytes(uint32_t capacity = kShmCapacity) {
    return sizeof(ShmHeader) + (size_t)capacity * sizeof(ShmSensor);
}

inline ShmSensor* Sensors(ShmHeader* h) {
    return reinterpret_cast<ShmSensor*>(reinterpret_cast<char*>(h) + sizeof(ShmHeader));
}
inline const ShmSensor* Sensors(const ShmHeader* h) {
    return reinterpret_cast<const ShmSensor*>(
        reinterpret_cast<const char*>(h) + sizeof(ShmHeader));
}

inline uint64_t LoadSeq(const ShmHeader* h) {
    return *reinterpret_cast<volatile const uint64_t*>(&h->sequence);
}

// ---- Writer (host): the ONLY writer. ----
inline void WriterBegin(ShmHeader* h) {
    _InterlockedIncrement64(reinterpret_cast<volatile LONG64*>(&h->sequence));  // -> odd
    _ReadWriteBarrier();
}
inline void WriterEnd(ShmHeader* h) {
    _ReadWriteBarrier();
    _InterlockedIncrement64(reinterpret_cast<volatile LONG64*>(&h->sequence));  // -> even
}

// ---- Readers ----

// Value only (plugin hot path): a consistent snapshot of one sensor's value.
inline bool ReadValue(const ShmHeader* h, uint32_t sensorId, double* out,
                       int maxRetries = 8) {
    if (!h || h->magic != kShmMagic || h->version != kShmVersion) return false;
    const ShmSensor* s = Sensors(h);
    for (int retry = 0; retry <= maxRetries; ++retry) {
        uint64_t s1 = LoadSeq(h);
        if (s1 & 1ull) continue;
        _ReadWriteBarrier();
        uint32_t count = h->count;
        double v = 0.0; bool found = false;
        for (uint32_t i = 0; i < count && i < h->capacity; ++i) {
            if (s[i].sensorId == sensorId) { v = s[i].value; found = true; break; }
        }
        _ReadWriteBarrier();
        if (s1 == LoadSeq(h) && found) { *out = v; return true; }
    }
    return false;
}

// Full record copy (tools / enumeration): a consistent snapshot of one sensor.
inline bool ReadSensor(const ShmHeader* h, uint32_t sensorId, ShmSensor* out,
                        int maxRetries = 8) {
    if (!h || h->magic != kShmMagic || h->version != kShmVersion) return false;
    const ShmSensor* s = Sensors(h);
    for (int retry = 0; retry <= maxRetries; ++retry) {
        uint64_t s1 = LoadSeq(h);
        if (s1 & 1ull) continue;
        _ReadWriteBarrier();
        uint32_t count = h->count;
        bool found = false;
        for (uint32_t i = 0; i < count && i < h->capacity; ++i) {
            if (s[i].sensorId == sensorId) { *out = s[i]; found = true; break; }
        }
        _ReadWriteBarrier();
        if (s1 == LoadSeq(h) && found) return true;
    }
    return false;
}

// Whole-table snapshot (enumeration tools): copies up to `cap` records into
// `out` and the live count into *outCount. Returns true on a consistent read.
inline bool SnapshotAll(const ShmHeader* h, ShmSensor* out, uint32_t cap,
                         uint32_t* outCount, int maxRetries = 8) {
    if (!h || h->magic != kShmMagic || h->version != kShmVersion) return false;
    const ShmSensor* s = Sensors(h);
    for (int retry = 0; retry <= maxRetries; ++retry) {
        uint64_t s1 = LoadSeq(h);
        if (s1 & 1ull) continue;
        _ReadWriteBarrier();
        uint32_t count = h->count;
        if (count > h->capacity) count = h->capacity;
        uint32_t n = (count < cap) ? count : cap;
        for (uint32_t i = 0; i < n; ++i) out[i] = s[i];
        _ReadWriteBarrier();
        if (s1 == LoadSeq(h)) { if (outCount) *outCount = count; return true; }
    }
    return false;
}

}  // namespace lhm

#endif  // LHM_SHARED_H