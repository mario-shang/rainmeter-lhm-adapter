# LHM Sensor Map Generator (Python, Phase 2)
#
# Scans LibreHardwareMonitor by loading LibreHardwareMonitorLib.dll directly
# via pythonnet (.NET Framework interop) -- no WMI, no separate LHM process.
# Generates sensor_map.ini mapping HWiNFO-compatible numeric sensor IDs to the
# (HardwareType, HardwareName, SensorType, SensorName) tuples the plugin's
# LhmBridge matches against.
#
# Requirements:
#   pip install pythonnet
#   LibreHardwareMonitorLib.dll at LHM_LIB_PATH (env) or the default install
#   path C:\Program Files\LibreHardwareMonitor.
#
# Usage:
#   python generate_map.py [output_path]
#   If output_path is omitted, writes sensor_map.ini in the current directory.
#   Copy the generated file to:
#     %APPDATA%\Rainmeter\Plugins\LHMAdapter\sensor_map.ini
#
# Sensor IDs are FNV-1a 32-bit hashes of "<hw_type>|<hw_name>|<sensor_type>|<sensor_name>"
# (UTF-8). This is unchanged from Phase 1 so existing skins keep working.

import os
import sys
from datetime import datetime

DEFAULT_LHM_DLL = r"C:\Program Files\LibreHardwareMonitor\LibreHardwareMonitorLib.dll"


def fnv1a_32(data: str) -> int:
    FNV_OFFSET = 0x811c9dc5
    FNV_PRIME = 0x01000193
    h = FNV_OFFSET
    for b in data.encode("utf-8"):
        h ^= b
        h = (h * FNV_PRIME) & 0xFFFFFFFF
    return h


def compute_sensor_id(hw_type: str, hw_name: str, sensor_type: str, sensor_name: str) -> int:
    """Deterministic 32-bit sensor ID (FNV-1a) of the pipe-separated tuple."""
    combined = f"{hw_type}|{hw_name}|{sensor_type}|{sensor_name}"
    return fnv1a_32(combined)


def find_lhm_dll() -> str:
    env = os.environ.get("LHM_LIB_PATH", "")
    if env and os.path.isfile(env):
        return env
    if os.path.isfile(DEFAULT_LHM_DLL):
        return DEFAULT_LHM_DLL
    alt = r"C:\Program Files (x86)\LibreHardwareMonitor\LibreHardwareMonitorLib.dll"
    if os.path.isfile(alt):
        return alt
    return ""


def enumerate_sensors(lhm_dll: str):
    """Load LHM via pythonnet and return a list of sensor dicts."""
    # pythonnet 3.x: explicitly select the .NET Framework runtime BEFORE
    # importing clr, so the .NET Framework 4.7.2 LHM assembly loads cleanly.
    try:
        import pythonnet
        pythonnet.load("netfx")
    except Exception:
        pass  # pythonnet 2.x or runtime already selected -> import clr below

    import clr

    # AddReference with a full path uses Assembly.LoadFrom, whose load-from
    # context probes the assembly's directory for LHM's own dependencies
    # (System.Collections.Immutable, HidSharp, ...).
    clr.AddReference(lhm_dll)

    from LibreHardwareMonitor.Hardware import Computer

    computer = Computer()
    computer.IsCpuEnabled = True
    computer.IsGpuEnabled = True
    computer.IsMotherboardEnabled = True
    computer.IsControllerEnabled = True
    computer.IsStorageEnabled = True
    computer.IsNetworkEnabled = True
    computer.IsMemoryEnabled = True
    computer.IsBatteryEnabled = True
    computer.IsPsuEnabled = True
    computer.IsPowerMonitorEnabled = True
    computer.Open()

    sensors = []
    seen_ids = set()

    def visit(hw):
        try:
            hw.Update()
        except Exception:
            pass
        hw_type = str(hw.HardwareType)   # enum ToString, e.g. "Cpu", "GpuNvidia"
        hw_name = str(hw.Name)
        for s in hw.Sensors:
            try:
                sensor_type = str(s.SensorType)  # e.g. "Temperature", "Load"
                sensor_name = str(s.Name)
            except Exception:
                continue
            if not sensor_name or not sensor_type:
                continue
            sid = compute_sensor_id(hw_type, hw_name, sensor_type, sensor_name)
            if sid in seen_ids:
                print(f"WARNING: hash collision for ID {sid}: "
                      f"{hw_type}/{hw_name}/{sensor_type}/{sensor_name}")
                continue
            seen_ids.add(sid)
            sensors.append({
                "id": sid,
                "hw_type": hw_type,
                "hw_name": hw_name,
                "sensor_type": sensor_type,
                "sensor_name": sensor_name,
            })
        for sub in hw.SubHardware:
            visit(sub)

    for hw in computer.Hardware:
        visit(hw)

    try:
        computer.Close()
    except Exception:
        pass

    sensors.sort(key=lambda s: (
        s["hw_type"].lower(),
        s["sensor_type"].lower(),
        s["sensor_name"].lower(),
    ))
    return sensors


def write_sensor_map(path: str, sensors: list):
    lines = []
    lines.append("; LHM Sensor Map for Rainmeter HWiNFO Adapter (Phase 2: direct library)")
    lines.append(f"; Generated: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    lines.append(f"; Total sensors: {len(sensors)}")
    lines.append(";")
    lines.append("; Format:")
    lines.append(";   <HWiNFOSensorId> = <HardwareType>|<HardwareName>|<SensorType>|<SensorName>")
    lines.append(";")
    lines.append("; Copy this file to:")
    lines.append(";   %APPDATA%\\Rainmeter\\Plugins\\LHMAdapter\\sensor_map.ini")
    lines.append(";")
    lines.append("[Sensors]")

    last_hw = ""
    for s in sensors:
        if s["hw_type"] != last_hw:
            last_hw = s["hw_type"]
            lines.append("")
            lines.append(f"; --- {s['hw_type']} ---")
        lines.append(f"{s['id']} = {s['hw_type']}|{s['hw_name']}|{s['sensor_type']}|{s['sensor_name']}")

    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def main():
    output_path = sys.argv[1] if len(sys.argv) > 1 else "sensor_map.ini"

    print("LHM Sensor Map Generator (Python, pythonnet)")
    print("============================================")
    print()

    lhm_dll = find_lhm_dll()
    if not lhm_dll:
        print("ERROR: LibreHardwareMonitorLib.dll not found.")
        print("Set LHM_LIB_PATH to its full path, or install LHM at the default location.")
        return 1
    print(f"Using LHM library: {lhm_dll}")

    try:
        sensors = enumerate_sensors(lhm_dll)
    except Exception as e:
        print(f"ERROR enumerating sensors: {type(e).__name__}: {e}")
        print("Hint: 'pip install pythonnet'. Loading LHM may require running as")
        print("Administrator for CPU/temperature sensors (kernel driver access).")
        return 2

    if not sensors:
        print("WARNING: no sensors found. Is LHM detecting hardware? Some sensors")
        print("require Administrator privileges (kernel driver).")
        return 1

    print(f"Found {len(sensors)} sensors.")
    print()
    print("Sensor List:")
    print("------------")
    for s in sensors:
        print(f"  [{s['hw_type']}] {s['hw_name']} - {s['sensor_type']}: "
              f"{s['sensor_name']} (ID: {s['id']})")
    print()

    write_sensor_map(output_path, sensors)
    print(f"Sensor map written to: {os.path.abspath(output_path)}")
    print()
    print("Next steps:")
    print("  1. Review the generated sensor_map.ini")
    print("  2. Copy it to: %APPDATA%\\Rainmeter\\Plugins\\LHMAdapter\\sensor_map.ini")
    print("  3. Make sure LhmBridge.dll sits beside HWiNFO.dll in the Rainmeter")
    print("     plugins folder, then load your HWiNFO skin in Rainmeter.")
    return 0


if __name__ == "__main__":
    sys.exit(main())