# SPDX-License-Identifier: GPL-3.0-only
# Install a firmware package on the FM-1 over USB-MIDI with Melodee's installer (platform/tools/fm1_install.py).
#   tools\install-fw.ps1 -Info                  what the connected FM-1 runs (reads only)
#   tools\install-fw.ps1                        installs platform\build\drelva-vave.fwsc
#   tools\install-fw.ps1 -Eco                   installs platform\build\ecossistema.fwsc (the second OS)
#   tools\install-fw.ps1 -Package FM-1.fwsc     back to the official V15 (M-VAVE's file, unmodified)
# Needs the vave-venv with mido and python-rtmidi. Close Ableton and anything else using MIDI first.
param([switch]$Info, [switch]$Eco, [string]$Package)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$py = Join-Path $env:LOCALAPPDATA "drelva-cc\vave-venv\Scripts\python.exe"
$tool = Join-Path $root "platform\tools\fm1_install.py"
if (-not (Test-Path $py)) { throw "no Python at $py" }
if ($Info) { & $py $tool --info; exit $LASTEXITCODE }
if (-not $Package) {
    $name = if ($Eco) { "ecossistema.fwsc" } else { "drelva-vave.fwsc" }
    $Package = Join-Path $root "platform\build\$name"
}
if (-not (Test-Path $Package)) { throw "no package at $Package" }
# The update loader writes the resource region (the Bluetooth radio program) from the package itself;
# Melodee's editor-command fallback for it is not in Drelva, so that step is skipped
& $py $tool $Package --no-resources
exit $LASTEXITCODE
