// Rainmeter Plugin API declarations -- modern API (Rainmeter 3.0+ / 4.x).
//
// Rainmeter calls each plugin entry with a per-measure opaque handle `rm`
// (used to read measure options through the Rm* accessors that Rainmeter
// exports) and a `void** data` / `void* data` slot the plugin owns:
//   - Initialize stores its per-measure state in *data;
//   - Rainmeter hands that pointer back to Update/Reload/GetString/Finalize.
//
// There is NO numeric measure id and NO direct iniFile/section pointer: those
// belonged to the removed legacy API, and reading them with the old 5-arg
// Initialize signature against a modern Rainmeter yields garbage pointers
// (the crash root cause found in Phase 3B). Options are read with RmReadString.
//
// The Rm* accessors and RmLog are exported by Rainmeter.dll (and, for the
// standalone test harness, RmReadString by the host EXE). They are resolved at
// runtime with GetProcAddress so the plugin links no Rainmeter import library.
#pragma once
#ifndef RAINMETER_PLUGIN_API_H
#define RAINMETER_PLUGIN_API_H
#ifndef _WIN32
#error "This plugin targets Windows only (Rainmeter runs on Windows)."
#endif

#include <windows.h>

#define RM_EXPORT extern "C" __declspec(dllexport)

// Modern Rainmeter plugin entry points (defined in Plugin.cpp):
//   RM_EXPORT void            Initialize(void** data, void* rm);
//   RM_EXPORT void            Reload(void* data, void* rm, double* maxValue);
//   RM_EXPORT double          Update(void* data);
//   RM_EXPORT const wchar_t*  GetString(void* data, int flags);
//   RM_EXPORT void            Finalize(void* data);

// Rm* accessor exported by Rainmeter, resolved at runtime. `formula` is the
// 4th argument of RmReadString in Rainmeter's ABI; pass 0 (FALSE) to read the
// raw option string. The returned pointer is only valid until the next Rm*
// call, so callers must copy/parse it immediately.
typedef const wchar_t* (*PFN_RmReadString)(void* rm,
                                           const wchar_t* option,
                                           const wchar_t* defaultValue,
                                           int formula);

// Log levels accepted by RmLog / LSLog (Rainmeter's LOG_ERROR..LOG_DEBUG).
enum RmLogLevel {
    RMLOG_ERROR   = 1,
    RMLOG_WARNING = 2,
    RMLOG_NOTICE  = 3,
    RMLOG_DEBUG   = 4
};

// RmLog (modern, Rainmeter 3.0+): void RmLog(void* rm, int level, const wchar_t*).
// Resolved from Rainmeter.dll at runtime so the plugin links no Rainmeter lib.
typedef void (*PFN_RmLog)(void* rm, int level, const wchar_t* message);

// LSLog (legacy/deprecated): void LSLog(int level, const wchar_t*). Older
// Rainmeter builds exported only this 2-arg form; resolved as a fallback so log
// hints still reach Rainmeter.log there. Modern Rainmeter never reaches it.
typedef void (*PFN_LSLog)(int level, const wchar_t* message);

#endif // RAINMETER_PLUGIN_API_H