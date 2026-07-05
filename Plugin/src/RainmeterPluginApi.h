#pragma once

// Rainmeter Plugin API declarations.
// Based on: https://github.com/rainmeter/rainmeter/tree/master/Plugins/Api
//
// Rainmeter expects these exports from a plugin DLL:
//   Initialize(HMODULE, UINT, const wchar_t*, const wchar_t*, const wchar_t*) -> UINT
//   Update(UINT) -> double
//   Reload(UINT, const wchar_t*, const wchar_t*, const wchar_t*) -> void
//   GetString(UINT, int) -> const wchar_t*
//   Finalize(HMODULE, UINT) -> void
//
// All functions use __stdcall calling convention on 32-bit (ignored on x64).

#ifndef RAINMETER_PLUGIN_API_H
#define RAINMETER_PLUGIN_API_H

#ifndef _WIN32
    #error "This plugin targets Windows only (Rainmeter runs on Windows)."
#endif

// TODO: Verify calling convention on actual Windows build.
// __stdcall is the default for x64, so the macro is a no-op there.
#ifdef _WIN64
    #define RMAPI
#else
    #define RMAPI __stdcall
#endif

// Export macro for DLL functions
#ifdef RAINMETER_PLUGIN_EXPORTS
    #define RM_EXPORT extern "C" __declspec(dllexport)
#else
    #define RM_EXPORT extern "C" __declspec(dllimport)
#endif

#endif // RAINMETER_PLUGIN_API_H
