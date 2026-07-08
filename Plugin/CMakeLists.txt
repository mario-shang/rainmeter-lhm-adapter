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
)

target_include_directories(HWiNFO PRIVATE src)

# Thin client: no CLR/COM in the plugin DLL. It uses only default system
# libs (kernel32 for file mapping / GetProcAddress), so it links nothing extra.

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

# --- Native sensor-map generator + end-to-end smoke test -------------------
# Both reuse LhmLibClient (the CLR host that drives LhmBridge), so the scanner
# and the plugin enumerate sensors through ONE path and their FNV-1a IDs always
# agree. generate_map writes sensor_map.ini (Plan B: no WMI, no pythonnet);
# test_lhm_lib reads a few known sensors as a smoke test. Both are built by
# default (test_sensor_map, the pure-SensorMap unit test, stays under BUILD_TESTS).
add_executable(generate_map
    ${CMAKE_CURRENT_SOURCE_DIR}/../Tools/generate_map/generate_map.cpp
    src/LhmLibClient.cpp
)
target_include_directories(generate_map PRIVATE src)
target_compile_definitions(generate_map PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_link_libraries(generate_map PRIVATE ole32.lib oleaut32.lib)

add_executable(test_lhm_lib
    tests/test_lhm_lib.cpp
    src/LhmLibClient.cpp
)
target_include_directories(test_lhm_lib PRIVATE src)
target_compile_definitions(test_lhm_lib PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_link_libraries(test_lhm_lib PRIVATE ole32.lib oleaut32.lib)

# lhm_host: resident out-of-process host (CLR + LHM); writes the shared-memory
# table the thin HWiNFO.dll reads. Reuses LhmLibClient + SensorMap.
add_executable(lhm_host
    ${CMAKE_CURRENT_SOURCE_DIR}/../Tools/lhm_host/lhm_host.cpp
    src/LhmLibClient.cpp
    src/SensorMap.cpp
)
target_include_directories(lhm_host PRIVATE src)
target_compile_definitions(lhm_host PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_link_libraries(lhm_host PRIVATE ole32.lib oleaut32.lib)


# lhm_list: native enumeration client. Opens the host's shared memory read-only
# and prints the live sensor table (id/name/unit/value). No CLR -- a model for
# any client that wants to enumerate the sensors the host publishes.
add_executable(lhm_list
    ${CMAKE_CURRENT_SOURCE_DIR}/../Tools/lhm_host/lhm_list.cpp
)
target_include_directories(lhm_list PRIVATE src)
target_compile_definitions(lhm_list PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
set_target_properties(lhm_list PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/bin/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/bin/Debug"
)

# Each discovers LhmBridge.dll next to its own module at runtime, so copy the
# bridge DLL beside each of these executables (only when LhmBridge was actually built).
foreach(t generate_map test_lhm_lib lhm_host)
    set_target_properties(${t} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/bin/Release"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/bin/Debug"
    )
    if(TARGET LhmBridge)
        add_dependencies(${t} LhmBridge)
        add_custom_command(TARGET ${t} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${LHM_BRIDGE_DLL}" "$<TARGET_FILE_DIR:${t}>"
            COMMENT "Copying LhmBridge.dll next to ${t}"
        )
    endif()
endforeach()

# test_plugin: drives HWiNFO.dll exports as Rainmeter does (LoadLibrary +
# Initialize/Update/Finalize) to verify the full HWiNFOSensorId -> sensor_map.ini
# -> LHM value path end-to-end (Plugin.cpp + SensorMap + LhmLibClient + LhmBridge).
add_executable(test_plugin tests/test_plugin.cpp)
target_compile_definitions(test_plugin PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
add_dependencies(test_plugin HWiNFO)
set_target_properties(test_plugin PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/bin/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/bin/Debug"
)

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