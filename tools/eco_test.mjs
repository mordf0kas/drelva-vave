// SPDX-License-Identifier: GPL-3.0-only
// Ecossistema over a long run, at the corners of its knobs: the population of each species once a
// second, how long each was extinct, the level, NaN and the largest sample-to-sample jump (a click).
//   node tools/eco_test.mjs [minutes per case]       (needs tools/build-emu.sh --eco)
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const minutes = Number(process.argv[2] || 10);
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu-eco/drelva-vave.wasm"));
const FS = 44100, NAMES = ["PLANKT", "CORAL", "JELLY", "EEL", "SHARK", "WHALE"];

// knob turns per case: [track 1..6 or 0 for all, page, knob 0..3, steps]
const CASES = {
  "defaults": [],
  "no sun": [[1, 0, 0, -200]],
  "full sun": [[1, 0, 0, 200]],
  "mutate max": [[1, 0, 1, 200]],
  "starving": [[0, 1, 2, 200]],
  "no births": [[0, 1, 0, -200]],
  "crowded": [[0, 1, 3, 10], [0, 1, 0, 200], [1, 0, 0, 200]],
};

async function run(name, turns) {
  const stub = new Proxy({}, { get: () => () => 0 });
  const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
  const ex = instance.exports;
  ex._initialize();
  ex.web_boot(1023);
  const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
  for (const [track, page, knob, n] of turns) {
    for (const t of track ? [track] : [1, 2, 3, 4, 5, 6]) {
      press(1 + t);                                    // FX SCL ENV LFO EDIT GLO: tracks 1..6
      for (let i = 0; i < 6; i++) press(0);            // OCT- to the first page
      for (let i = 0; i < page; i++) press(1);
      ex.web_encoder(2 + knob, n);
    }
  }
  press(12);                                           // PLAY
  const blocks = Math.round(minutes * 60 * FS / 64), perSec = Math.round(FS / 64);
  const pops = NAMES.map(() => []);
  let peak = 0, sum = 0, n = 0, nan = 0, jump = 0, prev = 0;
  for (let b = 0; b < blocks; b++) {
    ex.web_render_block();
    // the mix is not kept by web_render_block; read the stems' sum through web_render instead every second
    if (b % perSec === 0) for (let s = 0; s < 6; s++) pops[s].push(ex.web_population(s));
  }
  // audio checks on a final 20 s through the normal path
  for (let i = 0; i < 20 * FS / 1024; i++) {
    ex.web_render(1024);
    const l = new Float32Array(ex.memory.buffer, ex.web_out_l(), 1024);
    for (const x of l) {
      if (!Number.isFinite(x)) { nan++; continue; }
      peak = Math.max(peak, Math.abs(x)); sum += x * x; n++;
      jump = Math.max(jump, Math.abs(x - prev)); prev = x;
    }
  }
  const line = pops.map((p, s) => {
    const ext = p.filter((v) => v === 0).length / p.length;
    return `${NAMES[s]} ${Math.min(...p)}-${Math.max(...p)} avg ${(p.reduce((a, c) => a + c, 0) / p.length).toFixed(1)} out ${(ext * 100).toFixed(0)}%`;
  });
  const allGone = pops[0].map((_, i) => pops.every((p) => p[i] === 0)).filter(Boolean).length;
  console.log(`${name.padEnd(12)} rms ${Math.sqrt(sum / n).toFixed(3)} peak ${peak.toFixed(3)} jump ${jump.toFixed(3)}${nan ? ` NaN ${nan}` : ""}` +
              `${allGone ? `  EMPTY SEA ${allGone} s` : ""}\n    ${line.join("\n    ")}`);
}

for (const [name, turns] of Object.entries(CASES)) await run(name, turns);
