# Build script for rainmeter-lhm-adapter (Phase 3)
# Requires: Visual Studio 2022 Build Tools with "Desktop development with C++",
#           CMake 3.15+, and the .NET Framework csc.exe (ships with Windows).
#
# Usage:
#   .\build.ps1              # Build HWiNFO.dll + LhmBridge.dll + generate_map.exe
#   .\build.ps1 -Clean       # Clean the build directory first
#
# The sensor-map generator (generate_map.exe) is built by CMake alongside the
# plugin (Phase 3 Plan B: native, reuses LhmLibClient -- no WMI, no pythonnet).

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
$genPath = "$BuildDir\bin\Release\generate_map.exe"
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
if (Test-Path $genPath) {
    Write-Host "SUCCESS: $genPath" -ForegroundColor Green
} else {
    Write-Warning "generate_map.exe not found (sensor-map generator)."
}

$hostPath = "$BuildDir\bin\Release\lhm_host.exe"
if (Test-Path $hostPath) {
    Write-Host "SUCCESS: $hostPath" -ForegroundColor Green
} else {
    Write-Warning "lhm_host.exe not found (resident LHM host; the thin plugin reads from it)."
}

if ($ok) {
    Write-Host ""
    Write-Host "Build complete!" -ForegroundColor Green
    Write-Host "Next:" -ForegroundColor Yellow
    Write-Host "  .\Plugin\build\bin\Release\generate_map.exe   # generate sensor_map.ini (Admin for CPU temp)" -ForegroundColor Yellow
    Write-Host "  .\install.ps1                                 # install HWiNFO.dll + LhmBridge.dll + map" -ForegroundColor Yellow
} else {
    exit 1
}