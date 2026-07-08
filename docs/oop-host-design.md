# Out-of-Process LHM Host -- Design + Prototype

> Branch `feature/oop-host`. The in-process version stays on `master` as the
> fallback. This document describes the out-of-process split.

## Motivation

The Phase 2/3 design hosts the .NET CLR **inside the Rainmeter process** to drive
LibreHardwareMonitorLib. That works, but it couples two concerns:

1. **Loader-lock fragility.** The CLR + an MTA worker thread live inside
   Rainmeter. The `LhmLibClient` singleton is deliberately *leaked* (its
   destructor joins the worker, which would deadlock under the loader lock at
   `PROCESS_DETACH`). That is a known-fragile pattern: any future code path that
   touches managed state during unload risks a deadlock.
2. **Elevation coupling.** LHM's kernel driver (CPU core temperature/clocks)
   needs an elevated token, so the *whole of Rainmeter* must run as
   Administrator. Running an entire skin engine elevated is undesirable.

Splitting the host out fixes both: a separate, elevated, long-lived process owns
the CLR + LHM, and Rainmeter's plugin becomes a thin shared-memory reader. Zero
.NET in Rainmeter; Rainmeter can run non-elevated.

## Architecture

```
+-------------------------------+        +---------------------------------+
| LhmHost.exe  (elevated)       |        | Rainmeter (non-elevated)        |
|                               |        |   Skin -> Measure=Plugin        |
|  LhmLibClient (CLR host)      |        |          Plugin=HWiNFO.dll       |
|    CorBindToRuntimeEx         |        |          HWiNFOSensorId=<id>     |
|    -> LhmBridge.dll           |        |                                 |
|    -> LibreHardwareMonitorLib |        |  HWiNFO.dll (thin, native C++)  |
|                               |        |   Initialize/Update/GetString   |
|  SensorMap (sensor_map.ini)   |        |   reads Local\LHMAdapter_Sensors |
|    id -> 4-tuple              |        |        ^                         |
|                               |        |        | read-only (seqlock)     |
|  refresh loop (every ~1s):    |        |        |                         |
|    for each sensor: GetValue  |        |  +-----+---------+               |
|    write {id,value} to SHM    |======>|  | shared memory  |               |
|    (single writer, seqlock)   |        |  | {id,value}[]   |               |
+-------------------------------+        |  +---------------+               |
                                         +---------------------------------+
```

## Components

- **`Tools/lhm_host/lhm_host.cpp`** -- resident host process. Reuses
  `LhmLibClient` (the same CLR host `generate_map` uses) + `SensorMap`. Loads
  `sensor_map.ini`, boots CLR+LHM, and on a timer queries every mapped sensor,
  writing the latest values into the shared-memory table. Console app; Ctrl-C to
  stop. Run elevated for kernel-driver sensors.
- **`Plugin/src/Plugin.cpp`** (thin, on this branch) -- opens the shared mapping
  read-only; `Update` reads the latest value for `HWiNFOSensorId` via a seqlock
  snapshot. No CLR, no `LhmBridge`, no `LibreHardwareMonitorLib`, no
  `sensor_map.ini` in the Rainmeter process.
- **`Plugin/src/LhmShared.h`** -- the wire protocol: header + entry array +
  seqlock helpers. Included by both the host and the plugin so they cannot
  drift.

## IPC: shared memory + seqlock

- **Name:** `Local\LHMAdapter_Sensors` (session-scoped). An elevated host and a
  non-elevated Rainmeter run in the *same* session, so `Local\` is shared without
  a cross-session security descriptor.
- **Layout** (8-byte packed):
  ```
  ShmHeader { magic 'LHMA', version, capacity, count,
              sequence (seqlock), refreshMs, lastUpdateTick, pid }
  ShmEntry[capacity] { sensorId, flags, value(double) }
  ```
  Total ~4 KB (capacity 256). Magic/version let a reader reject an incompatible
  host instead of reading garbage.
- **Single writer (host), many readers (plugin instances).** Seqlock: the host
  bumps `sequence` to odd, writes all entries + `count`/`lastUpdateTick`, bumps
  to even (the `InterlockedIncrement64` is a full barrier). A reader loads
  `sequence`, (fenced) copies the snapshot, re-loads `sequence`, and retries on
  mismatch or an odd value. x64 target (strong store ordering); MSVC volatile
  loads are acquire under `/volatile:ms`.
- **Lifetime:** host `CreateFileMappingW` (create-or-open); plugin
  `OpenFileMappingW` `FILE_MAP_READ`. The section persists while any handle is
  open. If the host exits, the plugin keeps its last (stale) values -- no crash.

## Elevation split

- The host runs elevated (manual, or a logon scheduled task with *highest
  privileges*) so the kernel driver can read CPU temp.
- Rainmeter runs non-elevated; the plugin only reads shared memory.
- `show_example.ps1` (on this branch) installs the thin plugin + map, launches
  the host detached, then starts Rainmeter and activates the example skin.

## Failure modes (never crashes Rainmeter)

| Condition | Behavior |
|---|---|
| Host not running | plugin `OpenFileMapping` fails; `Update`=0, `GetString`="" . Lazily retries on each `Update`, so it connects once the host starts. |
| CLR/LHM init fails in host | host exits non-zero and logs; plugin sees no mapping. |
| Unknown `HWiNFOSensorId` | not in the table; `Update`=0, `GetString`="". |
| Host restarts | plugin's old view is stale-but-valid (no crash); a `lastUpdateTick` watchdog / reconnect is an iteration item. |
| Protocol mismatch | reader rejects (magic/version) and degrades to 0. |

## Build / targets (`Plugin/CMakeLists.txt`)

- `HWiNFO` (thin): `Plugin.cpp` only; links nothing extra (kernel32 default).
  Tiny, .NET-free.
- `lhm_host` (new): `lhm_host.cpp` + `LhmLibClient.cpp` + `SensorMap.cpp`;
  `ole32`/`oleaut32`; `LhmBridge.dll` copied beside it.
- `generate_map` / `test_lhm_lib` unchanged (still reuse `LhmLibClient`).
- `test_plugin` now exercises the thin path; it needs the host running.

## Prototype scope (this iteration)

- Host: loads the map, refreshes every 1 s, writes all mapped sensors. Console
  loop, Ctrl-C to stop.
- Plugin: thin reader.
- Verify (sandbox): host (non-elevated) + `test_plugin` => live GPU/load values
  PASS. Elevated host + example skin => CPU temp too (user runs).

## Roadmap (iterate later)

- Auto-start host via scheduled task (highest privileges) at logon.
- Stale-data detection / reconnect on host restart (`lastUpdateTick` watchdog).
- Per-entry `valid`/`timestamp`; reduce refresh latency; batch `GetValues` in
  `LhmBridge` (currently one reflection call per sensor).
- Optional named-pipe control channel (list sensors, hot-reload map).
- Restrict the mapping ACL beyond the session default if multi-user matters.