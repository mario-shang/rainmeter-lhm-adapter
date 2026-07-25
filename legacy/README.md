# Legacy (archived)

The earlier "thin `HWiNFO.dll` Rainmeter plugin + `sensor_map.ini`" emulation
path. Superseded: `lhm_host` now enumerates LHM directly and exposes data via
shared memory + the VSB registry (see the repo root `README.md`). These files
are kept for reference and **are not built** by `build.ps1`.

Contents:

- `Plugin.cpp`, `RainmeterPluginApi.h` -- the thin native Rainmeter plugin DLL
  (`HWiNFO.dll`) that read the host's shared memory by id.
- `SensorMap.cpp` / `.h`, `sensor_map.ini` -- the id -> 4-tuple mapping (FNV-1a).
- `generate_map.cpp` -- generated `sensor_map.ini` from an LHM enumeration.
- `test_plugin.cpp`, `test_sensor_map.cpp` -- tests for the above.
- `install.ps1`, `show_example.ps1`, `phase3_verify.ps1` -- install/verify scripts.
- `parse_dump.py`, `resolve_dump.py` -- dev probes.
- `Skins/example/example.ini` -- example Rainmeter skin.