# Build script for rainmeter-lhm-adapter
# Requires: Visual Studio 2022 Build Tools with "Desktop development with C++"
#
# Usage:
#   .\build.ps1              # Build everything (DLL + sensor tool)
#   .\build.ps1 -Plugin      # Build only the C++ plugin DLL
#   .\build.ps1 -Tool        # Build only the C# sensor scanner
#   .\build.ps1 -Clean       # Clean build directory first

param(
    [switch]$Plugin,
    [switch]$Tool,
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
    # Try to find via vswhere
    $vsPath = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath 2>$null
    if ($vsPath) { $VSVars = "$vsPath\VC\Auxiliary\Build\vcvarsall.bat" }
}

if (-not (Test-Path $CMakeExe)) { Write-Error "CMake not found."; exit 1 }
if (-not (Test-Path $VSVars)) { Write-Error "VS Build Tools not found. Install VS 2022 Build Tools."; exit 1 }

$BuildAll = (-not $Plugin -and -not $Tool)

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

# ============================================================================
# Build C++ Plugin DLL
# ============================================================================
if ($BuildAll -or $Plugin) {
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host "Building C++ Plugin DLL (HWiNFO.dll)" -ForegroundColor Cyan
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
    if (Test-Path $dllPath) {
        $size = (Get-Item $dllPath).Length
        Write-Host "SUCCESS: $dllPath ($([math]::Round($size/1KB)) KB)" -ForegroundColor Green
    } else {
        Write-Error "DLL not found. Check build output above."
    }
}

# ============================================================================
# Build C# Sensor Scanner Tool
# ============================================================================
if ($BuildAll -or $Tool) {
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host "Building C# Sensor Scanner (generate_map)" -ForegroundColor Cyan
    Write-Host "========================================" -ForegroundColor Cyan

    $ToolDir = "$ProjectRoot\Tools\generate_map"

    $cmds = @"
cd /d "$ToolDir"
msbuild generate_map.csproj /p:Configuration=Release /p:Platform=AnyCPU
"@

    $output = Invoke-VCEnv $cmds
    $output | ForEach-Object { Write-Host $_ }

    $toolPath = "$ToolDir\bin\Release\generate_map.exe"
    if (Test-Path $toolPath) {
        Write-Host "SUCCESS: $toolPath" -ForegroundColor Green
    } else {
        Write-Warning "C# tool build failed. Use Python version instead: python Tools\generate_map\generate_map.py"
    }
}

Write-Host "`nBuild complete!" -ForegroundColor Green
Write-Host "Next: Run .\install.ps1 to install to Rainmeter" -ForegroundColor Yellow
Write-Host "  Or generate sensor map: python Tools\generate_map\generate_map.py" -ForegroundColor Yellow
