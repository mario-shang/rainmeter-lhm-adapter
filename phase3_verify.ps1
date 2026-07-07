# phase3_verify.ps1 -- one-shot in-Rainmeter verification (run as Administrator).
# Closes Rainmeter, installs HWiNFO.dll + LhmBridge.dll + sensor_map.ini, copies
# the example skin, enables Rainmeter logging, restarts Rainmeter (admin) and
# activates the example skin, then copies the Rainmeter log into the repo.
#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$RM   = 'C:\Program Files\Rainmeter\Rainmeter.exe'
$Data = Join-Path $env:APPDATA 'Rainmeter'
$Ini  = Join-Path $Data 'Rainmeter.ini'
Start-Transcript (Join-Path $Root 'phase3_verify.log') -Force | Out-Null

Write-Host '[1/8] Closing Rainmeter...' -ForegroundColor Cyan
Get-Process Rainmeter -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 2

Write-Host '[2/8] Backing up existing plugin...' -ForegroundColor Cyan
$plugDir = Join-Path $Data 'Plugins'
if (Test-Path (Join-Path $plugDir 'HWiNFO.dll')) {
    Copy-Item (Join-Path $plugDir 'HWiNFO.dll') (Join-Path $plugDir 'HWiNFO.dll.bak') -Force
}

Write-Host '[3/8] Installing plugin + bridge + sensor_map.ini...' -ForegroundColor Cyan
& powershell -ExecutionPolicy Bypass -NoProfile -File (Join-Path $Root 'install.ps1')

Write-Host '[4/8] Reading SkinPath + copying example skin...' -ForegroundColor Cyan
$skinLine = ([System.IO.File]::ReadAllLines($Ini) | Where-Object { $_ -match '^SkinPath=' })
$skinPath = ($skinLine -replace 'SkinPath=','').TrimEnd('\')
$dest = Join-Path $skinPath 'example'
if (Test-Path $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
Copy-Item -Path (Join-Path $Root 'Skins\example') -Destination $skinPath -Recurse -Force

Write-Host '[5/8] Enabling Rainmeter logging + marking example skin active...' -ForegroundColor Cyan
$lines = [System.IO.File]::ReadAllLines($Ini)
$out  = New-Object System.Collections.Generic.List[string]
$i = 0
while ($i -lt $lines.Count) {
    if ($lines[$i] -match '^\[example\\example\]') {
        $i++
        while ($i -lt $lines.Count -and $lines[$i] -notmatch '^\[') { $i++ }
    } elseif ($lines[$i] -match '^Logging=') {
        $out.Add('Logging=1'); $i++
    } else {
        $out.Add($lines[$i]); $i++
    }
}
$out.Add('')
$out.Add('[example\example]')
$out.Add('Active=1')
$out.Add('WindowX=140')
$out.Add('WindowY=140')
[System.IO.File]::WriteAllLines($Ini, $out, [System.Text.Encoding]::Unicode)

Write-Host '[6/8] Starting Rainmeter (admin)...' -ForegroundColor Cyan
Start-Process $RM
Start-Sleep -Seconds 6

Write-Host '[7/8] Activating example skin...' -ForegroundColor Cyan
& $RM '!ActivateConfig' 'example\example'
Start-Sleep -Seconds 5

Write-Host '[8/8] Copying Rainmeter log into repo...' -ForegroundColor Cyan
$log = Join-Path $Data 'Logs\rainmeter.log'
if (Test-Path $log) { Copy-Item $log (Join-Path $Root 'rainmeter_verify.log') -Force }
Write-Host 'DONE.' -ForegroundColor Green
Stop-Transcript | Out-Null