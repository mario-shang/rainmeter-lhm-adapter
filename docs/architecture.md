# LHM Adapter -- Architecture (Phase 2)

## Overview

The LHM Adapter is a Rainmeter plugin DLL that emulates the HWiNFO plugin
interface, letting existing HWiNFO skins read sensor data from
LibreHardwareMonitor (LHM) with zero skin changes. It maps HWiNFO numeric
sensor IDs to LHM sensors via a `sensor_map.ini` file.

## What changed in Phase 2

Phase 1 queried LHM through its WMI namespace (`root\LibreHardwareMonitor`).
The stock LHM distribution **does not ship a WMI provider**, so that path
does not work out of the box. Phase 2 drops WMI entirely and loads
**LibreHardwareMonitorLib.dll** (the same managed library the LHM GUI uses)
directly, by hosting the .NET Framework CLR inside the Rainmeter process and
driving the library through a small managed bridge assembly.

| | Phase 1 (WMI) | Phase 2 (library) |
|---|---|---|
| Data source | `root\LibreHardwareMonitor` WMI namespace | `LibreHardwareMonitorLib.dll` API |
| Needs LHM running separately | yes (as Admin, to expose WMI) | no |
| Needs admin for the plugin | yes (WMI access) | only for kernel-driver sensors (CPU temp); load/fan/etc. work without |
| Native/.NET boundary | COM WMI (native) | CLR host + managed bridge |

## Architecture

```
+-------------------------------------------------------------+
|  Rainmeter                                                  |
|    Skin (.ini)  Measure=Plugin  Plugin=HWiNFO.dll           |
|                 HWiNFOSensorId=1234567890                   |
+----------------------+--------------------------------------+
                       |
                       v
+-------------------------------------------------------------+
|  HWiNFO.dll  (native C++ Rainmeter plugin)                 |
|                                                             |
|  Plugin.cpp   -- Initialize/Update/Reload/Finalize exports |
|       |                                                     |
|       v                                                     |
|  SensorMap   -- reads sensor_map.ini, maps ID -> 4-tuple    |
|       |                                                     |
|       v                                                     |
|  LhmLibClient -- hosts the CLR, calls LhmBridge by name    |
|     |   CorBindToRuntimeEx (mscoree.dll) -> ICorRuntimeHost |
|     |   GetDefaultDomain -> _AppDomain (mscorlib.tlb)       |
|     |   CreateInstanceFrom(LhmBridge.dll, LhmAdapter.Bridge)|
|     |   Type.InvokeMember("Configure"/"Initialize"/"GetValue")
|     +----+--------------------------------------------------+
|          |
|          |  in-process .NET Framework 4 CLR (default AppDomain)
|          v
|  LhmBridge.dll  (managed C#, built from Plugin/LhmBridge)  |
|     - static ctor installs AppDomain.AssemblyResolve        |
|       so LHM + its satellite assemblies load from the LHM  |
|       install directory (off the default probing path)     |
|     - Configure(lhmLibPath): records the LHM directory     |
|     - Initialize(): new Computer(); set flags; Open()        |
|     - GetValue(hwType,hwName,sensorType,sensorName): DFS    |
|       over Hardware/SubHardware/Sensors, returns Sensor.Value
|     - Shutdown(): Computer.Close()                           |
|          |
|          v
|  LibreHardwareMonitorLib.dll  (LHM, .NET Framework 4.7.2)   |
|     Computer -> IHardware[] -> ISensor[] -> Sensor.Value     |
+-------------------------------------------------------------+
```

## Key design decisions

**Pure-native plugin + CLR host, not C++/CLI.** The plugin stays a plain
native C++ DLL (what Rainmeter loads with LoadLibrary). It boots the CLR via
`CorBindToRuntimeEx` / `ICorRuntimeHost` and drives LHM through reflection
(`System.Type.InvokeMember`). C++/CLI (`/clr`) was rejected because the
C++/CLI VS component is not installed here (no `mscoree.lib` / managed
support), and a mixed-mode assembly is riskier for a Rainmeter plugin host.

**No `mscoree.lib` / `metahost.h`.** Neither ships with the minimal VS Build
Tools on this machine. The hosting interfaces (`ICorRuntimeHost`,
`CorRuntimeHost` coclass) and the reflection surface (`_AppDomain`, `_Type`,
`_Object`, `BindingFlags`) are obtained at compile time via `#import` of the
always-present `mscoree.tlb` and `mscorlib.tlb`, which yields correct vtables
and GUIDs with no link-time dependency.

**Managed bridge (LhmBridge.dll) for a tiny reflection surface.** LHM
traversal (Computer/Hardware/SubHardware/Sensors, staleness caching, matching)
is far cleaner in C# than in raw COM reflection. The bridge exposes only
`Configure` / `Initialize` / `GetValue` / `Shutdown` over simple types
(strings, double, bool), so the native side performs just a handful of
`InvokeMember` calls.

**Two-step Configure + Initialize (load-order).** `Initialize` references the
`Computer` type, so JIT-compiling it resolves `LibreHardwareMonitorLib` via the
bridge's `AssemblyResolve` handler -- which needs the LHM directory first.
`Configure(path)` records that directory (it references only mscorlib, so it
JITs without LHM) and MUST be called before `Initialize`. Setting the directory
inside `Initialize` would be too late: the JIT runs before the method body.

**Sensor value caching.** The bridge refreshes hardware readings at most every
250 ms (see `RefreshInterval`), so multiple measures in one Rainmeter update
cycle share a single refresh instead of re-querying each sensor.

## Sensor IDs and matching

`sensor_map.ini` maps a HWiNFO numeric sensor ID to a pipe-separated tuple:

```
[Sensors]
<hwid> = <HardwareType>|<HardwareName>|<SensorType>|<SensorName>
```

The ID is an FNV-1a 32-bit hash of the tuple (UTF-8), unchanged from Phase 1.
`HardwareType`/`SensorType` are the LHM enum `ToString()` values
(`Cpu`, `GpuNvidia`, `SuperIO`, `Temperature`, `Load`, ...). Empty
`HardwareType`/`HardwareName` act as wildcards. A sensor is matched against its
OWNING hardware's type/name, so subhardware (e.g. a SuperIO under a Motherboard)
is identified by its own type, not its parent's.

The map is generated by `Tools/generate_map/generate_map.py`, which loads
`LibreHardwareMonitorLib.dll` via pythonnet and enumerates the same tree.

## Build

`.\build.ps1` drives CMake, which:
1. compiles the native plugin (`Plugin.cpp`, `LhmLibClient.cpp`, `SensorMap.cpp`)
   linking only `ole32`/`oleaut32` (no WMI, no `mscoree.lib`);
2. compiles `LhmBridge.dll` with `csc.exe` (paths passed through a response
   file, converted to native backslash form because csc treats `/` as an option
   prefix), and copies it next to `HWiNFO.dll`.

Output: `Plugin/build/bin/Release/HWiNFO.dll` + `LhmBridge.dll`.

## Deployment

`install.ps1` copies both `HWiNFO.dll` and `LhmBridge.dll` into the Rainmeter
plugins folder, and `sensor_map.ini` into
`%APPDATA%\Rainmeter\Plugins\LHMAdapter\`. `LibreHardwareMonitorLib.dll` is
expected at `C:\Program Files\LibreHardwareMonitor\` (override with the
`LHM_LIB_PATH` environment variable). `LhmBridge.dll` is discovered next to the
plugin DLL at runtime.

## Administrator note

Hosting the CLR and reading most sensors (CPU load, memory, fans, GPU via
NVAPI/ADL) does **not** require elevation. A few sensors (CPU core temperature,
clocks) are read through LHM's kernel driver and may need Rainmeter to run as
Administrator for full coverage -- this is a hardware-access requirement of LHM,
not of the adapter.