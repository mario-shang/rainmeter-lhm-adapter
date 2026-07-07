#Requires -RunAsAdministrator
# show_example.ps1 -- start Rainmeter (elevated) with the example skin visible
# and LEAVE IT RUNNING so you can read the live sensor values off the skin.
# Re-installs the fixed plugin + sensor map and refreshes the example skin first.
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$RM   = 'C:\Program Files\Rainmeter\Rainmeter.exe'
$Data = Join-Path $env:APPDATA 'Rainmeter'
$Ini  = Join-Path $Data 'Rainmeter.ini'

Write-Host '[1/4] Installing fixed plugin + sensor map...' -ForegroundColor Cyan
& powershell -ExecutionPolicy Bypass -NoProfile -File (Join-Path $Root 'install.ps1') | Out-Null

Write-Host '[2/4] Copying example skin (clean, no nested folder)...' -ForegroundColor Cyan
$skinLine = ([System.IO.File]::ReadAllLines($Ini) | Where-Object { $_ -match '^SkinPath=' })
$skinPath = ($skinLine -replace 'SkinPath=','').TrimEnd('\')
if (-not $skinPath -or -not (Test-Path $skinPath)) {
    throw "SkinPath not found or invalid in $Ini"
}
$destExample = Join-Path $skinPath 'example'
# Remove any existing example folder first: clears the nested example\example\
# subfolder that older copy routines created (which made Rainmeter show a
# second, nested example config). Then copy the source folder into the Skins
# root so it lands at Skins\example\example.ini (no nesting).
if (Test-Path $destExample) {
    Remove-Item -LiteralPath $destExample -Recurse -Force
}
Copy-Item -Path (Join-Path $Root 'Skins\example') -Destination $skinPath -Recurse -Force

Write-Host '[3/4] Cleaning stale example entries + activating example skin...' -ForegroundColor Cyan
$lines = [System.IO.File]::ReadAllLines($Ini)   # UTF-16LE auto-detected via BOM
$out = New-Object System.Collections.Generic.List[string]
$sec = ''; $seenEx2 = $false; $skip = $false
foreach ($l in $lines) {
    if ($l -match '^\[(.+)\]$') {
        $sec = $Matches[1]
        $skip = ($sec -eq 'example')                 # drop phantom bare [example]
        if ($sec -eq 'example\example') { $seenEx2 = $true }
        if ($skip) { continue }
        $out.Add($l)
        continue
    }
    if ($skip) { continue }                          # drop keys of phantom section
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

Write-Host '[4/4] Starting Rainmeter (elevated => CPU temp readable)...' -ForegroundColor Cyan
Get-Process Rainmeter -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 2
Start-Process $RM
Start-Sleep -Seconds 6
& $RM '!ActivateConfig' 'example\example' 2>$null

Write-Host ''
Write-Host 'Rainmeter is running. Look for the "Hardware Monitor (LHM Adapter)" skin.' -ForegroundColor Green
Write-Host 'It should show live values for:' -ForegroundColor Green
Write-Host '  CPU Temperature   CPU Usage   GPU Temperature   GPU Usage   GPU Fan Speed' -ForegroundColor White
Write-Host '(Elevated run => CPU temperature should be non-zero. CPU/GPU load & GPU temp work without elevation too.)' -ForegroundColor DarkGray
Write-Host ''
Write-Host 'Tip: your other skins (illustro, Gadgets) were deactivated by the bisection. Re-enable them in' -ForegroundColor DarkGray
Write-Host '     Rainmeter: right-click the tray icon -> Manage -> toggle them on. They will not crash now.' -ForegroundColor DarkGray