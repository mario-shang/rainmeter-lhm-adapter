# apply_skin_configs.ps1
# Reconfigure SilverAzazel Gadgets skins to read LHM data from the VSB registry
# that lhm_host publishes -- by SENSOR NAME, not hardcoded indices.
#
# Why by name: lhm_host publishes sensors in a sorted order, but the exact index
# of any sensor shifts whenever the LHM sensor SET changes (a D3D engine appears,
# a drive reconnects, a network adapter comes/goes). Hardcoded numbers drift;
# this script re-derives every index from the LIVE VSB on each run, so it
# self-heals after any such change. Re-run it anytime the skin looks wrong.
#
# What it does:
#   0. Patch process detection (HWiNFO64.exe -> lhm_host.exe) in 4 skin files.
#   1. @Resources\HWiNFO.inc : set HWiNFO_GPU0_* / HWiNFO_GPU1_* by sensor name.
#   2. HWiNFO Meter\Variables.inc : set Sensor1-5 by name (Fan Meter defaults).
#   3. HWiNFO Meter\HWiNFO Meter.ini : labels for Sensor1-5 via Substitute.
#
# Run ELEVATED (Admin). Idempotent (safe to re-run anytime). lhm_host must be
# running (it writes the VSB this script reads).
#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'

# ---- Machine-specific path to the Gadgets skin (edit if different) ----
$base = 'E:\Documents\Rainmeter\Skins\Gadgets'
$enc  = [System.Text.Encoding]::Unicode  # UTF-16LE + BOM (matches Gadgets skin files)

# ---------- Build the VSB index lookup (sensor name -> index) ----------
# lhm_host writes HKCU\SOFTWARE\HWiNFO64\VSB as:
#   Sensor<N> = "<HwClass> [#0]: <HwName>: <SensorType>"   Label<N> = <SensorName>
$rq = reg query 'HKCU\SOFTWARE\HWiNFO64\VSB'
$sensors = @{}; $maxIdx = -1
foreach ($l in $rq) {
  if ($l -match '^\s+Sensor(\d+)\s+REG_SZ\s+(.+)$')  { $n=[int]$matches[1]; $sensors["${n}_S"]=$matches[2].Trim(); if($n -gt $maxIdx){$maxIdx=$n} }
  elseif ($l -match '^\s+Label(\d+)\s+REG_SZ\s+(.+)$') { $sensors["$($matches[1])_L"]=$matches[2].Trim() }
}
$idx = @{}
foreach ($n in 0..$maxIdx) {
  $s = $sensors["${n}_S"]; $label = $sensors["${n}_L"]
  if (-not $s) { continue }
  if ($s -match '^(.+?) \[#\d+\]: (.+)$') {            # "GPU [#0]: NVIDIA GeForce RTX 3060: Temperature"
    $cls = $matches[1]; $rest = $matches[2]
    $k = $rest.LastIndexOf(': ');                        # split hwName : sensorType on the LAST ': '
    if ($k -ge 0) { $hw = $rest.Substring(0,$k); $type = $rest.Substring($k+2) } else { $hw = $rest; $type = '' }
    $idx[$n] = @{ Class=$cls; Hw=$hw; Type=$type; Name=$label }
  }
}
if ($idx.Count -eq 0) { throw "VSB empty -- is lhm_host running? Start it first, then re-run." }
function Find-Index([string]$cls,[string]$type,[string]$name) {
  foreach ($n in ($idx.Keys | Sort-Object {[int]$_})) {
    $e = $idx[$n]
    if ($e.Class -eq $cls -and $e.Type -eq $type -and $e.Name -eq $name) { return [int]$n }
  }
  Write-Warning "sensor not found in VSB: $cls / $type / $name"
  return -1
}
function Val([string]$cls,[string]$type,[string]$name) { $i = Find-Index $cls $type $name; if ($i -ge 0) { "$i" } else { '' } }
Write-Host "Loaded $($idx.Count) sensors from VSB (idx 0..$maxIdx)." -ForegroundColor Cyan

# ---------- 0. Patch process detection ----------
$procFiles = 'GPU Meter\GpuMain.inc','HWiNFO Meter\HWiNFO Meter.ini','All CPU Meter\CpuMain.inc','UPS Meter\UPS Meter.ini'
$procCnt = 0
foreach ($f in $procFiles) {
  $p = Join-Path $base $f
  if (Test-Path $p) { $c=[IO.File]::ReadAllText($p); $c2=$c.Replace('ProcessName=HWiNFO64.exe','ProcessName=lhm_host.exe'); if($c2 -ne $c){ [IO.File]::WriteAllText($p,$c2,$enc); $procCnt++ } }
}
Write-Host "[0] Process detection patched in $procCnt file(s)." -ForegroundColor Green

# ---------- 1. HWiNFO.inc: GPU0 + GPU1 indices by sensor name ----------
# Each entry: (HwClass, SensorType, SensorName) of the sensor that config should read.
# GPU1 mirrors GPU0 (same single GPU); harmless if you have only one.
$gpuMap = [ordered]@{
  'Temp'            = @('GPU','Temperature','GPU Core')
  'CoreVoltage'     = @('GPU','Voltage','GPU Core Voltage')
  'Clock'           = @('GPU','Clock','GPU Core')
  'MemoryClock'     = @('GPU','Clock','GPU Memory')
  'CoreLoad'        = @('GPU','Load','GPU Core')
  'MemoryUsage'     = @('GPU','Load','GPU Memory')
  'MemoryAvailable' = @('GPU','SmallData','GPU Memory Free')
  'MemoryAlloc'     = @('GPU','SmallData','GPU Memory Used')
  'FanUsage'        = @('GPU','Control','GPU Fan 1')
  'GPUFanSpeed'     = @('GPU','Fan','GPU Fan 1')
}
$p = Join-Path $base '@Resources\HWiNFO.inc'; $c = [IO.File]::ReadAllText($p)
foreach ($gpu in 'GPU0','GPU1') {
  foreach ($k in $gpuMap.Keys) { $t=$gpuMap[$k]; $v=Val $t[0] $t[1] $t[2]; $c=[regex]::Replace($c,"(?m)^HWiNFO_${gpu}_${k}=.*$","HWiNFO_${gpu}_${k}=${v}") }
}
[IO.File]::WriteAllText($p,$c,$enc)
Write-Host "[1] HWiNFO.inc  GPU0+GPU1 indices set by name." -ForegroundColor Green

# ---------- 2. Variables.inc: Fan Meter Sensor1-5 by name (defaults; edit to taste) ----------
# NOTE: string keys ('1'..'5') -- [ordered] int keys index by POSITION, not by key.
$fanMap = [ordered]@{
  '1' = @('CPU','Temperature','CPU Package')          # CPU temp
  '2' = @('GPU','Fan','GPU Fan 1')                    # GPU fan (RPM)
  '3' = @('SuperIO','Fan','Fan #2')                   # CPU fan (header #2 on this box; change to 'Fan #1' etc.)
  '4' = @('SuperIO','Temperature','CPU Core')          # M/B CPU temp
  '5' = @('SuperIO','Temperature','Temperature #1')   # M/B temp
}
$p = Join-Path $base 'HWiNFO Meter\Variables.inc'; $c = [IO.File]::ReadAllText($p)
foreach ($k in $fanMap.Keys) { $t=$fanMap[$k]; $v=Val $t[0] $t[1] $t[2]; $c=[regex]::Replace($c,"(?m)^Sensor${k}=.*$","Sensor${k}=${v}") }
$c = [regex]::Replace($c,'(?m)^SensorCount=.*$','SensorCount=5')
[IO.File]::WriteAllText($p,$c,$enc)
Write-Host "[2] Variables.inc  Sensor1-5 set by name (SensorCount=5)." -ForegroundColor Green

# ---------- 3. HWiNFO Meter.ini: labels ----------
$p = Join-Path $base 'HWiNFO Meter\HWiNFO Meter.ini'; $c=[IO.File]::ReadAllText($p)
$lb = @{ 1='CPU'; 2='GPU Fan'; 3='CPU Fan'; 4='M/B CPU'; 5='M/B' }
$lines = $c -split "`r`n"; $cur=0; $cnt=0
for($i=0;$i -lt $lines.Count;$i++){
  if($lines[$i] -match '^\[MeasureSensor(\d+)Label\]'){ $cur=[int]$matches[1] }
  elseif($lines[$i] -match '^\['){ $cur=0 }
  elseif($lines[$i] -match '^Substitute=' -and $lb.ContainsKey($cur)){ $lines[$i]='Substitute=".*":"'+$lb[$cur]+'"'; $cnt++ }
}
[IO.File]::WriteAllText($p,($lines -join "`r`n"),$enc)
Write-Host "[3] HWiNFO Meter.ini  labels set ($cnt)." -ForegroundColor Green

# ---------- verify ----------
Write-Host "`n--- verify (VSB has $($idx.Count) sensors) ---" -ForegroundColor Cyan
$hv = [IO.File]::ReadAllText((Join-Path $base '@Resources\HWiNFO.inc'))
Write-Host '  GPU0:' -ForegroundColor Cyan
foreach($k in $gpuMap.Keys){ $m=[regex]::Match($hv,"HWiNFO_GPU0_$k=(\d+)"); $t=$gpuMap[$k]; "    {0,-16}= {1,-3}  ({2}/{3}/{4})" -f $k,$m.Groups[1].Value,$t[0],$t[1],$t[2] }
$v = [IO.File]::ReadAllText((Join-Path $base 'HWiNFO Meter\Variables.inc'))
foreach($k in $fanMap.Keys){ $m=[regex]::Match($v,"Sensor$k=(\d+)"); $t=$fanMap[$k]; "  Sensor$k = {0,-3}  ({1}/{2}/{3})" -f $m.Groups[1].Value,$t[0],$t[1],$t[2] }
Write-Host "  SensorCount = $([regex]::Match($v,'SensorCount=(\d+)').Groups[1].Value)"
Write-Host "`nDone. Refresh Rainmeter (right-click > Refresh All) to pick up changes." -ForegroundColor Yellow