# Install script for rainmeter-lhm-adapter (Phase 2)
# Copies the built plugin DLL, the managed bridge DLL, and sensor_map.ini
# into the Rainmeter plugin directories.
#
# Usage:
#   .\install.ps1                   # Install everything to default paths
#   .\install.ps1 -DllOnly          # Only copy HWiNFO.dll + LhmBridge.dll
#   .\install.ps1 -MapOnly          # Only copy sensor_map.ini
#   .\install.ps1 -RainmeterPath "C:\Custom\Rainmeter"  # Custom Rainmeter root
#
# LhmBridge.dll MUST sit next to HWiNFO.dll (the plugin discovers it beside
# itself), so both are copied to the same Rainmeter plugins folder.

param(
    [switch]$DllOnly,
    [switch]$MapOnly,
    [string]$RainmeterPath = ""
)

$ErrorActionPreference = "Stop"
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path

# Locate the Rainmeter plugins directory.
if ($RainmeterPath) {
    $PluginsDir = Join-Path $RainmeterPath "Plugins"
} else {
    $PluginsDir = Join-Path $env:APPDATA "Rainmeter\Plugins"
    if (-not (Test-Path $PluginsDir)) {
        $PluginsDir = "C:\Program Files\Rainmeter\Plugins"
    }
    if (-not (Test-Path $PluginsDir)) {
        Write-Error "Rainmeter Plugins directory not found. Use -RainmeterPath to specify."
        Write-Host "Expected: %APPDATA%\Rainmeter\Plugins or C:\Program Files\Rainmeter\Plugins"
        exit 1
    }
}

# sensor_map.ini lives in its own subfolder of the plugins directory.
$LhmAdapterDir = Join-Path $PluginsDir "LHMAdapter"

$InstallDll = (-not $MapOnly)
$InstallMap = (-not $DllOnly)

# ============================================================================
# Copy plugin DLLs (HWiNFO.dll + LhmBridge.dll)
# ============================================================================
if ($InstallDll) {
    Write-Host "Installing Plugin DLLs..." -ForegroundColor Cyan

    $binDir = Join-Path $ProjectRoot "Plugin\build\bin\Release"
    $hwinfo = Join-Path $binDir "HWiNFO.dll"
    $bridge = Join-Path $binDir "LhmBridge.dll"

    if (-not (Test-Path $hwinfo)) {
        Write-Error "HWiNFO.dll not found at $hwinfo. Run .\build.ps1 first."
        exit 1
    }
    if (-not (Test-Path $bridge)) {
        Write-Error "LhmBridge.dll not found at $bridge. Run .\build.ps1 first."
        exit 1
    }

    New-Item -ItemType Directory -Force -Path $PluginsDir | Out-Null
    Copy-Item -Path $hwinfo -Destination (Join-Path $PluginsDir "HWiNFO.dll") -Force
    Copy-Item -Path $bridge -Destination (Join-Path $PluginsDir "LhmBridge.dll") -Force
    Write-Host "  HWiNFO.dll  -> $PluginsDir\HWiNFO.dll" -ForegroundColor Green
    Write-Host "  LhmBridge.dll -> $PluginsDir\LhmBridge.dll" -ForegroundColor Green
}

# ============================================================================
# Copy sensor_map.ini
# ============================================================================
if ($InstallMap) {
    Write-Host "Installing Sensor Map..." -ForegroundColor Cyan

    $map = $null
    foreach ($candidate in @(
        (Join-Path $ProjectRoot "sensor_map.ini"),
        (Join-Path $ProjectRoot "Tools\generate_map\sensor_map.ini")
    )) {
        if (Test-Path $candidate) { $map = $candidate; break }
    }
    if (-not $map) {
        Write-Error "sensor_map.ini not found. Generate it first:"
        Write-Host "  pip install pythonnet"
        Write-Host "  python Tools\generate_map\generate_map.py"
        exit 1
    }

    New-Item -ItemType Directory -Force -Path $LhmAdapterDir | Out-Null
    Copy-Item -Path $map -Destination (Join-Path $LhmAdapterDir "sensor_map.ini") -Force
    Write-Host "  sensor_map.ini -> $LhmAdapterDir\sensor_map.ini" -ForegroundColor Green
}

Write-Host ""
Write-Host "Installation complete!" -ForegroundColor Green
Write-Host "Restart Rainmeter to load the plugin." -ForegroundColor Yellow
Write-Host "Note: CPU temperature sensors require Rainmeter to run as Administrator" -ForegroundColor Yellow
Write-Host "      (LHM kernel-driver access); load/fan/memory sensors do not." -ForegroundColor Yellow