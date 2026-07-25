> **HISTORICAL.** This describes the Phase 2 *in-process* CLR plugin
> architecture, now archived under `legacy/`. The current design is the
> out-of-process host in [`oop-host-design.md`](oop-host-design.md).
# LHM Adapter -- Architecture (Phase 2)

## Overview

The LHM Adapter is a Rainmeter plugin DLL that emulates the HWiNFO plugin
interface, letting existing HWiNFO skins read sensor data from
LibreHardwareMonitor (LHM) after a one-time sensor-ID alignment (see the two-on-ramps section below). It maps HWiNFO numeric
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

The map is generated by `Tools/generate_map/generate_map.exe` (native, Phase 3
Plan B). It reuses LhmLibClient to call `Bridge.ListSensors()` -- the same tree
`GetValue` matches against -- and hashes each tuple (FNV-1a, UTF-8) into an ID.
No WMI, no pythonnet.

## Sensor addressing — two on-ramps (Phase 3B direction)

The FNV-1a numeric ID above is the *current/transitional* scheme. It is neither a
real HWiNFO ID (so existing HWiNFO skins' IDs do not match) nor machine-portable
(the hash embeds the machine-specific hardware name). It is to be replaced by two
coexisting on-ramps:

**Route A — real-HWiNFO-ID map (drop-in for existing HWiNFO skins).** The skin keeps
`HWiNFOSensorId=<real HWiNFO sensor ID>` unchanged; `sensor_map.ini` is keyed by
those real IDs (not FNV hashes). The map is built once by an importer that reads
HWiNFO's sensor table (free HWiNFO running once) and matches each real ID's sensor
name to an LHM sensor tuple. After import, HWiNFO is not needed at runtime. Real
HWiNFO IDs are per-machine, so the map is per-machine — there is no single universal
map (this matches HWiNFO's own per-machine ID model; shared skins ship a layout and
each user fills in their own IDs, which is the HWiNFO+Rainmeter norm).

**Route B — native LHM alias (no HWiNFO ever).** The skin writes
`LHMSensor=<HardwareType>|<HardwareName>|<SensorType>|<SensorName>` (the same 4-tuple
`GetValue` already matches on; empty `HardwareName` = wildcard). The plugin queries
LHM directly — no `sensor_map.ini`, no numeric ID, no hash. A companion tool (the
existing `generate_map.exe` repurposed) lists every LHM sensor with a copyable
4-tuple (and LHM's stable `ISensor.Identifier` for power users). Cost: existing
HWiNFO skins must rewrite each `HWiNFOSensorId=` line to `LHMSensor=` — the same
one-time, per-sensor friction HWiNFO itself requires.

Both routes share the same CLR-host + LhmBridge plumbing; the STA/MTA crash fix
(Phase 3B) is required by both. The plugin will accept either key, so a user picks
the on-ramp that matches their preference: zero skin edits via Route A's one-time
import, or zero HWiNFO via Route B's alias rewrite.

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

## Skin compatibility (Phase 3)

The adapter supports two skin data paths:

1. **Plugin path** (`Measure=Plugin`, `Plugin=HWiNFO.dll`,
   `HWiNFOSensorId=<id>`): the thin plugin reads shared memory published by
   `lhm_host.exe`. Skins like the included `Skins/example` work after aligning
   their IDs to the generated `sensor_map.ini`.

2. **VSB registry path** (`Measure=Registry`, reading
   `HKCU\SOFTWARE\HWiNFO64\VSB`): `lhm_host.exe` mirrors the HWiNFO Sidebar
   Gadget registry layout (Sensor/Label/Value/ValueRaw per index), so
   SilverAzide Gadgets skins read LHM data through their existing registry
   measures with no plugin calls. The user maps VSB indices in Gadgets'
   `@Resources\HWiNFO.ini` as they would for real HWiNFO.

> **Note:** the architecture described here is the Phase 2 in-process design.
> The current production path is the out-of-process `lhm_host.exe` -- see
> `docs/oop-host-design.md` for the full architecture, VSB integration details,
> and known Gadgets skin issues (process detection, index remapping).
