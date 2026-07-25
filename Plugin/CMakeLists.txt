# LHM data layer -- headless host exposing LibreHardwareMonitor sensor data to
# native (non-.NET) consumers via a shared-memory table and the HWiNFO Sidebar
# Gadget (VSB) registry layout.
#
# Build requirements:
#   Windows SDK, CMake 3.15+, Visual Studio 2019+ ("Desktop development with C++"),
#   .NET Framework 4.x csc.exe (ships with Windows),
#   LibreHardwareMonitorLib.dll at LHM_LIB_DLL (default install path).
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
# Output: Plugin/build/bin/Release/{lhm_host.exe, lhm_list.exe,
#         test_lhm_lib.exe, LhmBridge.dll}

cmake_minimum_required(VERSION 3.15)
project(LHMAdapter VERSION 3.0.0 LANGUAGES CXX)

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
# and at runtime (the bridge loads it). Override with -DLHM_LIB_DLL=<path>.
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

# --- Managed bridge assembly (LhmBridge.dll) ------------------------------
# Compiled with csc and placed beside the host executables, which discover it
# at runtime (LhmLibClient locates the bridge next to its own module).
set(LHM_BRIDGE_SRC "${CMAKE_CURRENT_SOURCE_DIR}/LhmBridge/LhmBridge.cs")
set(LHM_BRIDGE_DLL "${CMAKE_CURRENT_BINARY_DIR}/LhmBridge.dll")

if(EXISTS "${LHM_LIB_DLL}")
    # csc arguments are passed through a response file so that paths containing
    # spaces (e.g. C:/Program Files/...) are quoted correctly; embedding quotes
    # on the COMMAND line is mangled by the VS generator. csc treats '/' as an
    # option prefix, so paths with forward slashes are parsed as flag sequences;
    # convert every path to native (backslash) form first.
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
else()
    message(WARNING "LibreHardwareMonitorLib.dll not found at ${LHM_LIB_DLL}; "
        "LhmBridge.dll will not be built. Set -DLHM_LIB_DLL=<path>.")
endif()

# --- lhm_host: resident LHM data-layer daemon -----------------------------
# Boots the .NET CLR + LHM via LhmLibClient, enumerates every sensor directly
# (no sensor_map.ini), and publishes the full sensor table into shared memory
# (LhmShared.h) plus the HWiNFO VSB registry for Gadgets-style skins.
add_executable(lhm_host
    ${CMAKE_CURRENT_SOURCE_DIR}/../Tools/lhm_host/lhm_host.cpp
    src/LhmLibClient.cpp
)
target_include_directories(lhm_host PRIVATE src)
target_compile_definitions(lhm_host PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_link_libraries(lhm_host PRIVATE ole32.lib oleaut32.lib)

# --- lhm_list: native enumeration client (read-only shared memory) --------
# Opens the host's shared memory read-only and prints the live sensor table
# (id/name/unit/value). No CLR -- a model for any native consumer.
add_executable(lhm_list
    ${CMAKE_CURRENT_SOURCE_DIR}/../Tools/lhm_host/lhm_list.cpp
)
target_include_directories(lhm_list PRIVATE src)
target_compile_definitions(lhm_list PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)

# --- test_lhm_lib: smoke test for LhmLibClient (CLR + LHM) ----------------
add_executable(test_lhm_lib
    tests/test_lhm_lib.cpp
    src/LhmLibClient.cpp
)
target_include_directories(test_lhm_lib PRIVATE src)
target_compile_definitions(test_lhm_lib PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_link_libraries(test_lhm_lib PRIVATE ole32.lib oleaut32.lib)

# lhm_host / test_lhm_lib discover LhmBridge.dll next to their own module at
# runtime, so copy the bridge DLL beside each (only when it was actually built).
foreach(t lhm_host test_lhm_lib)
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

# lhm_list has no LhmBridge dependency; just pin its output directory.
set_target_properties(lhm_list PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/bin/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/bin/Debug"
)