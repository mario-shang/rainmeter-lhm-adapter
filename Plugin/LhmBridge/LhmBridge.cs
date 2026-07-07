// LhmBridge -- managed bridge between the native Rainmeter plugin and
// LibreHardwareMonitorLib.dll.
//
// The native plugin hosts the CLR, loads this assembly via
// AppDomain.CreateInstanceFrom, and calls instance methods through
// reflection (System.Type.InvokeMember). All interop with the LHM library
// is implemented here in managed code, so the native side only marshals
// strings and doubles.
//
// Dependency resolution: LibreHardwareMonitorLib.dll and its satellite
// assemblies live in the LHM install directory, which is NOT on the default
// probing path of the host process. The static constructor installs an
// AssemblyResolve handler that loads any missing assembly from the directory
// recorded by Configure().
//
// IMPORTANT ordering: Configure() (which records the LHM directory) MUST be
// called before Initialize(). Initialize references the Computer type, so
// JIT-compiling it triggers resolution of LibreHardwareMonitorLib -- and the
// AssemblyResolve handler needs the directory first. Configure references only
// mscorlib, so it JITs without LHM. (Setting the directory inside Initialize
// would be too late: the JIT runs before the method body.)

using System;
using System.IO;
using System.Reflection;
using System.Runtime.ExceptionServices;
using System.Security;
using System.Text;
using System.Threading;
using LibreHardwareMonitor.Hardware;

namespace LhmAdapter
{
    public class Bridge
    {
        // Directory containing LibreHardwareMonitorLib.dll and its deps.
        private static string s_lhmDir;

        // Last outcome / diagnostics, surfaced via GetLastError().
        private static string s_lastError = "";

        private Computer _computer;
        private readonly object _lock = new object();
        private DateTime _lastUpdateUtc = DateTime.MinValue;

        // Refresh at most this often; Rainmeter's default update interval is
        // 1000 ms, so a 250 ms ceiling keeps values fresh without hammering
        // the hardware between measures in the same update cycle.
        private static readonly TimeSpan RefreshInterval =
            TimeSpan.FromMilliseconds(250);

        static Bridge()
        {
            AppDomain.CurrentDomain.AssemblyResolve += OnAssemblyResolve;
            AppDomain.CurrentDomain.UnhandledException += OnUnhandledException;
        }

        // Last-resort breadcrumb: if any managed exception goes unhandled
        // (including a Corrupted State Exception that escapes the per-method
        // guards below), record it so GetLastError() can surface it. This cannot
        // keep the process alive, only aid diagnosis.
        private static void OnUnhandledException(object sender, UnhandledExceptionEventArgs e)
        {
            try
            {
                Exception ex = (e != null) ? e.ExceptionObject as Exception : null;
                s_lastError = "UNHANDLED " + (ex != null ? ex.ToString()
                                                : (e != null ? e.ToString() : "?"));
            }
            catch { }
        }
        private static Assembly OnAssemblyResolve(object sender, ResolveEventArgs args)
        {
            try
            {
                string simpleName = new AssemblyName(args.Name).Name;
                if (string.IsNullOrEmpty(s_lhmDir))
                    return null;
                // Skip satellite resource assemblies; they are not needed.
                if (simpleName.EndsWith(".resources", StringComparison.OrdinalIgnoreCase))
                    return null;
                string path = Path.Combine(s_lhmDir, simpleName + ".dll");
                if (File.Exists(path))
                    return Assembly.LoadFrom(path);
            }
            catch
            {
                // Swallow; returning null lets the runtime continue binding.
            }
            return null;
        }

        // Record the LHM install directory so the AssemblyResolve handler can
        // locate LibreHardwareMonitorLib and its dependencies. Must be called
        // before Initialize(). lhmLibPath is the full path to
        // LibreHardwareMonitorLib.dll.
        public void Configure(string lhmLibPath)
        {
            s_lhmDir = Path.GetDirectoryName(lhmLibPath);
            s_lastError = "CONFIGURED dir=" + s_lhmDir;
        }

        // Open the LHM Computer against all hardware groups. Requires a prior
        // Configure(). Returns true on success; on failure GetLastError()
        // describes the exception.
        [HandleProcessCorruptedStateExceptions]
        [SecurityCritical]
        public bool Initialize()
        {
            string step = "start";
            try
            {
                step = "new Computer";
                _computer = new Computer();
                _computer.IsCpuEnabled = true;
                _computer.IsGpuEnabled = true;
                _computer.IsMotherboardEnabled = true;
                _computer.IsControllerEnabled = true;
                _computer.IsStorageEnabled = true;
                _computer.IsNetworkEnabled = true;
                _computer.IsMemoryEnabled = true;
                _computer.IsBatteryEnabled = true;
                _computer.IsPsuEnabled = true;
                _computer.IsPowerMonitorEnabled = true;
                step = "Open";
                _computer.Open();
                s_lastError = "OK";
                return true;
            }
            catch (Exception ex)
            {
                _computer = null;
                s_lastError = "FAILED at [" + step + "] " + ex.ToString();
                return false;
            }
        }

        // Returns the last Initialize outcome for diagnostics.
        public string GetLastError()
        {
            return s_lastError;
        }

        // Force a refresh of all hardware readings, ignoring the staleness
        // ceiling. Exposed for completeness; GetValue refreshes on demand.
        public void Update()
        {
            lock (_lock)
            {
                UpdateAllLocked();
                _lastUpdateUtc = DateTime.UtcNow;
            }
        }

        private void EnsureUpdated()
        {
            if ((DateTime.UtcNow - _lastUpdateUtc) < RefreshInterval)
                return;
            lock (_lock)
            {
                if ((DateTime.UtcNow - _lastUpdateUtc) < RefreshInterval)
                    return;
                UpdateAllLocked();
                _lastUpdateUtc = DateTime.UtcNow;
            }
        }

        private void UpdateAllLocked()
        {
            if (_computer == null)
                return;
            foreach (IHardware hw in _computer.Hardware)
            {
                UpdateHardwareLocked(hw);
            }
        }

        private void UpdateHardwareLocked(IHardware hw)
        {
            try
            {
                hw.Update();
            }
            catch
            {
                // A single hardware failing to update should not abort the rest.
            }
            foreach (IHardware sub in hw.SubHardware)
            {
                UpdateHardwareLocked(sub);
            }
        }

        // Query a single sensor value by matching HardwareType, HardwareName,
        // SensorType and SensorName. Empty HardwareType/HardwareName act as
        // wildcards (matches the legacy WMI client semantics). Returns 0.0 if
        // the sensor is not found or has no current reading.
        [HandleProcessCorruptedStateExceptions]
        [SecurityCritical]
        public double GetValue(string hardwareType, string hardwareName,
                               string sensorType, string sensorName)
        {
            try
            {
                if (_computer == null)
                    return 0.0;
                EnsureUpdated();
                lock (_lock)
                {
                    foreach (IHardware hw in _computer.Hardware)
                    {
                        double v = FindInHardwareLocked(hw, hardwareType, hardwareName,
                                                         sensorType, sensorName);
                        if (!double.IsNaN(v))
                            return v;
                    }
                }
                return 0.0;
            }
            catch (Exception ex)
            {
                // Never let a managed exception (incl. CSE) escape to the native
                // host and crash Rainmeter -- the MTA worker is the real fix; this
                // is defense in depth. Returns the safe default 0.0.
                s_lastError = "GetValue FAILED " + ex.ToString();
                return 0.0;
            }
        }

        // Depth-first search. A sensor is owned by the hardware it appears on;
        // matching uses that hardware's own HardwareType/Name so subhardware
        // (e.g. a SuperIO under a Motherboard) is identified by its own type,
        // not its parent's. Returns NaN when no match is found on this branch.
        private double FindInHardwareLocked(IHardware hw, string hardwareType,
                                            string hardwareName, string sensorType,
                                            string sensorName)
        {
            bool typeMatches = string.IsNullOrEmpty(hardwareType) ||
                string.Equals(hw.HardwareType.ToString(), hardwareType,
                              StringComparison.OrdinalIgnoreCase);
            bool nameMatches = string.IsNullOrEmpty(hardwareName) ||
                string.Equals(hw.Name, hardwareName,
                              StringComparison.OrdinalIgnoreCase);

            if (typeMatches && nameMatches)
            {
                foreach (ISensor s in hw.Sensors)
                {
                    if (string.Equals(s.SensorType.ToString(), sensorType,
                                       StringComparison.OrdinalIgnoreCase) &&
                        string.Equals(s.Name, sensorName,
                                       StringComparison.OrdinalIgnoreCase))
                    {
                        return s.Value.HasValue ? (double)s.Value.Value : 0.0;
                    }
                }
            }

            foreach (IHardware sub in hw.SubHardware)
            {
                double v = FindInHardwareLocked(sub, hardwareType, hardwareName,
                                                sensorType, sensorName);
                if (!double.IsNaN(v))
                    return v;
            }
            return double.NaN;
        }

        // Enumerate every sensor exposed by the opened Computer tree and return
        // a newline-separated list of pipe-separated tuples:
        //   <HardwareType>|<HardwareName>|<SensorType>|<SensorName>
        // (one per line, no trailing newline). The native generate_map tool
        // hashes each tuple (FNV-1a, UTF-8) into a HWiNFO sensor ID and writes
        // sensor_map.ini. This walks the SAME DFS as FindInHardwareLocked, so
        // the tuples exactly match what GetValue() matches a sensor against (a
        // sensor is owned by -- and identified by -- its own hardware, not its
        // parent). Sensors with an empty type or name are skipped (they cannot
        // be matched meaningfully). Returns "" when not initialized.
        [HandleProcessCorruptedStateExceptions]
        [SecurityCritical]
        public string ListSensors()
        {
            try
            {
                var sb = new StringBuilder();
                if (_computer == null)
                    return "";
                lock (_lock)
                {
                    bool first = true;
                    foreach (IHardware hw in _computer.Hardware)
                    {
                        AppendSensorsLocked(sb, hw, ref first);
                    }
                }
                return sb.ToString();
            }
            catch (Exception ex)
            {
                s_lastError = "ListSensors FAILED " + ex.ToString();
                return "";
            }
        }

        private void AppendSensorsLocked(StringBuilder sb, IHardware hw,
                                         ref bool first)
        {
            string hwType = hw.HardwareType.ToString();
            string hwName = hw.Name ?? "";
            foreach (ISensor s in hw.Sensors)
            {
                string sensorType = s.SensorType.ToString();
                string sensorName = s.Name ?? "";
                if (string.IsNullOrEmpty(sensorType) ||
                    string.IsNullOrEmpty(sensorName))
                    continue;
                if (!first)
                    sb.Append('\n');
                first = false;
                sb.Append(hwType).Append('|')
                  .Append(hwName).Append('|')
                  .Append(sensorType).Append('|')
                  .Append(sensorName);
            }
            foreach (IHardware sub in hw.SubHardware)
            {
                AppendSensorsLocked(sb, sub, ref first);
            }
        }
        public void Shutdown()
        {
            lock (_lock)
            {
                if (_computer != null)
                {
                    try { _computer.Close(); }
                    catch { }
                    _computer = null;
                }
            }
        }
    }
}