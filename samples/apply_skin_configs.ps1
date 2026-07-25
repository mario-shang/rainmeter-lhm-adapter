# apply_skin_configs.ps1
# Reconfigure Gadgets skins for the LHM VSB map:
#   - Patch MeasureIsHWiNFORunning (HWiNFO64.exe -> lhm_host.exe)
#   - Remap GPU0 + GPU1 sensor indices in HWiNFO.inc
#   - Configure HWiNFO Meter (5 sensors + labels)
# Run ELEVATED (Admin). Idempotent (safe to re-run).
#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
$base = 'E:\Documents\Rainmeter\Skins\Gadgets'
$enc  = [System.Text.Encoding]::Unicode  # UTF-16LE + BOM (matches Gadgets skin files)

# ---------- 0. Patch process detection in all Gadgets skins ----------
# Gadgets skins check for HWiNFO64.exe via Measure=Process; lhm_host.exe
# replaces it, so the check fails and all HWiNFO measures are disabled.
$procFiles = @(
  'GPU Meter\GpuMain.inc',
  'HWiNFO Meter\HWiNFO Meter.ini',
  'All CPU Meter\CpuMain.inc',
  'UPS Meter\UPS Meter.ini'
)
$procCnt = 0
foreach ($f in $procFiles) {
  $p = Join-Path $base $f
  if (Test-Path $p) {
    $c = [System.IO.File]::ReadAllText($p)
    $c2 = $c.Replace('ProcessName=HWiNFO64.exe','ProcessName=lhm_host.exe')
    if ($c2 -ne $c) { [System.IO.File]::WriteAllText($p,$c2,$enc); $procCnt++ }
  }
}
Write-Host "[0/4] Process detection patched in $procCnt file(s)." -ForegroundColor Green

# ---------- 1. HWiNFO.inc: remap GPU0 + GPU1 indices to 192-map 0-based ----------
$p = Join-Path $base '@Resources\HWiNFO.inc'
$c = [System.IO.File]::ReadAllText($p)
$r = @{
 # GPU0 (the active GPU Meter, GpuIndex=0)
 'HWiNFO_GPU0_Temp=63'='HWiNFO_GPU0_Temp=62'
 'HWiNFO_GPU0_CoreLoad=45'='HWiNFO_GPU0_CoreLoad=51'
 'HWiNFO_GPU0_MemoryUsage=46'='HWiNFO_GPU0_MemoryUsage=52'
 'HWiNFO_GPU0_MemoryAvailable=53'='HWiNFO_GPU0_MemoryAvailable=59'
 'HWiNFO_GPU0_MemoryAlloc=55'='HWiNFO_GPU0_MemoryAlloc=61'
 'HWiNFO_GPU0_FanUsage=27'='HWiNFO_GPU0_FanUsage=33'
 'HWiNFO_GPU0_GPUFanSpeed=29'='HWiNFO_GPU0_GPUFanSpeed=35'
 # GPU1
 'HWiNFO_GPU1_Temp=56'='HWiNFO_GPU1_Temp=62'
 'HWiNFO_GPU1_CoreVoltage=60'='HWiNFO_GPU1_CoreVoltage=66'
 'HWiNFO_GPU1_Clock=25'='HWiNFO_GPU1_Clock=31'
 'HWiNFO_GPU1_MemoryClock=26'='HWiNFO_GPU1_MemoryClock=32'
 'HWiNFO_GPU1_CoreLoad=45'='HWiNFO_GPU1_CoreLoad=51'
 'HWiNFO_GPU1_MemoryUsage=46'='HWiNFO_GPU1_MemoryUsage=52'
 'HWiNFO_GPU1_MemoryAvailable=53'='HWiNFO_GPU1_MemoryAvailable=59'
 'HWiNFO_GPU1_MemoryAlloc=55'='HWiNFO_GPU1_MemoryAlloc=61'
 'HWiNFO_GPU1_FanUsage=27'='HWiNFO_GPU1_FanUsage=33'
 'HWiNFO_GPU1_GPUFanSpeed=29'='HWiNFO_GPU1_GPUFanSpeed=35'
}
foreach($k in $r.Keys){ $c = $c.Replace($k,$r[$k]) }
[System.IO.File]::WriteAllText($p,$c,$enc)
Write-Host '[1/4] HWiNFO.inc  GPU0+GPU1 indices remapped.' -ForegroundColor Green

# ---------- 2. HWiNFO Meter Variables.inc: 5 concise sensors ----------
$p = Join-Path $base 'HWiNFO Meter\Variables.inc'
$c = [System.IO.File]::ReadAllText($p)
$lines = $c -split "`r`n"
$sn = @{ 1=25; 2=63; 3=167; 4=172; 5=173 }
for($i=0;$i -lt $lines.Count;$i++){
  if($lines[$i] -match '^Sensor(\d+)=(\d+)$'){
    $n=[int]$Matches[1]; if($sn.ContainsKey($n)){ $lines[$i]="Sensor$n=$($sn[$n])" }
  } elseif($lines[$i] -match '^SensorCount='){ $lines[$i]='SensorCount=5' }
}
[System.IO.File]::WriteAllText($p,($lines -join "`r`n"),$enc)
Write-Host '[2/4] Variables.inc  Sensor1-5 = CPU/GPU/CPU Fan/M/B CPU/M/B  (SensorCount=5).' -ForegroundColor Green

# ---------- 3. HWiNFO Meter.ini: custom labels via per-measure Substitute ----------
$p = Join-Path $base 'HWiNFO Meter\HWiNFO Meter.ini'
$c = [System.IO.File]::ReadAllText($p)
$lines = $c -split "`r`n"
$lb = @{ 1='CPU'; 2='GPU'; 3='CPU Fan'; 4='M/B CPU'; 5='M/B' }
$cur=0; $cnt=0
for($i=0;$i -lt $lines.Count;$i++){
  if($lines[$i] -match '^\[MeasureSensor(\d+)Label\]'){ $cur=[int]$Matches[1] }
  elseif($lines[$i] -match '^\['){ $cur=0 }
  elseif($lines[$i] -match '^Substitute=' -and $lb.ContainsKey($cur)){
    $lines[$i]='Substitute=".*":"'+$lb[$cur]+'"'; $cnt++
  }
}
[System.IO.File]::WriteAllText($p,($lines -join "`r`n"),$enc)
Write-Host "[3/4] HWiNFO Meter.ini  labels set ($cnt)." -ForegroundColor Green

# ---------- verify ----------
Write-Host "`n--- verify ---" -ForegroundColor Cyan
$hv = [System.IO.File]::ReadAllText((Join-Path $base '@Resources\HWiNFO.inc'))
Write-Host '  GPU0:' -ForegroundColor Cyan
foreach($k in 'Temp','CoreLoad','FanUsage','GPUFanSpeed'){ $m=[regex]::Match($hv,"HWiNFO_GPU0_$k=(\d+)"); Write-Host "    $k = $($m.Groups[1].Value)" }
$v = [System.IO.File]::ReadAllText((Join-Path $base 'HWiNFO Meter\Variables.inc'))
foreach($n in 1..5){ $m=[regex]::Match($v,"Sensor$n=(\d+)"); Write-Host "  Sensor$n = $($m.Groups[1].Value)" }
Write-Host "  SensorCount = $([regex]::Match($v,'SensorCount=(\d+)').Groups[1].Value)"
Write-Host "`nDone. Refresh Rainmeter skins (right-click > Refresh All) to pick up changes." -ForegroundColor Yellow
