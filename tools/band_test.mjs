// SPDX-License-Identifier: GPL-3.0-only
// Band drawing must give the same picture as drawing the whole screen: check every track,
// the master, SYSTEM, the preset page and moments in the middle of animations, for several band heights.
//   node tools/band_test.mjs
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const stub = new Proxy({}, { get: () => () => 0 });
const { instance } = await WebAssembly.instantiate(readFileSync((process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"))),
  { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
const run = (s) => { for (let n = Math.round(s * 44100 / 128); n > 0; n--) ex.web_render(128); };
let checks = 0, failed = 0;
const check = (what) => {
  for (const rows of [1, 7, 40, 64, 120, 240]) {
    const bad = ex.web_band_test(rows);
    checks++;
    if (bad) { failed++; console.log(`${what}, bands of ${rows}: ${bad} pixels differ`); }
  }
};
press(12); run(1.0);                                  // PLAY
for (let t = 0; t < 8; t++) {                         // tracks 1-6, MASTER, SYSTEM
  ex.web_encoder(0, 1); run(0.02); check(`selection ${t + 1}, sliding`);
  run(0.6); check(`selection ${t + 1}`);
  press(1); run(0.03); check(`selection ${t + 1}, next page`);
}
ex.web_encoder(0, -8); ex.web_encoder(2, 9); run(0.01); check("knob turning");
for (let m = 0; m < 13; m++) {                        // every machine's picture: walk the MACHINE menu on track 1
  press(13); ex.web_encoder(0, 1); press(13); run(0.6); check(`machine menu step ${m + 1}`);
}
press(9); run(0.05); check("presets");
console.log(failed ? `band test: ${failed} of ${checks} failed` : `band test: ${checks} checks, all identical`);
process.exit(failed ? 1 : 0);
