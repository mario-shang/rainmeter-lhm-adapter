// LHM Sensor Map Generator
//
// Scans the LibreHardwareMonitor WMI namespace and generates a sensor_map.ini
// file that maps HWiNFO-compatible numeric sensor IDs to LHM WMI query parameters.
//
// Usage:
//   generate_map.exe [output_path]
//
//   If output_path is omitted, writes to "sensor_map.ini" in the current directory.
//   After generation, copy this file to:
//     %APPDATA%\Rainmeter\Plugins\LHMAdapter\sensor_map.ini
//
// How sensor IDs are generated:
//   Each sensor is identified by a 4-tuple:
//     (HardwareType, HardwareName, SensorType, SensorName)
//   The ID is a 32-bit FNV-1a hash of this tuple, ensuring deterministic IDs
//   that are stable across reboots (since they don't depend on WMI instance paths).

using System;
using System.Collections.Generic;
using System.IO;
using System.Management;
using System.Security.Cryptography;
using System.Text;

namespace LHMAdapter.Tools
{
    class Program
    {
        // ─── Entry Point ────────────────────────────────────────────────

        static int Main(string[] args)
        {
            string outputPath = args.Length > 0 ? args[0] : "sensor_map.ini";

            Console.WriteLine("LHM Sensor Map Generator");
            Console.WriteLine("=========================");
            Console.WriteLine();

            // Check if LHM WMI namespace is available
            if (!IsLhmAvailable())
            {
                Console.Error.WriteLine(
                    "ERROR: LibreHardwareMonitor WMI namespace not found.\n" +
                    "Please ensure LHM is running and try again.\n" +
                    "Expected namespace: root\\LibreHardwareMonitor (or root\\OpenHardwareMonitor)\n" +
                    "Note: LHM must be run as Administrator to expose WMI data.");
                return 1;
            }

            Console.WriteLine("Scanning LHM sensors via WMI...");
            var sensors = EnumerateSensors();

            if (sensors.Count == 0)
            {
                Console.Error.WriteLine(
                    "WARNING: No sensors found in LHM WMI namespace.\n" +
                    "This may mean LHM is not detecting any hardware sensors,\n" +
                    "or the WMI provider is not fully initialized.");
                return 1;
            }

            Console.WriteLine($"Found {sensors.Count} sensors.");
            Console.WriteLine();

            // Display sensor list
            Console.WriteLine("Sensor List:");
            Console.WriteLine("------------");
            foreach (var sensor in sensors)
            {
                Console.WriteLine(
                    $"  [{sensor.HardwareType}] {sensor.HardwareName} " +
                    $"— {sensor.SensorType}: {sensor.SensorName} " +
                    $"(ID: {sensor.Id})");
            }
            Console.WriteLine();

            // Generate INI file
            WriteSensorMap(outputPath, sensors);
            Console.WriteLine($"Sensor map written to: {Path.GetFullPath(outputPath)}");
            Console.WriteLine();
            Console.WriteLine("Next steps:");
            Console.WriteLine($"  1. Review the generated {outputPath}");
            Console.WriteLine("  2. Copy it to: %APPDATA%\\Rainmeter\\Plugins\\LHMAdapter\\sensor_map.ini");
            Console.WriteLine("  3. Load your HWiNFO skin in Rainmeter");

            return 0;
        }

        // ─── Sensor Data Structure ───────────────────────────────────────

        struct SensorEntry
        {
            public uint Id;
            public string HardwareType;
            public string HardwareName;
            public string SensorType;
            public string SensorName;

            public string ToIniLine()
            {
                return $"{Id} = {HardwareType}|{HardwareName}|{SensorType}|{SensorName}";
            }
        }

        // ─── FNV-1a Hash (32-bit) ────────────────────────────────────────

        /// <summary>
        /// Compute a deterministic 32-bit hash from a sensor's identifying tuple.
        /// Uses FNV-1a algorithm for good distribution.
        /// </summary>
        static uint ComputeSensorId(string hardwareType, string hardwareName,
                                    string sensorType, string sensorName)
        {
            const uint FNV_PRIME = 16777619;
            const uint FNV_OFFSET = 2166136261;

            uint hash = FNV_OFFSET;

            void HashString(string s)
            {
                // Use ordinal (case-sensitive) for deterministic results
                foreach (char c in s)
                {
                    hash ^= (byte)(c & 0xFF);
                    hash *= FNV_PRIME;
                    // Also hash the high byte for Unicode characters
                    hash ^= (byte)((c >> 8) & 0xFF);
                    hash *= FNV_PRIME;
                }
                // Add a separator so ("AB", "C") != ("A", "BC")
                hash ^= 0xFF;
                hash *= FNV_PRIME;
            }

            HashString(hardwareType);
            HashString(hardwareName);
            HashString(sensorType);
            HashString(sensorName);

            return hash;
        }

        // ─── WMI Helpers ─────────────────────────────────────────────────

        static bool IsLhmAvailable()
        {
            // Try both common namespace names
            string[] namespaces = {
                @"root\LibreHardwareMonitor",
                @"root\OpenHardwareMonitor"
            };

            foreach (var ns in namespaces)
            {
                try
                {
                    using (var searcher = new ManagementObjectSearcher(
                        ns, "SELECT * FROM Sensor"))
                    {
                        // Just test connectivity — don't enumerate yet
                        var scope = searcher.Scope;
                        scope.Connect();
                        return true;
                    }
                }
                catch (ManagementException)
                {
                    // Namespace not found — try next
                }
                catch (UnauthorizedAccessException)
                {
                    Console.Error.WriteLine(
                        $"WARNING: Access denied to {ns}. Try running as Administrator.");
                }
            }

            return false;
        }

        static List<SensorEntry> EnumerateSensors()
        {
            var sensors = new List<SensorEntry>();
            var seenIds = new HashSet<uint>(); // detect hash collisions

            // Try both namespace names
            string[] namespaces = {
                @"root\LibreHardwareMonitor",
                @"root\OpenHardwareMonitor"
            };

            ManagementScope scope = null;

            foreach (var ns in namespaces)
            {
                try
                {
                    scope = new ManagementScope(ns);
                    scope.Connect();
                    break;
                }
                catch (ManagementException)
                {
                    continue;
                }
            }

            if (scope == null || !scope.IsConnected)
            {
                return sensors;
            }

            // Query all sensors
            // LHM Sensor WMI class properties:
            //   Name        — sensor name (e.g. "CPU Package")
            //   SensorType  — sensor type (e.g. "Temperature", "Load", "Fan")
            //   Value       — current reading (float)
            //   Identifier  — unique sensor identifier
            //   Parent      — WMI path to parent hardware node
            //
            // To get HardwareType and HardwareName, we need to query the parent
            // Hardware objects. We'll do this by also querying Hardware objects
            // and building a lookup by their WMI path.

            // First, build a hardware lookup
            var hardwareMap = new Dictionary<string, (string type, string name)>();

            try
            {
                var hwQuery = new ObjectQuery("SELECT * FROM Hardware");
                using (var hwSearcher = new ManagementObjectSearcher(scope, hwQuery))
                {
                    foreach (ManagementObject hw in hwSearcher.Get())
                    {
                        try
                        {
                            string hwPath = hw.Path?.Path ?? "";
                            string hwType = hw["HardwareType"]?.ToString() ?? "";
                            string hwName = hw["Name"]?.ToString() ?? "";

                            if (!string.IsNullOrEmpty(hwPath))
                            {
                                hardwareMap[hwPath] = (hwType, hwName);
                            }
                        }
                        catch (ManagementException)
                        {
                            // Skip hardware objects that throw on property access
                        }
                    }
                }
            }
            catch (ManagementException ex)
            {
                Console.Error.WriteLine($"Warning: Could not query Hardware objects: {ex.Message}");
            }

            // Now query all sensors
            try
            {
                var sensorQuery = new ObjectQuery("SELECT * FROM Sensor");
                using (var sensorSearcher = new ManagementObjectSearcher(scope, sensorQuery))
                {
                    foreach (ManagementObject sensor in sensorSearcher.Get())
                    {
                        try
                        {
                            string sensorName = sensor["Name"]?.ToString() ?? "";
                            string sensorType = sensor["SensorType"]?.ToString() ?? "";
                            string parentPath = sensor["Parent"]?.ToString() ?? "";

                            // Skip sensors with missing data
                            if (string.IsNullOrEmpty(sensorName) ||
                                string.IsNullOrEmpty(sensorType))
                            {
                                continue;
                            }

                            // Look up hardware info from parent
                            string hwType = "Unknown";
                            string hwName = "Unknown";

                            if (!string.IsNullOrEmpty(parentPath) &&
                                hardwareMap.TryGetValue(parentPath, out var hwInfo))
                            {
                                hwType = hwInfo.type;
                                hwName = hwInfo.name;
                            }

                            // Generate sensor ID
                            uint id = ComputeSensorId(hwType, hwName, sensorType, sensorName);

                            // Handle hash collisions (very unlikely with FNV-1a + 4 fields)
                            if (seenIds.Contains(id))
                            {
                                Console.Error.WriteLine(
                                    $"WARNING: Hash collision for sensor ID {id}. " +
                                    $"Skipping: {hwType}/{hwName}/{sensorType}/{sensorName}");
                                continue;
                            }
                            seenIds.Add(id);

                            sensors.Add(new SensorEntry
                            {
                                Id = id,
                                HardwareType = hwType,
                                HardwareName = hwName,
                                SensorType = sensorType,
                                SensorName = sensorName
                            });
                        }
                        catch (ManagementException)
                        {
                            // Skip sensors that throw on property access
                        }
                    }
                }
            }
            catch (ManagementException ex)
            {
                Console.Error.WriteLine($"Error querying sensors: {ex.Message}");
            }

            // Sort by hardware type, then sensor type, then sensor name for readability
            sensors.Sort((a, b) =>
            {
                int cmp = string.Compare(a.HardwareType, b.HardwareType,
                    StringComparison.OrdinalIgnoreCase);
                if (cmp != 0) return cmp;
                cmp = string.Compare(a.SensorType, b.SensorType,
                    StringComparison.OrdinalIgnoreCase);
                if (cmp != 0) return cmp;
                return string.Compare(a.SensorName, b.SensorName,
                    StringComparison.OrdinalIgnoreCase);
            });

            return sensors;
        }

        // ─── INI Writer ──────────────────────────────────────────────────

        static void WriteSensorMap(string path, List<SensorEntry> sensors)
        {
            var sb = new StringBuilder();

            sb.AppendLine("; LHM Sensor Map for Rainmeter HWiNFO Adapter");
            sb.AppendLine($"; Generated: {DateTime.Now:yyyy-MM-dd HH:mm:ss}");
            sb.AppendLine($"; Total sensors: {sensors.Count}");
            sb.AppendLine(";");
            sb.AppendLine("; Format:");
            sb.AppendLine(";   <HWiNFOSensorId> = <HardwareType>|<HardwareName>|<SensorType>|<SensorName>");
            sb.AppendLine(";");
            sb.AppendLine("; Copy this file to:");
            sb.AppendLine(";   %APPDATA%\\Rainmeter\\Plugins\\LHMAdapter\\sensor_map.ini");
            sb.AppendLine(";");
            sb.AppendLine("[Sensors]");

            string lastHardwareType = "";
            foreach (var sensor in sensors)
            {
                // Add section comments for readability
                if (!string.Equals(sensor.HardwareType, lastHardwareType,
                    StringComparison.OrdinalIgnoreCase))
                {
                    lastHardwareType = sensor.HardwareType;
                    sb.AppendLine();
                    sb.AppendLine($"; ── {sensor.HardwareType} ──");
                }

                sb.AppendLine(sensor.ToIniLine());
            }

            File.WriteAllText(path, sb.ToString());
        }
    }
}
