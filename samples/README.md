# Samples

Worked examples of consuming the VSB registry `lhm_host` publishes. These are
**per-machine / per-skin** starting points, not portable tools -- adapt to your
own hardware and skin.

## `apply_skin_configs.ps1`

Patches a SilverAzazel **Gadgets** skin install to read LHM data from the VSB
registry instead of real HWiNFO. Run as Administrator (lhm_host must be
running), idempotent. It **derives every VSB index by sensor name from the live
registry**, so it self-heals when the LHM sensor set changes (D3D engines,
drives, or network adapters come and go) -- re-run it whenever the skin looks
misaligned.

It:

0. Changes `ProcessName=HWiNFO64.exe` -> `lhm_host.exe` in the Gadgets process
   checks (GPU Meter, HWiNFO Meter, All CPU Meter, UPS Meter).
1. Sets `HWiNFO_GPU0_*` / `HWiNFO_GPU1_*` in `@Resources\HWiNFO.inc` by matching
   the desired sensor (e.g. GPU Core temperature, GPU Fan 1 RPM).
2. Sets `HWiNFO Meter\Variables.inc` Sensor1-5 (Fan Meter defaults) by name.
3. Sets custom labels via `Substitute`.

Edit the `$gpuMap` / `$fanMap` tables near the top of the script to repoint a
config or a Fan Meter slot (e.g. to your CPU fan header). Set `$base` to your
Gadgets skin folder. The script reads `HKCU\SOFTWARE\HWiNFO64\VSB`, which
`lhm_host` writes -- so start `lhm_host` before running it.