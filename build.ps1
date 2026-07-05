# Build script for rainmeter-lhm-adapter (Phase 2)
# Requires: Visual Studio 2022 Build Tools with "Desktop development with C++",
#           CMake 3.15+, and the .NET Framework csc.exe (ships with Windows).
#
# Usage:
#   .\build.ps1              # Build HWiNFO.dll + LhmBridge.dll (via CMake)
#   .\build.ps1 -Clean       # Clean the build directory first
#
# The sensor-map generator is now a Python script
# (Tools\generate_map\generate_map.py) using pythonnet -- it is NOT built
# here. Run it separately after installing pythonnet (pip install pythonnet).

param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$ProjectRoot = $PSScriptRoot

# Tool paths
$CMakeExe = "$ProjectRoot\.tools\cmake-portable\cmake-4.1.0-windows-x86_64\bin\cmake.exe"
$VSVars = "$ProjectRoot\.tools\vs-buildtools\VC\Auxiliary\Build\vcvarsall.bat"

# Fallback to system-installed tools
if (-not (Test-Path $CMakeExe)) { $CMakeExe = (Get-Command cmake -ErrorAction SilentlyContinue).Source }
if (-not (Test-Path $VSVars)) {
    $vsPath = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath 2>$null
    if ($vsPath) { $VSVars = "$vsPath\VC\Auxiliary\Build\vcvarsall.bat" }
}

if (-not (Test-Path $CMakeExe)) { Write-Error "CMake not found."; exit 1 }
if (-not (Test-Path $VSVars)) { Write-Error "VS Build Tools not found. Install VS 2022 Build Tools."; exit 1 }

# Helper: run a batch file that sources vcvars and executes commands
function Invoke-VCEnv([string]$commands) {
    $batchContent = @"
@echo off
set PATH=
set Path=
call "$VSVars" x64 > nul 2>&1
$commands
"@
    $batchPath = "$env:TEMP\build_vcenv_$([Guid]::NewGuid()).cmd"
    $batchContent | Out-File -FilePath $batchPath -Encoding ASCII
    $result = cmd /c $batchPath 2>&1
    Remove-Item $batchPath -ErrorAction SilentlyContinue
    $result
}

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Building C++ Plugin DLL (HWiNFO.dll + LhmBridge.dll)" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

$BuildDir = "$ProjectRoot\Plugin\build"
if ($Clean) { Remove-Item -Recurse -Force $BuildDir -ErrorAction SilentlyContinue }

$cmds = @"
mkdir "$BuildDir" 2>nul
cd /d "$BuildDir"
"$CMakeExe" "$ProjectRoot\Plugin" -G "Visual Studio 17 2022" -A x64
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
"$CMakeExe" --build . --config Release
"@

$output = Invoke-VCEnv $cmds
$output | ForEach-Object { Write-Host $_ }

$dllPath = "$BuildDir\bin\Release\HWiNFO.dll"
$bridgePath = "$BuildDir\bin\Release\LhmBridge.dll"
$ok = $true
if (Test-Path $dllPath) {
    $size = (Get-Item $dllPath).Length
    Write-Host "SUCCESS: $dllPath ($([math]::Round($size/1KB)) KB)" -ForegroundColor Green
} else {
    Write-Error "HWiNFO.dll not found. Check build output above."
    $ok = $false
}
if (Test-Path $bridgePath) {
    Write-Host "SUCCESS: $bridgePath" -ForegroundColor Green
} else {
    Write-Warning "LhmBridge.dll not found (managed bridge). The plugin will not work without it."
    $ok = $false
}

if ($ok) {
    Write-Host ""
    Write-Host "Build complete!" -ForegroundColor Green
    Write-Host "Next:" -ForegroundColor Yellow
    Write-Host "  .\install.ps1                                  # install to Rainmeter" -ForegroundColor Yellow
    Write-Host "  python Tools\generate_map\generate_map.py      # generate sensor_map.ini" -ForegroundColor Yellow
    Write-Host "    (requires: pip install pythonnet)" -ForegroundColor Gray
} else {
    exit 1
}