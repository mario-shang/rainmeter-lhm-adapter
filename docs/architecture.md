# LHM Adapter — Architecture

## Overview

The LHM Adapter is a Rainmeter plugin DLL that emulates the HWiNFO plugin interface, allowing existing HWiNFO skins to work with LibreHardwareMonitor (LHM) as the data source. It bridges the gap between HWiNFO's numeric sensor ID system and LHM's WMI-based sensor access.

## Architecture Diagram

```
┌─────────────────────────────────────────────────────────────┐
│                     Rainmeter                               │
│  ┌──────────────────────────────────────────────────┐      │
│  │  Skin (.ini)                                      │      │
│  │  Measure=Plugin                                   │      │
│  │  Plugin=HWiNFO.dll  ◄── our adapter DLL           │      │
│  │  HWiNFOSensorId=1234567890                        │      │
│  └──────────────────┬───────────────────────────────┘      │
└─────────────────────┼──────────────────────────────────────┘
                      │
                      ▼
┌─────────────────────────────────────────────────────────────┐
│  HWiNFO.dll (LHM Adapter Plugin)                            │
│                                                             │
│  ┌──────────────┐  ┌──────────────────┐  ┌──────────────┐ │
│  │  Plugin.cpp   │  │   SensorMap      │  │ LhmWmiClient │ │
│  │              │  │                  │  │              │ │
│  │ Initialize() │──▶ LoadFromFile()   │  │ Initialize() │ │
│  │   reads      │  │                  │  │              │ │
│  │   sensor ID  │  │ Lookup(id) ──────▶│ QuerySensor() │ │
│  │   from skin  │  │   returns:        │  │              │ │
│  │              │  │   HardwareType,   │  │ COM/WMI      │ │
│  │ Update()     │  │   HardwareName,   │  │ query to     │ │
│  │   returns    │  │   SensorType,     │  │ LHM namespace│ │
│  │   value      │  │   SensorName      │  │              │ │
│  └──────────────┘  └──────────────────┘  └──────┬───────┘ │
│                                                  │         │
└──────────────────────────────────────────────────┼─────────┘
                                                   │
                                                   ▼
┌─────────────────────────────────────────────────────────────┐
│  LibreHardwareMonitor (LHM)                                 │
│                                                             │
│  WMI Namespace: root\LibreHardwareMonitor                   │
│                                                             │
│  ┌──────────────────┐    ┌────────────────────────────┐    │
│  │  Hardware        │    │  Sensor                    │    │
│  │  ─────────       │    │  ──────                    │    │
│  │  HardwareType    │◄───│  Parent (WMI path)         │    │
│  │  Name            │    │  Name (e.g. "CPU Package") │    │
│  │                  │    │  SensorType (Temperature)  │    │
│  └──────────────────┘    │  Value (float)             │    │
│                          └────────────────────────────┘    │
│                                                             │
│  Data flow:                                                 │
│  LHM kernel driver → WMI provider → COM/WMI query → DLL    │
└─────────────────────────────────────────────────────────────┘
```

## Component Details

### Plugin.cpp — Rainmeter Plugin Interface

Implements the five required Rainmeter plugin exports:

| Function | Purpose |
|----------|---------|
| `Initialize` | Reads `HWiNFOSensorId` and `HWiNFOSensorInstance` from the skin measure. Loads `sensor_map.ini`. Lazily initializes the WMI client. |
| `Update` | Looks up the sensor mapping by ID, queries LHM via WMI, returns the numeric value. Called every `Update` cycle. |
| `Reload` | Re-reads skin config and re-loads `sensor_map.ini` (handles skin refresh). |
| `GetString` | Returns the cached value as a formatted string (e.g. "45.3"). |
| `Finalize` | Cleans up per-measure state. On last measure, shuts down WMI. |

Thread safety: A global mutex protects the measure map, since Rainmeter may call Update from multiple threads.

### SensorMap — INI Configuration Parser

Reads the `sensor_map.ini` file that maps HWiNFO numeric sensor IDs to LHM WMI query parameters.

**File format:**
```ini
[Sensors]
<HWiNFOSensorId> = <HardwareType>|<HardwareName>|<SensorType>|<SensorName>
```

**Key design decisions:**
- Pipe (`|`) as field separator — not used in sensor names
- Empty `HardwareName` matches any hardware name (useful when only one device of a type exists)
- Case-insensitive section header matching (`[sensors]` = `[Sensors]`)
- Comments with `;` or `#`, blank lines ignored
- `LoadFromFile()` clears previous mappings before loading (idempotent reload)

**Storage:**
- Location: `%APPDATA%\Rainmeter\Plugins\LHMAdapter\sensor_map.ini`
- Custom path: Set `LHMAdapterConfig=<path>` in the skin measure section

### LhmWmiClient — WMI COM Client

Queries the LHM WMI namespace using native COM APIs (no .NET dependency).

**WMI namespace:** `root\LibreHardwareMonitor`

**Key methods:**
- `Initialize()` — CoInitializeEx, CoInitializeSecurity, connect to WMI namespace
- `QuerySensorValue(hwType, hwName, sensorType, sensorName)` — WQL query with filtering
- `EnumerateSensors()` — returns all sensors with their hardware context

**WQL query construction:**
```sql
SELECT * FROM Sensor
WHERE SensorType="Temperature" AND Name="CPU Package"
```

Hardware type/name filtering happens in C++ after retrieval (via `__RELPATH` parent parsing), since these are not direct properties on Sensor objects.

**COM lifecycle:**
- Single shared `IWbemServices` connection across all measures
- Initialized lazily on first `Initialize()` call
- Shut down when the last measure is finalized or the DLL unloads

### generate_map.exe — Sensor Scanner Tool

C# console application that scans LHM sensors and generates `sensor_map.ini`.

**Sensor ID generation:** FNV-1a 32-bit hash of the 4-tuple `(HardwareType, HardwareName, SensorType, SensorName)`. This ensures:
- Deterministic IDs — same sensor always gets the same ID
- No dependency on WMI instance paths (which change across reboots)
- Low collision probability (FNV-1a has excellent distribution)

**Output:**
- Sorted by HardwareType → SensorType → SensorName for readability
- Section comments grouping sensors by hardware type
- Header with generation timestamp and installation instructions

## Data Flow (per Update cycle)

```
1. Rainmeter calls Update(measureId)
2. Plugin looks up MeasureData by ID
3. MeasureData has a SensorMapping pointer (loaded at Initialize)
4. SensorMapping contains (hwType, hwName, sensorType, sensorName)
5. LhmWmiClient::QuerySensorValue() is called with these params
6. WMI executes WQL: SELECT * FROM Sensor WHERE SensorType="..." AND Name="..."
7. Results filtered by parent HardwareType/HardwareName (C++ side)
8. Value returned to Rainmeter as double
9. Rainmeter displays value in skin meter
```

## Threading Model

- COM initialized with `COINIT_MULTITHREADED`
- Single `IWbemServices` connection shared across all measures
- `std::mutex` protects the measure map
- WMI queries are not cached between Update cycles (each Update hits WMI)
- Future optimization: cache values with a TTL matching the skin's Update interval

## Known Limitations

1. **WMI query per measure per update** — For skins with many sensors, this means many WMI round-trips. A future optimization could batch all sensor queries into a single `SELECT * FROM Sensor` and filter in memory.

2. **No WMI event subscription** — Currently polling-only. LHM supports WMI events for value changes, which would be more efficient for slow-changing sensors.

3. **Sensor ID stability** — The FNV-1a hash is stable as long as sensor names don't change. LHM sensor names come from hardware drivers and are generally stable, but a driver update could rename sensors.

4. **No sensor value caching** — Each `Update` call hits WMI. For skins with `Update=100` (10x/sec), this could be expensive. Future: add a configurable cache duration.

5. **Parent path parsing** — Hardware type/name extraction from `__RELPATH` strings is fragile. LHM's WMI schema may include direct `HardwareType`/`HardwareName` properties on Sensor objects in future versions.

## Build

**Plugin DLL (C++):**
```bash
cd Plugin
mkdir build && cd build
cmake .. -G "Visual Studio 17 2022" -A x64
cmake --build . --config Release
# Output: build/bin/Release/HWiNFO.dll
```

**Scanner tool (C#):**
```bash
cd Tools/generate_map
dotnet build -c Release
# Or with MSBuild:
msbuild generate_map.csproj /p:Configuration=Release /p:Platform=x64
```

## Installation

1. Build or download `HWiNFO.dll`
2. Copy `HWiNFO.dll` to `%APPDATA%\Rainmeter\Plugins\`
3. Run `generate_map.exe` to create `sensor_map.ini`
4. Copy `sensor_map.ini` to `%APPDATA%\Rainmeter\Plugins\LHMAdapter\`
5. Load your existing HWiNFO skin in Rainmeter — it should now read from LHM
