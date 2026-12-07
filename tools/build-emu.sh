#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Build Drelva Vave for the browser: the core as WebAssembly on the drawn FM-1.
#   tools/build-emu.sh           ->  build/emu/{index.html, worklet.js, drelva-vave.wasm}
#   tools/build-emu.sh --base    ->  the unmodified Melodee emulator in base/build/emu (reference)
# Needs Emscripten in %LOCALAPPDATA%\drelva-cc\emsdk and Python (a venv is created beside it).
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CC_DIR="$LOCALAPPDATA/drelva-cc"
VENV="$CC_DIR/vave-venv"
[ -d "$VENV" ] || python -m venv "$VENV"
PY="$VENV/Scripts/python.exe"
"$PY" -m pip install -q --disable-pip-version-check -r "$ROOT/base/tools/requirements-build.txt"
. "$CC_DIR/emsdk/emsdk_env.sh" >/dev/null 2>&1
# Upstream scripts read UTF-8 files with the platform default encoding; force UTF-8 on Windows.
export PYTHONUTF8=1

if [ "$1" = "--base" ]; then
    # Pillow's Raqm text layout needs fribidi-0.dll on Windows; keep a copy in $VENV/fribidi.
    [ -f "$VENV/fribidi/fribidi-0.dll" ] || { echo "missing $VENV/fribidi/fribidi-0.dll"; exit 1; }
    PATH="$VENV/fribidi:$PATH"; export PATH
    cd "$ROOT/base"
    PYTHON="$PY" sh web/emu/build.sh
    exit 0
fi

cd "$ROOT"
# --breaks: the second OS, Breaks (src/eco in place of src/machines), into build/emu-breaks; the tools take
# its wasm with DV_WASM=build/emu-breaks/drelva-vave.wasm
OUT=build/emu; MACHINES="src/machines/*.c"; FLAGS=""
MACHINES="src/machines/*.c"    # every OS is in the image; --breaks starts in the second (Breaks)
if [ "$1" = "--breaks" ]; then OUT=build/emu-breaks; FLAGS="-DDV_DEFAULT_OS=1"; fi
mkdir -p build/gen "$OUT"
"$PY" tools/gen_font.py build/gen/dv_font.h
emcc -O2 -ffp-contract=off -std=gnu99 -Wall -Wextra -Werror=double-promotion -Ibuild/gen -Isrc $FLAGS \
    --no-entry -sSTANDALONE_WASM -sSTACK_SIZE=262144 -sINITIAL_MEMORY=4194304 -sFILESYSTEM=0 \
    -o "$OUT/drelva-vave.wasm" emu/dv_web.c src/*.c $MACHINES
cp emu/worklet.js emu/apps.html emu/mirror.html "$OUT/"
if [ "$1" = "--breaks" ]; then
    sed -e 's/drelva-vave-presets/breaks-presets/g' -e 's/<title>[^<]*</<title>Breaks</' emu/index.html > "$OUT/index.html"
else
    cp emu/index.html "$OUT/"
fi
echo "emu: $OUT ($(wc -c < "$OUT/drelva-vave.wasm" | tr -d ' ') B wasm)"
