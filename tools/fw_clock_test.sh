#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The whole clock path on the device image, in fm1-emu: MIDI Start and clock at BPM for 40 s (from 3.5 s,
# after the boot), every tick rounded to the emulator's millisecond and one in 200 lost, then where the
# kicks fall (tools/kick_grid.py). "left" is the wander around a straight line; the line's ppm is the
# codec's rate against the master (the FM-1 runs at 24 MHz / 544 = 44117.6 Hz: +399 ppm), not drift.
#   tools/fw_clock_test.sh [PACKAGE] [BPM] [OUT_DIR]     (about 15 minutes, one core)
# PRESS='ms:BUTTON,...' adds panel presses (fm1-emu names: HOME, FX, SCL, SEQ...), e.g. a mute of track 2:
#   PRESS='12000-12400:HOME,12100-12200:SCL'
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EMU="$LOCALAPPDATA/drelva-cc/fm1-emu/x/fm1-emu-0.5.1-windows-x86_64/fm1-emu.exe"
PKG="${1:-$ROOT/platform/build/drelva-vave.fwsc}"
BPM="${2:-134}"
OUT="${3:-$ROOT/build/fw-clock}"
PY="$LOCALAPPDATA/drelva-cc/venv/Scripts/python.exe"
mkdir -p "$OUT/work"
cd "$OUT"
"$PY" -c "
import random
random.seed(7)
P = 60000 / $BPM / 24
ev = []
for i in range(int(40000 / P)):
    t = 3500 + round(i * P)
    if i == 24: ev.append(f'{t - 3}:midi:fa')
    if i > 60 and random.random() < 0.005: continue
    ev.append(f'{t}:midi:f8')
extra = '$PRESS'
ev += extra.split(',') if extra else []
ev.sort(key=lambda e: int(e.split(':')[0].split('-')[0]))
open('keys.txt', 'w').write(','.join(ev))"
"$EMU" --fwsc "$PKG" --ms 44000 --keys "$(cat keys.txt)" --wav clock.wav > emu.txt 2>&1
grep -E "^cpu0|^wav" emu.txt
"$PY" "$ROOT/tools/kick_grid.py" clock.wav "$BPM"
