// LhmShared.h -- shared-memory protocol between the out-of-process LHM host
// (LhmHost.exe) and the thin Rainmeter plugin (HWiNFO.dll).
//
// One writer (the host) refreshes a fixed table of {sensorId, value} entries;
// many readers (plugin instances) take a consistent snapshot with a seqlock.
// The plugin therefore links no CLR / no LHM and never hosts .NET in Rainmeter.
//
// Target: x64. Relies on strong store ordering; the Interlocked op on
// `sequence` is a full barrier and MSVC volatile loads are acquire
// (/volatile:ms). Not safe on weakly-ordered ISAs without added fences.
#pragma once
#ifndef LHM_SHARED_H
#define LHM_SHARED_H

#include <cstdint>
#include <cstddef>
#include <windows.h>

namespace lhm {

inline constexpr const wchar_t* kShmName    = L"Local\\LHMAdapter_Sensors";
inline constexpr uint32_t       kShmMagic    = 0x4C484D41u;  // 'LHMA'
inline constexpr uint32_t       kShmVersion  = 1u;
inline constexpr uint32_t       kShmCapacity = 256u;        // max sensors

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

struct ShmEntry {
    uint32_t sensorId;
    uint32_t flags;            // reserved (0)
    double   value;             // latest reading
};
#pragma pack(pop)

inline constexpr size_t ShmBytes(uint32_t capacity = kShmCapacity) {
    return sizeof(ShmHeader) + (size_t)capacity * sizeof(ShmEntry);
}

inline ShmEntry* Entries(ShmHeader* h) {
    return reinterpret_cast<ShmEntry*>(reinterpret_cast<char*>(h) + sizeof(ShmHeader));
}
inline const ShmEntry* Entries(const ShmHeader* h) {
    return reinterpret_cast<const ShmEntry*>(
        reinterpret_cast<const char*>(h) + sizeof(ShmHeader));
}

inline uint64_t LoadSeq(const ShmHeader* h) {
    return *reinterpret_cast<volatile const uint64_t*>(&h->sequence);
}

// ---- Writer (host): the ONLY writer. x64: InterlockedIncrement64 is a full
// barrier; plain stores between the two increments stay ordered. ----
inline void WriterBegin(ShmHeader* h) {
    _InterlockedIncrement64(reinterpret_cast<volatile LONG64*>(&h->sequence));  // -> odd
    _ReadWriteBarrier();
}
inline void WriterEnd(ShmHeader* h) {
    _ReadWriteBarrier();
    _InterlockedIncrement64(reinterpret_cast<volatile LONG64*>(&h->sequence));  // -> even
}

// ---- Reader (plugin): a consistent snapshot of the entry for `sensorId`.
// Returns true and sets *out on success; false if not found or a concurrent
// write raced (caller may retry by calling again). ----
inline bool ReadSensor(const ShmHeader* h, uint32_t sensorId, double* out,
                        int maxRetries = 8) {
    if (!h || h->magic != kShmMagic || h->version != kShmVersion) return false;
    const ShmEntry* e = Entries(h);
    for (int retry = 0; retry <= maxRetries; ++retry) {
        uint64_t s1 = LoadSeq(h);
        if (s1 & 1ull) continue;              // writer mid-update
        _ReadWriteBarrier();
        uint32_t count = h->count;
        double v = 0.0; bool found = false;
        for (uint32_t i = 0; i < count && i < h->capacity; ++i) {
            if (e[i].sensorId == sensorId) { v = e[i].value; found = true; break; }
        }
        _ReadWriteBarrier();
        if (s1 == LoadSeq(h) && found) { *out = v; return true; }
    }
    return false;
}

}  // namespace lhm

#endif  // LHM_SHARED_H