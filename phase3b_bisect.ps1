#Requires -RunAsAdministrator
# phase3b_bisect.ps1 -- automated crash bisection for rainmeter-lhm-adapter.
#
# The installed HWiNFO.dll is instrumented with three modes selected by env var:
#   LHM_STUB=1        Initialize returns immediately (no CLR, no INI) -- tests
#                     whether the crash is at the DLL-load/DllMain level.
#   LHM_DISABLE_CLR=1 Initialize skips CLR hosting but still reads INI -- tests
#                     whether hosting the CLR in-process is what corrupts state.
#   (neither)         full behavior (host CLR + read INI).
# A per-call append trace is written to %LOCALAPPDATA%\lhm_plugin_trace.log so
# the last logged step marks the crash site even if WER tears Rainmeter down.
#
# This script runs Rainmeter once per mode, isolated to ONLY the example skin
# (all other skins Active=0), and copies per-mode artifacts into the repo:
#   run_<mode>_rainmeter.log   Rainmeter's own log
#   run_<mode>_trace.log       plugin trace (last step == crash site)
#   run_<mode>_result.txt      one-line outcome (crashed? new dumps?)
#
# Usage (admin PowerShell):
#   powershell -ExecutionPolicy Bypass -File .\phase3b_bisect.ps1
#   powershell -ExecutionPolicy Bypass -File .\phase3b_bisect.ps1 -NoIsolate
#   powershell -ExecutionPolicy Bypass -File .\phase3b_bisect.ps1 -Modes full,noclr
param(
    [string[]]$Modes = @('full', 'noclr', 'stub'),
    [int]$WaitSec = 20,
    [switch]$NoIsolate
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$RM     = 'C:\Program Files\Rainmeter\Rainmeter.exe'
$Data   = Join-Path $env:APPDATA 'Rainmeter'
$Ini    = Join-Path $Data 'Rainmeter.ini'
$RmLog  = Join-Path $Data 'Rainmeter.log'
$Trace  = Join-Path $env:LOCALAPPDATA 'lhm_plugin_trace.log'
$Crash  = Join-Path $env:LOCALAPPDATA 'CrashDumps'

Start-Transcript (Join-Path $Root 'phase3b_bisect.log') -Force | Out-Null

function Count-Dumps {
    @(Get-ChildItem (Join-Path $Crash 'Rainmeter.exe.*.dmp') -ErrorAction SilentlyContinue).Count
}

function Close-Rainmeter {
    $p = Get-Process Rainmeter -ErrorAction SilentlyContinue
    if ($p) {
        $p | Stop-Process -Force
        $deadline = (Get-Date).AddSeconds(10)
        while ((Get-Process Rainmeter -ErrorAction SilentlyContinue) -and ((Get-Date) -lt $deadline)) {
            Start-Sleep -Milliseconds 500
        }
    }
    Start-Sleep -Seconds 1
}

# Rewrite Rainmeter.ini (UTF-16LE, preserved): isolate to example\example only
# (Active=1) with every other Path\Name skin Active=0, and Logging=1.
function Write-IsolatedIni {
    if (-not (Test-Path $Ini)) { Write-Error "Rainmeter.ini not found: $Ini" }
    $lines = [System.IO.File]::ReadAllLines($Ini)
    $out = New-Object System.Collections.Generic.List[string]
    $sec = ''
    $desired = 'skip'
    $exampleHeaderSeen = $false
    foreach ($l in $lines) {
        if ($l -match '^\[(.+)\]$') {
            $sec = $Matches[1]
            if ($NoIsolate) {
                $desired = 'skip'
            } elseif ($sec -match '\\') {
                if ($sec -eq 'example\example') { $desired = '1'; $exampleHeaderSeen = $true }
                else { $desired = '0' }
            } else {
                $desired = 'skip'
            }
            $out.Add($l)
        } elseif ($l -match '^Active=') {
            if ($desired -ne 'skip') { $out.Add("Active=${desired}") }
            else { $out.Add($l) }
        } elseif ($l -match '^Logging=') {
            $out.Add('Logging=1')
        } else {
            $out.Add($l)
        }
    }
    if (-not $NoIsolate -and -not $exampleHeaderSeen) {
        $out.Add('')
        $out.Add('[example\example]')
        $out.Add('Active=1')
    }
    [System.IO.File]::WriteAllLines($Ini, $out, [System.Text.Encoding]::Unicode)
}

function Ensure-ExampleSkin {
    $skinLine = ([System.IO.File]::ReadAllLines($Ini) | Where-Object { $_ -match '^SkinPath=' })
    $skinPath = ($skinLine -replace 'SkinPath=', '').TrimEnd('\')
    if (-not $skinPath -or -not (Test-Path $skinPath)) {
        Write-Warning "SkinPath not found; skipping example skin copy."
        return
    }
    $dest = Join-Path $skinPath 'example'
    if (Test-Path $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
    Copy-Item -Path (Join-Path $Root 'Skins\example') -Destination $skinPath -Recurse -Force
    Write-Host "  example skin -> $dest"
}

function Run-Mode {
    param([string]$Mode)
    Write-Host ""
    Write-Host "========== MODE: $Mode ==========" -ForegroundColor Cyan

    Close-Rainmeter
    Remove-Item $Trace -ErrorAction SilentlyContinue

    Ensure-ExampleSkin
    Write-IsolatedIni

    Remove-Item Env:\LHM_DISABLE_CLR -ErrorAction SilentlyContinue
    Remove-Item Env:\LHM_STUB -ErrorAction SilentlyContinue
    if ($Mode -eq 'noclr') { $env:LHM_DISABLE_CLR = '1' }
    elseif ($Mode -eq 'stub') { $env:LHM_STUB = '1' }
    Write-Host "  env: LHM_DISABLE_CLR=${env:LHM_DISABLE_CLR} LHM_STUB=${env:LHM_STUB}"

    $dumpsBefore = Count-Dumps
    Write-Host "  starting Rainmeter (Active=1 in ini auto-loads example)..."
    Start-Process $RM
    Start-Sleep -Seconds 4
    $proc = Get-Process Rainmeter -ErrorAction SilentlyContinue
    if ($proc) {
        & $RM '!ActivateConfig' 'example\example' 2>$null
        Start-Sleep -Seconds ([Math]::Max(1, $WaitSec - 4))
    } else {
        Write-Host "  Rainmeter not alive after 4s -- likely crashed at startup" -ForegroundColor Red
        Start-Sleep -Seconds 3
    }

    $proc = Get-Process Rainmeter -ErrorAction SilentlyContinue
    $alive = $null -ne $proc
    $dumpsAfter = Count-Dumps
    $newDumps = $dumpsAfter - $dumpsBefore

    $tag = "run_${Mode}"
    if (Test-Path $RmLog)  { Copy-Item $RmLog  (Join-Path $Root "${tag}_rainmeter.log") -Force }
    if (Test-Path $Trace)  { Copy-Item $Trace  (Join-Path $Root "${tag}_trace.log") -Force }
    $res = "mode=${Mode} isolate=$(-not $NoIsolate) alive_after_wait=${alive} new_dumps=${newDumps}"
    [System.IO.File]::WriteAllText((Join-Path $Root "${tag}_result.txt"), $res + "`r`n")
    Write-Host "  -> ${res}" -ForegroundColor $(if ($alive -and $newDumps -eq 0) {'Green'} else {'Red'})

    Close-Rainmeter
    return @{ Mode = $Mode; Alive = $alive; NewDumps = $newDumps }
}

# ---- main ----
Write-Host "phase3b bisection: modes=$($Modes -join ',') isolate=$(-not $NoIsolate) wait=${WaitSec}s"
Write-Host "Installing instrumented plugin (install.ps1)..."
& powershell -ExecutionPolicy Bypass -NoProfile -File (Join-Path $Root 'install.ps1') | Out-Host

$results = @()
foreach ($m in $Modes) { $results += (Run-Mode -Mode $m) }

Write-Host ""
Write-Host "========== SUMMARY ==========" -ForegroundColor Yellow
foreach ($r in $results) {
    $tag = if ((-not $r.Alive) -or ($r.NewDumps -gt 0)) { 'CRASH' } else { 'ok   ' }
    Write-Host ("  {0,-6} {1}  (new_dumps={2})" -f $r.Mode, $tag, $r.NewDumps)
}
Write-Host ""
Write-Host "Artifacts: run_<mode>_rainmeter.log, run_<mode>_trace.log, run_<mode>_result.txt" -ForegroundColor Green
Write-Host "New crash dumps are in: ${Crash}" -ForegroundColor Green
Write-Host "Re-run the agent (it will read these + parse the newest dumps)." -ForegroundColor Green
Stop-Transcript | Out-Null