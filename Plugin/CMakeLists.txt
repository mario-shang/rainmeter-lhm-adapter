# Rainmeter LHM Adapter Plugin
#
# Build requirements:
#   Windows SDK (for COM/WMI headers)
#   CMake 3.15+
#   Visual Studio 2019+ with "Desktop development with C++" workload
#   OR MinGW-w64 (GCC) with CMake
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
# Output: Plugin/build/bin/Release/HWiNFO.dll

cmake_minimum_required(VERSION 3.15)
project(LHMAdapter VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Rainmeter plugins are DLLs on Windows
add_library(HWiNFO SHARED
    src/Plugin.cpp
    src/LhmWmiClient.cpp
    src/SensorMap.cpp
)

target_include_directories(HWiNFO PRIVATE src)

# Link Windows libraries needed for COM/WMI
target_link_libraries(HWiNFO PRIVATE
    ole32.lib       # COM base
    oleaut32.lib    # VARIANT support
    wbemuuid.lib    # WMI
    uuid.lib        # UUID/GUID support
)

# Disable CRT security warnings (Windows-specific)
if(MSVC)
    target_compile_definitions(HWiNFO PRIVATE
        _CRT_SECURE_NO_WARNINGS
        UNICODE
        _UNICODE
    )
endif()

# Output directory - use CMAKE_CURRENT_BINARY_DIR for safety
set_target_properties(HWiNFO PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/bin/Release"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/bin/Debug"
    PREFIX ""  # No "lib" prefix on Windows
)

# Optional: build tests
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
