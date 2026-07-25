#Requires -RunAsAdministrator
# show_example.ps1 -- OUT-OF-PROCESS host workflow (feature/oop-host).
#
# Installs the THIN HWiNFO.dll + sensor_map.ini, starts the resident LHM host
# (elevated; it owns the CLR + LibreHardwareMonitor and reads kernel-driver
# sensors like CPU temperature), then starts Rainmeter and activates the example
# skin. The plugin DLL itself links no CLR -- it reads values the host publishes
# to shared memory -- so Rainmeter no longer needs to host .NET, and can even be
# run non-elevated (the host provides elevation).
#
# The host keeps running in the background (minimized console); stop it with
# Ctrl-C in its window or:  Get-Process lhm_host | Stop-Process -Force
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$RM   = 'C:\Program Files\Rainmeter\Rainmeter.exe'
$Data = Join-Path $env:APPDATA 'Rainmeter'
$Ini  = Join-Path $Data 'Rainmeter.ini'

Write-Host '[1/5] Installing thin plugin + sensor map...' -ForegroundColor Cyan
& powershell -ExecutionPolicy Bypass -NoProfile -File (Join-Path $Root 'install.ps1') | Out-Null

Write-Host '[2/5] Starting resident LHM host (elevated, background)...' -ForegroundColor Cyan
$Host_exe = Join-Path $Root 'Plugin\build\bin\Release\lhm_host.exe'
if (-not (Test-Path $Host_exe)) { throw "lhm_host.exe not found at $Host_exe. Run .\build.ps1 first." }
$mapInstalled = Join-Path $Data 'Plugins\LHMAdapter\sensor_map.ini'
$mapArg = if (Test-Path $mapInstalled) { $mapInstalled } else { (Join-Path $Root 'sensor_map.ini') }
Get-Process lhm_host -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
Start-Process -FilePath $Host_exe -ArgumentList @("`"$mapArg`"", '-refresh', '1000') -WindowStyle Minimized
Start-Sleep -Seconds 8   # boot CLR + first refresh
$hp = Get-Process lhm_host -ErrorAction SilentlyContinue
if (-not $hp) { throw "lhm_host did not stay running. Run it directly to see why: $Host_exe `"$mapArg`"" }
Write-Host "  host running (pid $($hp.Id)); publishing sensor values to shared memory." -ForegroundColor Green

Write-Host '[3/5] Copying example skin (clean, no nested folder)...' -ForegroundColor Cyan
$skinLine = ([System.IO.File]::ReadAllLines($Ini) | Where-Object { $_ -match '^SkinPath=' })
$skinPath = ($skinLine -replace 'SkinPath=','').TrimEnd('\')
if (-not $skinPath -or -not (Test-Path $skinPath)) {
    throw "SkinPath not found or invalid in $Ini"
}
$destExample = Join-Path $skinPath 'example'
if (Test-Path $destExample) {
    Remove-Item -LiteralPath $destExample -Recurse -Force
}
Copy-Item -Path (Join-Path $Root 'Skins\example') -Destination $skinPath -Recurse -Force

Write-Host '[4/5] Cleaning stale example entries + activating example skin...' -ForegroundColor Cyan
$lines = [System.IO.File]::ReadAllLines($Ini)
$out = New-Object System.Collections.Generic.List[string]
$sec = ''; $seenEx2 = $false; $skip = $false
foreach ($l in $lines) {
    if ($l -match '^\[(.+)\]$') {
        $sec = $Matches[1]
        $skip = ($sec -eq 'example')
        if ($sec -eq 'example\example') { $seenEx2 = $true }
        if ($skip) { continue }
        $out.Add($l)
        continue
    }
    if ($skip) { continue }
    if ($sec -eq 'example\example') {
        if ($l -match '^Active=')  { $out.Add('Active=1');   continue }
        if ($l -match '^WindowX=') { $out.Add('WindowX=140'); continue }
        if ($l -match '^WindowY=') { $out.Add('WindowY=140'); continue }
    }
    $out.Add($l)
}
if (-not $seenEx2) {
    if ($out.Count -gt 0 -and $out[$out.Count-1] -ne '') { $out.Add('') }
    $out.Add('[example\example]')
    $out.Add('Active=1'); $out.Add('WindowX=140'); $out.Add('WindowY=140')
}
[System.IO.File]::WriteAllLines($Ini, $out, [System.Text.Encoding]::Unicode)

Write-Host '[5/5] Starting Rainmeter...' -ForegroundColor Cyan
Get-Process Rainmeter -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 2
Start-Process $RM
Start-Sleep -Seconds 6
& $RM '!ActivateConfig' 'example\example' 2>$null

Write-Host ''
Write-Host 'LHM host is running elevated in the background (minimized console).' -ForegroundColor Green
Write-Host 'Rainmeter reads values from it via shared memory -- the plugin links no CLR,' -ForegroundColor Green
Write-Host 'so Rainmeter need not be elevated (the host provides elevation).' -ForegroundColor Green
Write-Host 'Look for the "Hardware Monitor (LHM Adapter)" skin showing live CPU/GPU values.' -ForegroundColor Green
Write-Host ''
Write-Host 'Tip: to run Rainmeter NON-elevated (full elevation split), close Rainmeter and' -ForegroundColor DarkGray
Write-Host '     relaunch it normally while the host stays elevated; the skin still works.' -ForegroundColor DarkGray
Write-Host 'Stop the host: Ctrl-C its window, or:  Get-Process lhm_host | Stop-Process -Force' -ForegroundColor DarkGray