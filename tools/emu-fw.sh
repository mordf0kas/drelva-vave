#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Run the device image in fm1-emu (joakimeriksson/fm1-emu, MIT; Windows release unpacked in
# %LOCALAPPDATA%\drelva-cc\fm1-emu): boot, press PLAY, go to SYSTEM, save the sound and screens.
#   tools/emu-fw.sh [OUT_DIR] [PACKAGE]   (default: build/fw-emu, platform/build/drelva-vave.fwsc)
# SYSTEM's AUDIO line shows the load the firmware itself measures (the emulator's timing, not a
# real FM-1's: the real number comes from the device).
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EMU="$LOCALAPPDATA/drelva-cc/fm1-emu/x/fm1-emu-0.5.1-windows-x86_64/fm1-emu.exe"
OUT="${1:-$ROOT/build/fw-emu}"
PKG="${2:-$ROOT/platform/build/drelva-vave.fwsc}"
[ -x "$EMU" ] || { echo "no fm1-emu at $EMU"; exit 1; }
mkdir -p "$OUT/work"
cd "$OUT"
"$EMU" --fwsc "$PKG" --ms 7000 --keys '1500:PLAY,3000:ARP,3300:ARP' --snap 1200,2800,6900 \
    --wav fw.wav > emu.txt 2>&1
grep -E "^cpu0|^time|^wav|lcd frames" emu.txt
ls work
