// Unit tests for SensorMap (INI parser)
//
// Build with:
//   cmake .. -DBUILD_TESTS=ON
//   cmake --build .
//
// Run on Windows:
//   test_sensor_map.exe

#include "SensorMap.h"
#include <cstdio>
#include <cassert>
#include <string>
#include <fstream>

// Helper: create a temporary INI file and return its path
static std::wstring CreateTempIni(const std::string& content) {
    std::string path = "test_sensor_map_temp.ini";
    std::ofstream file(path);
    file << content;
    file.close();

    // Convert to wide string for the API
    std::wstring wpath(path.begin(), path.end());
    return wpath;
}

static void CleanupTempIni() {
    remove("test_sensor_map_temp.ini");
}

// Test 1: Basic parsing
static void TestBasicParsing() {
    const char* iniContent = R"(
[Sensors]
1234567890 = CPU||Temperature|CPU Package
0987654321 = GpuNvidia||Temperature|GPU Core
1357924680 = SuperIO|Nuvoton NCT6797D|Fan|Fan #1
)";

    auto path = CreateTempIni(iniContent);
    SensorMap map;
    bool ok = map.LoadFromFile(path.c_str());
    assert(ok && "LoadFromFile should succeed");
    assert(map.Count() == 3 && "Should have 3 mappings");

    // Lookup first mapping
    const SensorMapping* m = map.Lookup(1234567890);
    assert(m != nullptr && "Should find sensor 1234567890");
    assert(m->hardwareType == L"CPU");
    assert(m->hardwareName == L"");
    assert(m->sensorType == L"Temperature");
    assert(m->sensorName == L"CPU Package");

    // Lookup second mapping
    m = map.Lookup(987654321);
    assert(m != nullptr && "Should find sensor 0987654321");
    assert(m->hardwareType == L"GpuNvidia");
    assert(m->sensorType == L"Temperature");
    assert(m->sensorName == L"GPU Core");

    // Lookup third mapping
    m = map.Lookup(1357924680);
    assert(m != nullptr && "Should find sensor 1357924680");
    assert(m->hardwareType == L"SuperIO");
    assert(m->hardwareName == L"Nuvoton NCT6797D");
    assert(m->sensorType == L"Fan");
    assert(m->sensorName == L"Fan #1");

    CleanupTempIni();
    printf("  PASS: TestBasicParsing\n");
}

// Test 2: Missing sensor ID
static void TestMissingSensor() {
    const char* iniContent = R"(
[Sensors]
1234567890 = CPU||Temperature|CPU Package
)";

    auto path = CreateTempIni(iniContent);
    SensorMap map;
    map.LoadFromFile(path.c_str());

    const SensorMapping* m = map.Lookup(9999999999);
    assert(m == nullptr && "Should not find non-existent sensor");

    CleanupTempIni();
    printf("  PASS: TestMissingSensor\n");
}

// Test 3: Comments and blank lines
static void TestCommentsAndBlankLines() {
    const char* iniContent = R"(
; This is a comment
[Sensors]

; CPU sensors
1234567890 = CPU||Temperature|CPU Package

; GPU sensors

0987654321 = GpuNvidia||Temperature|GPU Core
# Alternative comment style
)";

    auto path = CreateTempIni(iniContent);
    SensorMap map;
    bool ok = map.LoadFromFile(path.c_str());
    assert(ok);
    assert(map.Count() == 2 && "Should parse 2 mappings, ignoring comments and blanks");

    CleanupTempIni();
    printf("  PASS: TestCommentsAndBlankLines\n");
}

// Test 4: Non-existent file
static void TestNonExistentFile() {
    SensorMap map;
    bool ok = map.LoadFromFile(L"non_existent_file.ini");
    assert(!ok && "LoadFromFile should fail for non-existent file");
    assert(map.Count() == 0 && "Map should be empty");

    printf("  PASS: TestNonExistentFile\n");
}

// Test 5: Malformed lines
static void TestMalformedLines() {
    const char* iniContent = R"(
[Sensors]
; Missing value
1234567890 =
; Only 2 parts
1111111111 = CPU|Temperature
; Not a number
abc = CPU||Temperature|CPU Package
; Empty key
 = CPU||Temperature|CPU Package
; Valid entry mixed in
2222222222 = CPU||Temperature|CPU Package
)";

    auto path = CreateTempIni(iniContent);
    SensorMap map;
    bool ok = map.LoadFromFile(path.c_str());
    assert(ok);
    assert(map.Count() == 1 && "Should parse only the valid entry");
    assert(map.Lookup(2222222222) != nullptr);

    CleanupTempIni();
    printf("  PASS: TestMalformedLines\n");
}

// Test 6: Clear and reload
static void TestClearAndReload() {
    const char* iniContent1 = R"(
[Sensors]
1111111111 = CPU||Temperature|CPU Package
)";
    const char* iniContent2 = R"(
[Sensors]
2222222222 = GpuNvidia||Temperature|GPU Core
)";

    auto path1 = CreateTempIni(iniContent1);
    SensorMap map;
    map.LoadFromFile(path1.c_str());
    assert(map.Count() == 1);
    CleanupTempIni();

    auto path2 = CreateTempIni(iniContent2);
    map.LoadFromFile(path2.c_str());
    assert(map.Count() == 1 && "Should replace old mappings");
    assert(map.Lookup(1111111111) == nullptr && "Old mapping should be gone");
    assert(map.Lookup(2222222222) != nullptr && "New mapping should be present");

    CleanupTempIni();
    printf("  PASS: TestClearAndReload\n");
}

// Test 7: Case-insensitive section header
static void TestCaseInsensitiveSection() {
    const char* iniContent = R"(
[SENSORS]
1234567890 = CPU||Temperature|CPU Package
)";

    auto path = CreateTempIni(iniContent);
    SensorMap map;
    bool ok = map.LoadFromFile(path.c_str());
    assert(ok);
    assert(map.Count() == 1 && "Should accept [SENSORS] (case insensitive)");

    CleanupTempIni();
    printf("  PASS: TestCaseInsensitiveSection\n");
}

// Test 8: Trailing whitespace
static void TestTrailingWhitespace() {
    const char* iniContent = R"(
[Sensors]
  1234567890  =  CPU  |  |  Temperature  |  CPU Package
)";

    auto path = CreateTempIni(iniContent);
    SensorMap map;
    map.LoadFromFile(path.c_str());

    const SensorMapping* m = map.Lookup(1234567890);
    assert(m != nullptr);
    assert(m->hardwareType == L"CPU");
    assert(m->hardwareName == L"");
    assert(m->sensorType == L"Temperature");
    assert(m->sensorName == L"CPU Package");

    CleanupTempIni();
    printf("  PASS: TestTrailingWhitespace\n");
}

int main() {
    printf("SensorMap Unit Tests\n");
    printf("====================\n");

    TestBasicParsing();
    TestMissingSensor();
    TestCommentsAndBlankLines();
    TestNonExistentFile();
    TestMalformedLines();
    TestClearAndReload();
    TestCaseInsensitiveSection();
    TestTrailingWhitespace();

    printf("\nAll tests passed!\n");
    return 0;
}
