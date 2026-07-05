// End-to-end smoke test for LhmLibClient: boots the CLR, loads LhmBridge,
// opens the LHM Computer and reads a couple of known sensors. Not a unit
// test of SensorMap -- it exercises the full native->CLR->LHM path.
//
// Build manually (see build.ps1) or via CMake BUILD_TESTS=ON. LhmBridge.dll
// must sit beside the executable (the client discovers it next to the module).

#include "../src/LhmLibClient.h"

#include <cstdio>
#include <string>

static void Show(LhmLibClient& c,
                 const wchar_t* hwType, const wchar_t* hwName,
                 const wchar_t* sensorType, const wchar_t* sensorName) {
    double v = c.QuerySensorValue(hwType, hwName, sensorType, sensorName);
    printf("  [%ls] %ls / %ls: %ls = %.2f\n",
           hwType, hwName, sensorType, sensorName, v);
}

int main() {
    printf("LhmLibClient end-to-end test\n");
    printf("===========================\n");

    LhmLibClient client;
    if (!client.Initialize()) {
        printf("FAILED: Initialize() returned false.\n");
        printf("  - Is LibreHardwareMonitorLib.dll at the expected path?\n");
        printf("  - Is LhmBridge.dll beside this executable?\n");
        printf("  - Set LHM_LIB_PATH to override the LHM library location.\n");
        return 1;
    }
    printf("Initialize OK (CLR + LhmBridge + LHM Computer open).\n\n");

    printf("Sensor reads:\n");
    Show(client, L"Cpu", L"", L"Load", L"CPU Total");
    Show(client, L"Cpu", L"", L"Temperature", L"CPU Package");
    Show(client, L"Cpu", L"", L"Clock", L"Bus Speed");
    Show(client, L"Memory", L"", L"Load", L"Memory");
    Show(client, L"", L"", L"Load", L"CPU Total");  // wildcard hardware

    printf("\nShutting down...\n");
    client.Shutdown();
    printf("Done.\n");
    return 0;
}