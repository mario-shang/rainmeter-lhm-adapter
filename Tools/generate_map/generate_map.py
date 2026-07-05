# LHM Sensor Map Generator (Python)
#
# Scans LibreHardwareMonitor WMI namespace and generates sensor_map.ini.
# Uses win32com for WMI access -- no .NET dependency.
#
# Usage:
#   python generate_map.py [output_path]
#
#   If output_path omitted, writes to sensor_map.ini in current directory.
#   Copy the generated file to:
#     %APPDATA%\Rainmeter\Plugins\LHMAdapter\sensor_map.ini

import sys
import os
from datetime import datetime

# FNV-1a 32-bit hash -- must match C# implementation exactly
def fnv1a_32(data: str) -> int:
    FNV_OFFSET = 0x811c9dc5
    FNV_PRIME = 0x01000193
    h = FNV_OFFSET
    # Encode as UTF-8 bytes for consistent hashing
    for b in data.encode('utf-8'):
        h ^= b
        h = (h * FNV_PRIME) & 0xFFFFFFFF
    return h

def compute_sensor_id(hw_type: str, hw_name: str, sensor_type: str, sensor_name: str) -> int:
    """Compute deterministic 32-bit sensor ID from 4-tuple using FNV-1a."""
    # Use pipe separator between fields (pipe is not used in sensor names)
    combined = f"{hw_type}|{hw_name}|{sensor_type}|{sensor_name}"
    return fnv1a_32(combined)

def check_lhm_available() -> bool:
    """Check if LHM WMI namespace is accessible."""
    try:
        import win32com.client
        locator = win32com.client.Dispatch("WbemScripting.SWbemLocator")
        # Try both possible namespaces
        for ns in ["root\\LibreHardwareMonitor", "root\\OpenHardwareMonitor"]:
            try:
                locator.ConnectServer(".", ns)
                return True
            except Exception:
                continue
        return False
    except ImportError:
        print("ERROR: win32com not available. Install: pip install pywin32")
        return False

def enumerate_sensors():
    """Enumerate all sensors from LHM WMI namespace, returns list of dicts."""
    import win32com.client

    locator = win32com.client.Dispatch("WbemScripting.SWbemLocator")

    # Try both namespaces
    wmi_service = None
    for ns in ["root\\LibreHardwareMonitor", "root\\OpenHardwareMonitor"]:
        try:
            wmi_service = locator.ConnectServer(".", ns)
            break
        except Exception:
            continue

    if wmi_service is None:
        raise RuntimeError("Cannot connect to LHM WMI namespace")

    # Step 1: Build hardware map (__PATH -> (HardwareType, Name))
    hardware_map = {}
    try:
        hw_objects = wmi_service.ExecQuery("SELECT * FROM Hardware")
        for hw in hw_objects:
            hw_path = hw.Properties_("__PATH").Value or ""
            hw_type = hw.Properties_("HardwareType").Value or "Unknown"
            hw_name = hw.Properties_("Name").Value or ""
            if hw_path:
                hardware_map[hw_path] = (hw_type, hw_name)
    except Exception as e:
        print(f"Warning: Could not enumerate Hardware: {e}")

    # Step 2: Enumerate sensors and look up hardware info
    sensors = []
    seen_ids = set()

    try:
        sensor_objects = wmi_service.ExecQuery("SELECT * FROM Sensor")
        for sensor in sensor_objects:
            try:
                sensor_type = sensor.Properties_("SensorType").Value or ""
                sensor_name = sensor.Properties_("Name").Value or ""
                parent_path = sensor.Properties_("Parent").Value or ""

                if not sensor_name or not sensor_type:
                    continue

                # Look up hardware info
                hw_type = "Unknown"
                hw_name = "Unknown"
                if parent_path and parent_path in hardware_map:
                    hw_type, hw_name = hardware_map[parent_path]

                # Generate sensor ID
                sid = compute_sensor_id(hw_type, hw_name, sensor_type, sensor_name)

                if sid in seen_ids:
                    print(f"WARNING: Hash collision for ID {sid}: "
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
            except Exception:
                # Skip sensors that throw on property access
                continue
    except Exception as e:
        print(f"Error querying sensors: {e}")

    # Sort by hardware type, sensor type, sensor name
    sensors.sort(key=lambda s: (
        s["hw_type"].lower(),
        s["sensor_type"].lower(),
        s["sensor_name"].lower()
    ))

    return sensors

def write_sensor_map(path: str, sensors: list):
    """Write sensor_map.ini file."""
    lines = []
    lines.append("; LHM Sensor Map for Rainmeter HWiNFO Adapter")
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

    print("LHM Sensor Map Generator (Python)")
    print("==================================")
    print()

    if not check_lhm_available():
        print("ERROR: LibreHardwareMonitor WMI namespace not found.")
        print("Please ensure LHM is running as Administrator.")
        print("Expected namespace: root\\LibreHardwareMonitor (or root\\OpenHardwareMonitor)")
        return 1

    print("Scanning LHM sensors via WMI...")
    sensors = enumerate_sensors()

    if not sensors:
        print("WARNING: No sensors found. Is LHM detecting hardware correctly?")
        return 1

    print(f"Found {len(sensors)} sensors.")
    print()
    print("Sensor List:")
    print("------------")
    for s in sensors:
        print(f"  [{s['hw_type']}] {s['hw_name']} - {s['sensor_type']}: {s['sensor_name']} (ID: {s['id']})")
    print()

    write_sensor_map(output_path, sensors)
    print(f"Sensor map written to: {os.path.abspath(output_path)}")
    print()
    print("Next steps:")
    print("  1. Review the generated sensor_map.ini")
    print("  2. Copy it to: %APPDATA%\\Rainmeter\\Plugins\\LHMAdapter\\sensor_map.ini")
    print("  3. Load your HWiNFO skin in Rainmeter")

    return 0

if __name__ == "__main__":
    sys.exit(main())
