# LHM Data Layer

## What this is

A narrow Windows byproduct: a headless daemon (`lhm_host`) that hosts the .NET
Framework CLR, drives LibreHardwareMonitorLib, and exposes sensor data to native
(non-.NET) consumers via a shared-memory table + the HWiNFO VSB registry. Born
from wanting HWiNFO-style Rainmeter skins to read LHM. The thin plugin-emulation
+ `sensor_map` path is archived under `legacy/` and not built.

## Architecture (current state)

- `lhm_host.exe` -- resident daemon. `LhmLibClient` boots the CLR
  (`CorBindToRuntimeEx`), loads `LhmBridge.dll` (beside the exe), drives LHM's
  Computer/Hardware/Sensor tree. Enumerates sensors **directly** (no
  `sensor_map.ini`), then on a timer writes the full table to shared memory and
  the live values to the VSB registry.
- `LhmBridge.dll` (C#, csc-compiled) -- managed bridge; native side only
  marshals strings/doubles via reflection.
- `lhm_list.exe` -- read-only native client; opens `Local\LHMAdapter_Sensors`
  and prints the live table. Model for any consumer.
- Shared-memory protocol: `Plugin/src/LhmShared.h` -- single writer (host),
  seqlock, `ShmHeader` + `ShmSensor[]`. Readers use `SnapshotAll` / `ReadSensor`
  / `ReadValue`.
- VSB: `HKCU\SOFTWARE\HWiNFO64\VSB`, `Sensor<N>`/`Label<N>`/`Value<N>`/
  `ValueRaw<N>`; index N = 0-based position in the enumerated sensor list.
  Per-user (HKCU).

## Build & run

- `.\build.ps1` -> `Plugin\build\bin\Release\{lhm_host.exe, lhm_list.exe,
  test_lhm_lib.exe, LhmBridge.dll}`.
- Run: `lhm_host.exe [-refresh <ms>]` (elevate for CPU temp). `lhm_list.exe` to
  enumerate.
- LHM lib expected at `C:\Program Files\LibreHardwareMonitor\LibreHardwareMonitorLib.dll`
  (or `-DLHM_LIB_DLL=` at configure / `LHM_LIB_PATH` at runtime).

## Constraints / gotchas

- **Git ops in the sandbox:** `.git/` is read-only under the default profile, so
  `git mv` / `add` / `commit` must run escalated.
- **Stale process locks build output:** a still-running `lhm_host.exe` locks
  `lhm_host.exe` + `LhmBridge.dll` in the build dir -> link `LNK1104` / copy
  errors. Kill it (and `-Clean`) before rebuilding.
- **File encodings:** source `.cpp` are UTF-8 **BOM** + CRLF; docs/scripts are
  UTF-8 **no BOM** (mixed CRLF/LF -- match the file). `apply_patch` is unusable
  here (it shells a packaged `codex.exe`); edit via `[IO.File]` read/Replace/write.
- **VSB is per-user (HKCU):** verify `reg query` from the same user/session as
  `lhm_host`, not a different context.
- No WMI (removed from LHM, issue #2143); not a direction.

## Scope reminder

LHM already exports via HTTP and other adapters do shared-mem/TCP/WMI. The only
unique thing here is the VSB registry mirror + a clean shared-memory tap. Don't
over-invest; treat as a byproduct.