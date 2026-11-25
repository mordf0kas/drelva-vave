// SPDX-License-Identifier: GPL-3.0-only
// Does a track stay on the bar whatever is pressed, and when? For the switch-on machines of tracks 1, 3
// and 4 and each machine loadable on track 2 (internal clock, 134 BPM), two runs that differ only in WHEN something happened are compared over the
// same window afterwards; a machine whose sequence and tempo-synced motion follow the song position plays
// at the same times there, one that counts for itself is shifted (Diogo: "drift every time I make a new
// sequence, mute and unmute").
//   MUTE: muted from 2.0 s to 3.37 s against never muted     (compared from 5 s: the fade back in is over)
//   SEQ:  SEQ pressed at 2.0 s against at 2.61 s             (the same new pattern, pressed later)
// What is printed is the time between the two runs: their envelopes' best lag (oscillators run free, Diogo:
// never restarted, so the waves themselves may differ); within 3 ms passes, a 1/16 is 112 ms.
// usage: node tools/phase_test.mjs [machine index on track 2 ...]      (exit code 1 on failure)
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
const BTN = { FX: 2, HOME: 8, SEQ: 11, PLAY: 12, REC: 13 }, ENC_SELECT = 0, FS = 44100;

async function boot(machine, track) {
  const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
  const ex = instance.exports;
  ex._initialize();
  ex.web_boot(1023);
  const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
  press(BTN.FX + track);
  if (machine) { press(BTN.REC); for (let i = 0; i < machine; i++) ex.web_encoder(ENC_SELECT, 1); press(BTN.REC); }
  let at = 0;
  const run = {
    ex, press,
    to(seconds, keep) {                                        // render up to `seconds` of the run
      const end = Math.round(seconds * FS), out = [];
      while (at < end) {
        const n = Math.min(128, end - at);
        ex.web_render(n);
        if (keep) out.push(...new Float32Array(ex.memory.buffer, ex.web_stem(track), n));
        at += n;
      }
      return Float32Array.from(out);
    },
  };
  run.to(0.7);                                                  // the LOAD list applies after 0.7 s
  press(BTN.PLAY);
  return run;
}
// compared as envelopes (the level in 3 ms windows): oscillators run free (Diogo: never restarted), so
// the same note can start on another phase of its wave; what must match is when things sound
const envelope = (x) => {
  const w = 128, out = new Float64Array(Math.floor(x.length / w));
  for (let k = 0; k < out.length; k++) { let s = 0; for (let i = 0; i < w; i++) s += x[k * w + i] ** 2; out[k] = Math.sqrt(s / w); }
  return out;
};
// how far apart the two runs are in time: the lag (in 3 ms windows, within half a bar) where their envelopes
// line up best. 0 is on the bar; a pattern a 1/16 off is about 37 windows away.
const lag = (x, y) => {
  const a = envelope(x), b = envelope(y), ma = a.reduce((p, q) => p + q, 0) / a.length, mb = b.reduce((p, q) => p + q, 0) / b.length;
  let best = 0, bestC = -Infinity, energy = 0;
  for (let i = 0; i < a.length; i++) energy += (a[i] - ma) ** 2;
  if (energy < 1e-9) return NaN;
  for (let l = -300; l <= 300; l++) {
    let c = 0, e = 0;                              /* normalised: the same signal peaks at 0 */
    for (let i = 300; i < a.length - 300; i++) { c += (a[i] - ma) * (b[i + l] - mb); e += (b[i + l] - mb) ** 2; }
    c /= Math.sqrt(e + 1e-12);
    if (c > bestC) { bestC = c; best = l; }
  }
  return best;
};

let failed = 0;
const only = process.argv.slice(2).map(Number);
// the switch-on machines on tracks 1, 3 and 4 as they are, then every machine the menu walks to on track 2
const cases = [[0, 0], [0, 2], [0, 3]];
for (let m = 0; m < 16; m++) cases.push([m, 1]);
for (const [m, track] of cases) {
  if (only.length && !(track === 1 && only.includes(m))) continue;
  const a = await boot(m, track), b = await boot(m, track);
  a.to(2.0); b.to(2.0);
  b.ex.web_buttons(1 << BTN.HOME); b.ex.web_buttons(1 << BTN.HOME | 1 << (BTN.FX + track)); b.ex.web_buttons(0);   // mute
  a.to(3.37); b.to(3.37);
  b.ex.web_buttons(1 << BTN.HOME); b.ex.web_buttons(1 << BTN.HOME | 1 << (BTN.FX + track)); b.ex.web_buttons(0);   // unmute
  a.to(5); b.to(5);
  const mute = lag(a.to(9, true), b.to(9, true));
  const c = await boot(m, track), d = await boot(m, track);
  c.to(2.0); c.press(BTN.SEQ); d.to(2.61); d.press(BTN.SEQ);
  c.to(5); d.to(5);
  const seq = lag(c.to(9, true), d.to(9, true));
  const show = (x) => Number.isNaN(x) ? "silent" : `${(x * 128 / 44.1).toFixed(0)} ms`;
  const ok = (x) => Number.isNaN(x) || Math.abs(x) <= 1;
  console.log(`${ok(mute) && ok(seq) ? "ok  " : "FAIL"} track ${track + 1} machine ${m}: mute ${show(mute)}, seq ${show(seq)}`);
  if (!ok(mute) || !ok(seq)) failed++;
}
process.exit(failed ? 1 : 0);
