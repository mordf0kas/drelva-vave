# Installing Drelva Vave on an FM-1

**Status (2026-11-23): installed and running on one FM-1** (Diogo's; `-Info` read `FM-1_015`
before, so step 1 was not needed there). Bluetooth (added after) has not been tried on hardware.
Updating Drelva over Drelva uses the same path as Melodee over Melodee (the running firmware's update
entry, then Melodee's loader); not yet tried.

Earlier status: The package `platform/build/drelva-vave.fwsc`
(identity `FM-1_770`) has run in fm1-emu: it boots, draws, plays and saves presets on both flash
parts (the old Puya and the one in units with the logo under the screen). With every master effect
on, CPU reads 47 % and no audio block is late. Use it at your own risk.

Each step below says whether it has been tried. "Melodee's path" means the code and steps are
Melodee 1.6.1's, unchanged, but not yet tried with this package.

## What you need

- The official **V15** file `FM-1.fwsc` from M-VAVE. Keep it: it is the way back. Its SHA-256 must
  be `db1642b2b6fa5c2cccb11ffd13878068bb28601678d3644049f99dc40e7edb8a`
  (PowerShell: `Get-FileHash FM-1.fwsc`).
- M-VAVE's own updater, to go from V16 to V15.
- A USB **data** cable. Close Ableton and every other app that uses MIDI.
- This PC: `tools\install-fw.ps1` (uses the vave-venv, which has mido and python-rtmidi).

## Steps

1. **From V16 to V15, with M-VAVE's updater.** *Not tried here.* Only M-VAVE's updater can write
   between V16 and V15. V16 has a bigger image and its own boot head, so the custom installers
   (Melodee's, TransitFM1's) refuse it. TransitFM1's notes report that going from V16 back to V15
   worked. They also say V15 may then play one note at a time, because V16 changes V15's settings
   record. That only matters if you stay on V15.
2. **Check what the FM-1 runs:** `tools\install-fw.ps1 -Info`. *Tried in tests only.* It should
   print `FM-1_015  [running]`. This step only reads.
3. **Install Drelva Vave:** `tools\install-fw.ps1`, then answer `y`. *Melodee's path.* Step 1 only
   reads the package, and nothing is written if it stops there. Step 2 writes, so do not unplug.
   At the end it prints `done: the FM-1 runs FM-1_770`.
4. **First test on the unit:**
   - the boot screen, then PLAY;
   - every button, the keys and the knobs;
   - SAVE and load a preset;
   - SYSTEM (ARP twice): the AUDIO line shows CPU and LATE;
   - USB audio: 6 inputs in Ableton.

## The way back

- **To stock:** `tools\install-fw.ps1 -Package C:\path\to\FM-1.fwsc`. *Melodee's path* ("Return
  to official V15"). This puts the unit on V15. From there, M-VAVE's updater takes it to V16.
- **Never put another custom firmware straight over Drelva Vave.** Go to V15 (or TransitFM1) first.

## If something goes wrong

- **The install is cut off.** Replug the cable and run the same command again; the update loader
  finishes the write. The loader is Melodee's, unchanged, and still answers `ota-FM-1_900`. That is
  why the package's own identity (`FM-1_770`) appears only after the install. *Melodee's path.*
- **The FM-1 comes up in update mode.** Hold **OCT−** alone while switching on: three short
  key-light flashes mean update mode. Then run the install again. *Melodee's boot stub; not tried
  with Drelva Vave.*
- **Black screen.** Use Melodee's direct USB recovery (`fm1-recover`, the Melodee 1.4.0 release)
  with `FM-1.fwsc`. It needs the FM-1 in ROM UBOOT and the WinUSB driver (Zadig) for `4c4a:8057`
  only. It saves a full flash backup before writing. See `base/docs/RECOVERY.md`. In Drelva Vave,
  holding OCT− and OCT+ together for 5 s asks for ROM UBOOT. *Not tried.*

## Backups

Stock V16 has no backup export. The only full copy of the flash is the one `fm1-recover` makes in
ROM UBOOT. The rollback is the official V15 file above, not V16. To return to V16 itself, M-VAVE's
updater has to write it.

## Source

Drelva Vave is GPL-3.0-only. The source for this package is in this repository (`src/`,
`platform/`). It is based on Melodee 1.6.1 (keremimo/melodee).
