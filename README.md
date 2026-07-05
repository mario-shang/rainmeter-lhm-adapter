# Rainmeter LHM Adapter

A Rainmeter plugin that bridges HWiNFO skin compatibility with LibreHardwareMonitor (LHM) as the data source.

## Why?

- HWiNFO 7.0+ moved Shared Memory support behind a paid Pro license
- LibreHardwareMonitor is the free, open-source alternative
- Existing Rainmeter skins (197+) are written for HWiNFO's plugin interface
- This adapter lets all HWiNFO skins work with LHM — zero skin modification needed

## How It Works

```
HWiNFO Skin (unchanged)
    ↓ HWiNFOSensorId=1234567890
LHM Adapter DLL (this project)
    ↓ reads sensor_map.ini for ID→LHM mapping
    ↓ WMI query to LibreHardwareMonitor namespace
LHM (running in background)
    ↓ returns sensor value
Adapter returns value to Rainmeter
```

## License

GPL-2.0 (compatible with Rainmeter)
