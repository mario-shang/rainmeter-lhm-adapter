# Install script for rainmeter-lhm-adapter
# Copies the built DLL and sensor_map.ini to Rainmeter directories.
#
# Usage:
#   .\install.ps1                   # Install to default Rainmeter paths
#   .\install.ps1 -DllOnly          # Only copy the DLL
#   .\install.ps1 -MapOnly          # Only copy sensor_map.ini
#   .\install.ps1 -RainmeterPath "C:\Custom\Rainmeter"  # Custom Rainmeter path

param(
    [switch],
    [switch],
    [string] = ""
)

Continue = "Stop"
 = Split-Path -Parent System.Management.Automation.InvocationInfo.MyCommand.Path

# Find Rainmeter
if () {
     = "\Plugins"
}
else {
    # Check common locations
     = "C:\Users\Administrator\AppData\Roaming\Rainmeter\Plugins"
    if (-not (Test-Path )) {
        # Try Program Files
         = "C:\Program Files\Rainmeter\Plugins"
    }
    if (-not (Test-Path )) {
        Write-Error "Rainmeter Plugins directory not found. Use -RainmeterPath to specify."
        Write-Host "Expected: %APPDATA%\Rainmeter\Plugins or C:\Program Files\Rainmeter\Plugins"
        exit 1
    }
}

 = "C:\Users\Administrator\AppData\Roaming\Rainmeter\Plugins\LHMAdapter"

 = (-not  -and -not )

# ============================================================================
# Copy DLL
# ============================================================================
if ( -or ) {
    Write-Host "Installing Plugin DLL..." -ForegroundColor Cyan

    # Find the built DLL
     = @(
        "\Plugin\build\bin\Release\HWiNFO.dll",
        "\Plugin\build\bin\HWiNFO.dll"
    )

     = 
    foreach ( in ) {
        if (Test-Path ) {
             = 
            break
        }
    }

    if (-not ) {
        Write-Error "HWiNFO.dll not found. Run .\build.ps1 first."
        exit 1
    }

    Write-Host "  Source: "
    Write-Host "  Dest:   \HWiNFO.dll"

    New-Item -ItemType Directory -Force -Path  | Out-Null
    Copy-Item -Path  -Destination "\HWiNFO.dll" -Force
    Write-Host "  DLL installed." -ForegroundColor Green
}

# ============================================================================
# Copy sensor_map.ini
# ============================================================================
if ( -or ) {
    Write-Host "Installing Sensor Map..." -ForegroundColor Cyan

     = @(
        "\sensor_map.ini",
        "\Tools\generate_map\sensor_map.ini"
    )

     = 
    foreach ( in ) {
        if (Test-Path ) {
             = 
            break
        }
    }

    if (-not ) {
        Write-Error "sensor_map.ini not found. Run generate_map first: python Tools\generate_map\generate_map.py"
        exit 1
    }

    Write-Host "  Source: "
    Write-Host "  Dest:   \sensor_map.ini"

    New-Item -ItemType Directory -Force -Path  | Out-Null
    Copy-Item -Path  -Destination "\sensor_map.ini" -Force
    Write-Host "  Sensor map installed." -ForegroundColor Green
}

Write-Host "
Installation complete!" -ForegroundColor Green
Write-Host "
Restart Rainmeter to load the plugin." -ForegroundColor Yellow
Write-Host "Make sure both LHM and Rainmeter are running as Administrator." -ForegroundColor Yellow
