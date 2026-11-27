#!/bin/sh
# Builds tools/ble_sysex_test.c with emsdk (no host C compiler needed) and runs it with node.
set -e
cd "$(dirname "$0")/.."
EMCC="${EMCC:-$LOCALAPPDATA/drelva-cc/emsdk/upstream/emscripten/emcc}"
mkdir -p build
"$EMCC" -O1 -std=gnu99 -Wall -Wno-unused-function -s NODERAWFS=1 -s EXIT_RUNTIME=1 tools/ble_sysex_test.c -o build/ble_sysex_test.js
node build/ble_sysex_test.js
