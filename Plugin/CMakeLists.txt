# Rainmeter LHM Adapter Plugin
#
# Phase 2: the plugin hosts the .NET Framework CLR and drives
# LibreHardwareMonitorLib.dll through the managed LhmBridge assembly. No WMI.
#
# Build requirements:
#   Windows SDK (for COM headers + csc)
#   CMake 3.15+
#   Visual Studio 2019+ with "Desktop development with C++"
#   .NET Framework 4.x (csc.exe -- ships with Windows)
#   LibreHardwareMonitorLib.dll at LHM_LIB_DLL (default install path)
#
# Quick build:
#   .\build.ps1
#
# Manual build (MSVC):
#   "x64 Native Tools Command Prompt for VS 2022"
#   cd Plugin && mkdir build && cd build
#   cmake .. -G "Visual Studio 17 2022" -A x64
#   cmake --build . --config Release
#
# Output: Plugin/build/bin/Release/HWiNFO.dll (+ LhmBridge.dll beside it)

cmake_minimum_required(VERSION 3.15)
project(LHMAdapter VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- Locate the C# compiler and LHM library -------------------------------
# csc.exe: prefer an explicit CSC cache variable, else fall back to the
# .NET Framework compiler that ships with Windows.
if(NOT DEFINED CSC)
    set(CSC "C:/Windows/Microsoft.NET/Framework64/v4.0.30319/csc.exe"
        CACHE FILEPATH "Path to csc.exe (C# compiler)")
endif()
if(NOT EXISTS "${CSC}")
    set(CSC_FALLBACK "C:/Windows/Microsoft.NET/Framework/v4.0.30319/csc.exe")
    if(EXISTS "${CSC_FALLBACK}")
        set(CSC "${CSC_FALLBACK}")
    else()
        message(FATAL_ERROR "csc.exe not found. Set -DCSC=<path>.")
    endif()
endif()

# Path to LibreHardwareMonitorLib.dll -- needed at build time (csc reference)
# and at runtime (the bridge loads it). Override with -DLHM_LIB_DLL=<path> or
# the LHM_LIB_PATH environment variable at runtime.
if(NOT DEFINED LHM_LIB_DLL)
    set(LHM_LIB_DLL "C:/Program Files/LibreHardwareMonitor/LibreHardwareMonitorLib.dll"
        CACHE FILEPATH "Path to LibreHardwareMonitorLib.dll")
endif()
if(NOT EXISTS "${LHM_LIB_DLL}")
    set(LHM_LIB_DLL_FALLBACK "C:/Program Files (x86)/LibreHardwareMonitor/LibreHardwareMonitorLib.dll")
    if(EXISTS "${LHM_LIB_DLL_FALLBACK}")
        set(LHM_LIB_DLL "${LHM_LIB_DLL_FALLBACK}")
    endif()
endif()

# --- Native plugin DLL ---------------------------------------------------
add_library(HWiNFO SHARED
    src/Plugin.cpp
    src/LhmLibClient.cpp
    src/SensorMap.cpp
)

target_include_directories(HWiNFO PRIVATE src)

# ole32/oleaut32: COM + VARIANT/SAFEARRAY/BSTR used by the CLR host.
# No wbemuuid (WMI removed in Phase 2). CLR hosting functions and GUIDs
# come from #import of mscoree.tlb/mscorlib.tlb, so no mscoree.lib either.
target_link_libraries(HWiNFO PRIVATE
    ole32.lib
    oleaut32.lib
)

if(MSVC)
    target_compile_definitions(HWiNFO PRIVATE
        _CRT_SECURE_NO_WARNINGS
        UNICODE
        _UNICODE
    )
endif()

set_target_properties(HWiNFO PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/bin/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/bin/Debug"
    PREFIX ""  # No "lib" prefix on Windows
)

# --- Managed bridge assembly (LhmBridge.dll) ------------------------------
# Compiled with csc and placed next to HWiNFO.dll, which discovers it via
# GetModuleHandleEx (LhmLibClient::GetPluginDir) at runtime.
set(LHM_BRIDGE_SRC "${CMAKE_CURRENT_SOURCE_DIR}/LhmBridge/LhmBridge.cs")
set(LHM_BRIDGE_DLL "${CMAKE_CURRENT_BINARY_DIR}/LhmBridge.dll")

if(EXISTS "${LHM_LIB_DLL}")
    # csc arguments are passed through a response file so that paths
    # containing spaces (e.g. C:/Program Files/...) are quoted correctly;
    # embedding quotes in the COMMAND line is mangled by the VS generator.
    # csc treats '/' as an option prefix, so source/paths with forward
    # slashes are parsed as flag sequences and the directory part is lost.
    # Convert every path to native (backslash) form first.
    set(LHM_BRIDGE_RSP "${CMAKE_CURRENT_BINARY_DIR}/LhmBridge.rsp")
    file(TO_NATIVE_PATH "${LHM_LIB_DLL}"   LHM_LIB_DLL_N)
    file(TO_NATIVE_PATH "${LHM_BRIDGE_DLL}" LHM_BRIDGE_DLL_N)
    file(TO_NATIVE_PATH "${LHM_BRIDGE_SRC}" LHM_BRIDGE_SRC_N)
    file(WRITE "${LHM_BRIDGE_RSP}"
        "/nologo\n"
        "/target:library\n"
        "/reference:\"${LHM_LIB_DLL_N}\"\n"
        "/out:\"${LHM_BRIDGE_DLL_N}\"\n"
        "\"${LHM_BRIDGE_SRC_N}\"\n"
    )
    add_custom_command(
        OUTPUT "${LHM_BRIDGE_DLL}"
        COMMAND "${CSC}" "@${LHM_BRIDGE_RSP}"
        DEPENDS "${LHM_BRIDGE_SRC}" "${LHM_LIB_DLL}" "${LHM_BRIDGE_RSP}"
        COMMENT "Compiling LhmBridge.dll (C#)"
        VERBATIM
    )
    add_custom_target(LhmBridge DEPENDS "${LHM_BRIDGE_DLL}")
    add_dependencies(HWiNFO LhmBridge)
    # Copy the bridge next to the plugin DLL for every configuration.
    add_custom_command(TARGET HWiNFO POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${LHM_BRIDGE_DLL}" "$<TARGET_FILE_DIR:HWiNFO>"
        COMMENT "Copying LhmBridge.dll next to HWiNFO.dll"
    )
else()
    message(WARNING "LibreHardwareMonitorLib.dll not found at ${LHM_LIB_DLL}; "
        "LhmBridge.dll will not be built. Set -DLHM_LIB_DLL=<path>.")
endif()

# --- Optional unit tests -------------------------------------------------
option(BUILD_TESTS "Build unit tests" OFF)
if(BUILD_TESTS)
    enable_testing()
    add_executable(test_sensor_map
        tests/test_sensor_map.cpp
        src/SensorMap.cpp
    )
    target_include_directories(test_sensor_map PRIVATE src)
    target_compile_definitions(test_sensor_map PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()