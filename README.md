# Rainmeter LHM Adapter

A Rainmeter plugin that emulates the HWiNFO plugin interface and reads sensor
data from **LibreHardwareMonitor (LHM)** by hosting the .NET Framework CLR
in-process and driving `LibreHardwareMonitorLib.dll` directly. No WMI, no
separate LHM process, no pythonnet.

## Why?

- HWiNFO 7.0+ moved Shared Memory behind a paid Pro license.
- LibreHardwareMonitor is the free, open-source alternative.
- Many Rainmeter skins are written for the HWiNFO plugin interface
  (`Plugin=HWiNFO.dll`, `HWiNFOSensorId=...`).
- This adapter answers those same HWiNFO measures from LHM, so a skin keeps
  working once its `HWiNFOSensorId` values are aligned to LHM (see the two-on-ramps section below).

## How It Works

```
HWiNFO skin (unchanged interface)
    Measure=Plugin  Plugin=HWiNFO.dll  HWiNFOSensorId=<id>
        |
HWiNFO.dll  (native C++ Rainmeter plugin)
    -> SensorMap: looks up <id> in sensor_map.ini -> (HardwareType|HardwareName|SensorType|SensorName)
    -> LhmLibClient: hosts the .NET Framework 4 CLR, loads LhmBridge.dll
        |
LhmBridge.dll  (managed C#)
    -> LibreHardwareMonitorLib.dll  Computer/Hardware/Sensor -> value
        |
adapter returns the value to Rainmeter
```

`sensor_map.ini` maps each HWiNFO numeric ID to a pipe-separated LHM sensor
tuple; the ID is a 32-bit FNV-1a hash of the tuple (stable across reboots).

## Sensor addressing — two on-ramps

The current build maps a **synthetic** numeric ID (FNV-1a of the LHM 4-tuple) to an
LHM sensor via `sensor_map.ini`. This is transitional: that ID is neither a real
HWiNFO ID (existing HWiNFO skins' IDs won't match) nor portable across machines.
Two on-ramps are planned, and the plugin will accept either:

- **Route A — drop-in for existing HWiNFO skins.** Keep `HWiNFOSensorId=<real HWiNFO
  ID>`; build `sensor_map.ini` keyed by real HWiNFO IDs via a one-time importer (free
  HWiNFO running once). Existing skins work unchanged on that machine. No universal
  map — real HWiNFO IDs are per-machine, just like HWiNFO's own model.
- **Route B — native LHM alias, no HWiNFO.** Write
  `LHMSensor=HardwareType|HardwareName|SensorType|SensorName` directly; the plugin
  queries LHM with no map/hash. A copy tool lists every LHM sensor's alias. Cost:
  rewrite each skin's `HWiNFOSensorId=` to `LHMSensor=` (same per-sensor friction
  HWiNFO itself requires), but never touch HWiNFO again.

Skin sharing in this ecosystem has always been about the layout/design — every
HWiNFO user already fills in their own machine's sensor IDs once. This adapter keeps
that same one-time friction and removes the runtime HWiNFO dependency.

## Requirements

- Windows x64, Rainmeter 4.x (64-bit).
- LibreHardwareMonitor installed (provides `LibreHardwareMonitorLib.dll` at
  `C:\Program Files\LibreHardwareMonitor\`, or set `LHM_LIB_PATH`).
- Visual Studio 2022 Build Tools (C++), CMake 3.15+, .NET Framework `csc.exe`
  (ships with Windows). Build via `.\build.ps1`.

## Installation

1. **Build** the plugin + bridge + scanner:
   ```powershell
   .\build.ps1
   ```
   Produces `Plugin\build\bin\Release\HWiNFO.dll`, `LhmBridge.dll` and
   `generate_map.exe` (the latter two must sit beside `HWiNFO.dll`; the build
   copies them automatically).

2. **Generate the sensor map** for this machine:
   ```powershell
   .\Plugin\build\bin\Release\generate_map.exe sensor_map.ini
   ```
   Run as Administrator if you want CPU temperature sensors included with live
   values (they need LHM's kernel driver). Load/memory/GPU values work without
   elevation. Review the generated `sensor_map.ini`.

3. **Align the skin** — set each skin measure's `HWiNFOSensorId` to the matching
   ID from `sensor_map.ini` (see `Skins\example\example.ini` for a template).

4. **Install** the plugin, bridge and map into Rainmeter:
   ```powershell
   .\install.ps1
   ```
   Copies `HWiNFO.dll` + `LhmBridge.dll` to `%APPDATA%\Rainmeter\Plugins\` and
   `sensor_map.ini` to `%APPDATA%\Rainmeter\Plugins\LHMAdapter\`. (If a real
   HWiNFO `HWiNFO.dll` is already there, it is backed up to `HWiNFO.dll.bak`.)

5. **Restart Rainmeter** and load the skin. If the map was generated without
   elevation, run Rainmeter as Administrator for full coverage (see below).

## Administrator note

Hosting the CLR and reading most sensors (CPU load, memory, GPU via NVAPI/ADL,
fans) does **not** require elevation. A few sensors — CPU core temperature and
clocks — are read through LHM's kernel driver and need Rainmeter to run as
Administrator. This is a hardware-access requirement of LHM, not of the adapter.

## Skin compatibility

The adapter supports two skin data paths:

1. **Plugin path** -- skins using `Measure=Plugin Plugin=HWiNFO.dll
   HWiNFOSensorId=<id>` (like the included example skin). The thin plugin reads
   shared memory published by `lhm_host.exe`.

2. **VSB registry path** -- SilverAzide **Gadgets** skins read
   `HKCU\SOFTWARE\HWiNFO64\VSB` via `Measure=Registry`. `lhm_host.exe`
   mirrors the HWiNFO Sidebar Gadget registry layout, so Gadgets skins read LHM
   data with no skin changes beyond mapping VSB indices in `@Resources\HWiNFO.ini`.

> **Known issue:** Gadgets skins check for `HWiNFO64.exe` via `Measure=Process`
> to detect whether HWiNFO is running. Since the adapter uses `lhm_host.exe`,
> this check fails and the skin disables all measures. The fix is to change
> `ProcessName=HWiNFO64.exe` to `ProcessName=lhm_host.exe` in the skin files.
> See `docs/oop-host-design.md` for details.
## License

GPL-2.0 (compatible with Rainmeter).