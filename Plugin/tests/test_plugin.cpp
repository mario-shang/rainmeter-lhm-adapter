// test_plugin -- drives the HWiNFO.dll Rainmeter plugin through the MODERN
// Rainmeter plugin API (Initialize(void** data, void* rm) + Rm* accessors) to
// verify the thin plugin path: Initialize/Update/Finalize read values from
// the resident LHM host shared memory (run lhm_host.exe first; see LhmShared.h).
//
// Because Rainmeter is not present, this EXE exports its own RmReadString stub
// (the plugin resolves it via GetModuleHandle(NULL) after Rainmeter.dll). The
// stub reads the probe's options from a temp skin .ini with GetPrivateProfileString,
// exactly mirroring what Rainmeter's RmReadString returns from the real skin.
//
// Run from the repo root: .\Plugin\build\bin\Release\test_plugin.exe
// Non-admin: CPU load, GPU temp/load, memory, fan return live values; CPU
// temperature returns 0 (needs the LHM kernel driver = Administrator).

#include <windows.h>
#include <cstdio>
#include <string>

typedef void   (*InitializeFn)(void** data, void* rm);
typedef double (*UpdateFn)(void* data);
typedef void   (*FinalizeFn)(void* data);

// Per-probe context handed to the plugin as `rm`. RmReadString reads from this.
struct MeasureStub {
    const wchar_t* section;
    const wchar_t* iniFile;
};

// RmReadString stub exported for the plugin. Uses a static buffer (single
// threaded); the plugin copies/parses each result before the next call.
extern "C" __declspec(dllexport)
const wchar_t* RmReadString(void* rm, const wchar_t* option,
                           const wchar_t* defaultValue, int formula) {
    (void)formula;
    static wchar_t buf[4096];
    auto* ms = static_cast<MeasureStub*>(rm);
    const wchar_t* def = defaultValue ? defaultValue : L"";
    buf[0] = L'\0';
    if (!ms || !ms->section || !ms->iniFile) return def;
    GetPrivateProfileStringW(ms->section, option, def, buf, 4096, ms->iniFile);
    return buf;
}

struct Probe { const wchar_t* sec; const wchar_t* label; const wchar_t* id; };

int wmain() {
    wchar_t mapPath[MAX_PATH] = {0};
    GetFullPathNameW(L"sensor_map.ini", MAX_PATH, mapPath, nullptr);
    if (GetFileAttributesW(mapPath) == INVALID_FILE_ATTRIBUTES) {
        wprintf(L"sensor_map.ini not found at %ls -- run generate_map.exe first\n", mapPath);
        return 1;
    }

    wchar_t skinPath[MAX_PATH] = {0};
    GetTempPathW(MAX_PATH, skinPath);
    wcscat_s(skinPath, MAX_PATH, L"lhm_test_plugin_skin.ini");

    Probe probes[] = {
        { L"MeasureCPUTemp", L"CPU Package Temp", L"1694799112" },
        { L"MeasureCPULoad",  L"CPU Total Load",   L"2568087404" },
        { L"MeasureGPUTemp",  L"GPU Core Temp",    L"308864908"  },
        { L"MeasureGPULoad",  L"GPU Core Load",     L"2054454728" },
        { L"MeasureFan",      L"GPU Fan",           L"2813891260" },
    };
    const int N = sizeof(probes) / sizeof(probes[0]);

    // UTF-16LE skin .ini with BOM so GetPrivateProfileStringW parses it.
    std::wstring b = L"\uFEFF[Rainmeter]\r\nUpdate=1000\r\n\r\n";
    for (int i = 0; i < N; ++i) {
        b += L"["; b += probes[i].sec; b += L"]\r\nMeasure=Plugin\r\nPlugin=HWiNFO.dll\r\nHWiNFOSensorId=";
        b += probes[i].id; b += L"\r\nLHMAdapterConfig="; b += mapPath; b += L"\r\n\r\n";
    }
    {
        HANDLE h = CreateFileW(skinPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) { wprintf(L"cannot write %ls\n", skinPath); return 1; }
        DWORD wr; WriteFile(h, b.data(), (DWORD)(b.size() * sizeof(wchar_t)), &wr, nullptr); CloseHandle(h);
    }

    HMODULE plug = LoadLibraryW(L"Plugin\\build\\bin\\Release\\HWiNFO.dll");
    if (!plug) { wprintf(L"LoadLibrary HWiNFO.dll failed: %lu\n", GetLastError()); return 1; }
    auto pInit   = (InitializeFn)GetProcAddress(plug, "Initialize");
    auto pUpdate = (UpdateFn)GetProcAddress(plug, "Update");
    auto pFinal  = (FinalizeFn)GetProcAddress(plug, "Finalize");
    if (!pInit || !pUpdate || !pFinal) { wprintf(L"missing plugin exports\n"); return 1; }

    wprintf(L"HWiNFO.dll loaded (Initialize/Update/Finalize OK).\n");
    wprintf(L"Initializing %d measures (thin client; reads LHM host shared memory)...\n\n", N);

    void* data[8] = {0};
    for (int i = 0; i < N; ++i) {
        MeasureStub stub{ probes[i].sec, skinPath };
        pInit(&data[i], &stub);
    }
    Sleep(600);  // let LHM do an initial hardware refresh

    bool anyLive = false;
    for (int i = 0; i < N; ++i) {
        if (!data[i]) { wprintf(L"  %-18ls: Initialize FAILED\n", probes[i].label); continue; }
        double v = pUpdate(data[i]);
        wprintf(L"  %-18ls: %.2f\n", probes[i].label, v);
        if (v != 0.0) anyLive = true;
    }
    for (int i = 0; i < N; ++i) { if (data[i]) pFinal(data[i]); }

    wprintf(L"\n%s\n", anyLive ? L"PASS: at least one sensor returned a live value." : L"FAIL: all values zero.");
    DeleteFileW(skinPath);
    FreeLibrary(plug);
    return anyLive ? 0 : 2;
}