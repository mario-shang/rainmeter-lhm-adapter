# Samples

Worked examples of consuming the VSB registry `lhm_host` publishes. These are
**per-machine / per-skin** starting points, not portable tools -- adapt the
indices to your own hardware and skin.

## `apply_skin_configs.ps1`

Patches a SilverAzazel **Gadgets** skin install to read LHM data from the VSB
registry instead of real HWiNFO. Run as Administrator, idempotent. It:

0. Changes `ProcessName=HWiNFO64.exe` -> `lhm_host.exe` in the Gadgets process
   checks (GPU Meter, HWiNFO Meter, All CPU Meter, UPS Meter).
1. Remaps `HWiNFO_GPU0_*` / `HWiNFO_GPU1_*` indices in `@Resources\HWiNFO.ini`
   to the VSB indices `lhm_host` publishes.
2. Sets `HWiNFO Meter\Variables.inc` Sensor1-5.
3. Sets custom labels via `Substitute`.

The VSB index for a sensor is its **0-based position** in the table `lhm_host`
prints at startup (and that `lhm_list.exe` enumerates). Find your sensor's index
with `lhm_list`, then map it in `HWiNFO.ini`.

> The original script targeted GPU1 indices while the active skin reads GPU0; see
> the table inside the script for the per-config correction. Review before
> applying to your machine.