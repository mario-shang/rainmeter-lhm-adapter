# LHM Data Layer

A small Windows byproduct: a **headless daemon that exposes
[LibreHardwareMonitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor)
sensor data to native (non-.NET) consumers**, through two surfaces a managed
library does not natively offer:

1. **Shared-memory table** -- `lhm_host` publishes the full sensor table (a
   stable per-sensor id, the LHM 4-tuple, unit, and live value) to
   `Local\LHMAdapter_Sensors` under a seqlock. Any native process can take a
   consistent snapshot. `lhm_list` is a read-only reference client.
2. **HWiNFO VSB registry** -- `lhm_host` mirrors HWiNFO's Sidebar Gadget output
   (`HKCU\SOFTWARE\HWiNFO64\VSB`, `Sensor<N>`/`Label<N>`/`Value<N>`/`ValueRaw<N>`)
   so registry-based Rainmeter skins (e.g. SilverAzazel **Gadgets**) read LHM
   data via `Measure=Registry` with no plugin and no HWiNFO installed.

## Scope (read this first)

This is a **narrow byproduct**, not a general LHM-export framework. LHM already
exposes data several ways (its own HTTP server, and other projects ship
shared-memory / TCP / WMI adapters). The one thing not trivially available
elsewhere is the **VSB registry mirror** that lets HWiNFO registry skins work
unchanged. That mirror -- plus a clean shared-memory data tap and a reference
native client -- is all this repo keeps.

The earlier "thin `HWiNFO.dll` plugin + `sensor_map.ini`" emulation path is
**archived under [`legacy/`](legacy/)**. It is preserved for reference but no
longer builds.

## How it works

```
lhm_host.exe (resident; elevate for CPU temp)
  +- LhmLibClient  hosts the .NET Framework 4 CLR (CorBindToRuntimeEx)
  |    +- LhmBridge.dll (managed C#)  drives LibreHardwareMonitorLib.dll
  |         +- Computer / Hardware / Sensor -> values
  +- publish loop (~1s):
       - write the full sensor table -> Local\LHMAdapter_Sensors (seqlock)
       - write Value<N>/ValueRaw<N>  -> HKCU\SOFTWARE\HWiNFO64\VSB

lhm_list.exe (any native process)
  +- open Local\LHMAdapter_Sensors read-only, snapshot, print id/name/unit/value
```

Sensors are enumerated directly from LHM at startup (no `sensor_map.ini`). Each
sensor's id is a 32-bit FNV-1a hash of its
`HardwareType|HardwareName|SensorType|SensorName` tuple (UTF-8) -- stable across
reboots and independent of runtime handles.

## Requirements

- Windows x64.
- LibreHardwareMonitor installed (provides `LibreHardwareMonitorLib.dll` at
  `C:\Program Files\LibreHardwareMonitor\`, or set `LHM_LIB_PATH`).
- Visual Studio 2022 Build Tools (C++), CMake 3.15+, .NET Framework `csc.exe`
  (ships with Windows).

## Build

```powershell
.\build.ps1
```

Outputs `Plugin\build\bin\Release\{lhm_host.exe, lhm_list.exe, test_lhm_lib.exe, LhmBridge.dll}`.

## Run

```powershell
.\Plugin\build\bin\Release\lhm_host.exe            # resident daemon (Ctrl-C to stop)
.\Plugin\build\bin\Release\lhm_host.exe -refresh 500
.\Plugin\build\bin\Release\lhm_list.exe            # enumerate live sensors
```

Run `lhm_host` elevated for CPU core temperature/clocks (LHM's kernel driver).
Load/memory/GPU/fan values work without elevation. The shared-memory table and
VSB registry update every refresh tick.

## Consuming the data

- **From a native process:** open `Local\LHMAdapter_Sensors` read-only and use
  the seqlock helpers in `Plugin/src/LhmShared.h` (`SnapshotAll`, `ReadSensor`,
  `ReadValue`). `lhm_list` is the worked example.
- **From a Rainmeter skin (Gadgets):** point the skin's `Measure=Registry` at
  `HKCU\SOFTWARE\HWiNFO64\VSB` and map VSB indices in `@Resources\HWiNFO.ini` as
  you would for real HWiNFO. See [`samples/`](samples/) for a worked patch
  script. Note: Gadgets detects HWiNFO via `Measure=Process
  ProcessName=HWiNFO64.exe`; change that to `lhm_host.exe` (the sample script
  does this).

## Repository layout

```
Plugin/
  src/          LhmLibClient (CLR host) + LhmShared (shared-memory protocol)
  LhmBridge/    LhmBridge.cs (managed bridge to LibreHardwareMonitorLib)
  tests/        test_lhm_lib (LhmLibClient smoke test)
  CMakeLists.txt
Tools/lhm_host/ lhm_host.cpp (daemon) + lhm_list.cpp (client)
docs/           design notes (oop-host-design.md is current; architecture.md is historical)
samples/        worked example: adapting a Gadgets skin to the VSB registry
legacy/         archived thin-plugin + sensor_map path (not built)
build.ps1
```

## License

GPL-2.0 (compatible with Rainmeter).