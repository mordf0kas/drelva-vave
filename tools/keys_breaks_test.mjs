// SPDX-License-Identifier: GPL-3.0-only
// KEYS on Breaks OS (build/emu-breaks): Reese (track 2), Atmos (3), Hoover (4) and Keys (loaded on track 4).
// For each: EDIT turns KEYS on with the transport stopped; the middle G key and the A above are played and
// measured on the track's stem. The middle G is the machine's home note, its root (E at switch-on); A is a
// whole tone up. Then the sequencer must sound again after EDIT, and KEYS must hold it silent while playing.
// usage: node tools/keys_breaks_test.mjs      (exit code 1 on failure; needs tools/build-emu.sh --breaks)
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu-breaks/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
const BTN = { FX: 2, SCL: 3, ENV: 4, LFO: 5, EDIT: 6, PLAY: 12, REC: 13 }, ENC_SELECT = 0, FS = 44100, KEY_G = 14;
// HOME + the first six white keys choose tracks 1..6, the first six black keys mute them (dv_core.c)
const TRACK_KEY = [0, 2, 4, 6, 7, 9], MUTE_KEY = [1, 3, 5, 8, 10, 13];
const homeKey = (ex, key) => { ex.web_buttons(1 << 8); ex.web_keys(1 << key); ex.web_keys(0); ex.web_buttons(0); };

const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
function render(seconds, track) {
  const total = Math.round(seconds * FS), out = new Float32Array(total);
  for (let done = 0; done < total; done += 128) {
    const n = Math.min(128, total - done);
    ex.web_render(n);
    if (track != null) out.set(new Float32Array(ex.memory.buffer, ex.web_stem(track), n), done);
  }
  return out;
}
// the strongest frequency between lo and hi (Hann window, 0.25 Hz steps)
function peak(x, lo, hi) {
  let best = 0, bestMag = -1;
  for (let f = lo; f <= hi; f += 0.25) {
    let re = 0, im = 0;
    const w = 2 * Math.PI * f / FS;
    for (let i = 0; i < x.length; i++) {
      const h = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / (x.length - 1));
      re += x[i] * h * Math.cos(w * i); im += x[i] * h * Math.sin(w * i);
    }
    const m = re * re + im * im;
    if (m > bestMag) { bestMag = m; best = f; }
  }
  return best;
}
// how many semitones the whole spectrum of b sits above a's (log-frequency magnitudes, 60 .. 1600 Hz in
// 1/10 semitones, the shift that lines them up best): for chords and detuned stacks, where no single peak holds
function logSpec(x) {
  const out = [];
  for (let s = 0; s <= 570; s++) {
    const f = 60 * 2 ** (s / 120), w = 2 * Math.PI * f / FS;
    let re = 0, im = 0;
    for (let i = 0; i < x.length; i++) {
      const h = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / (x.length - 1));
      re += x[i] * h * Math.cos(w * i); im += x[i] * h * Math.sin(w * i);
    }
    out.push(Math.log(1e-9 + Math.sqrt(re * re + im * im)));
  }
  return out;
}
function shift(a, b) {
  const A = logSpec(a), B = logSpec(b);
  let best = 0, bestC = -Infinity;
  for (let k = 0; k <= 50; k++) {
    let c = 0;
    for (let s = 0; s + k < A.length; s++) c += A[s] * B[s + k];
    c /= A.length - k;
    if (c > bestC) { bestC = c; best = k; }
  }
  return best / 10;
}
const semis = (hz) => 12 * Math.log2(hz / 440) + 69;
const pc = (midi) => ((Math.round(midi) % 12) + 12) % 12;
const rms = (x) => Math.sqrt(x.reduce((s, v) => s + v * v, 0) / Math.max(1, x.length));
let failed = 0;
const check = (ok, text) => { console.log(`${ok ? "ok  " : "FAIL"} ${text}`); if (!ok) failed++; };

// band: where the note's root partial is the strongest; the window is measured after the attack
const cases = [
  { name: "REESE", btn: BTN.SCL, track: 1, band: [110, 200], win: [0.15, 0.45] },    // heard by its 3rd: B2 over E1
  { name: "ATMOS", btn: BTN.ENV, track: 2, band: [70, 100], win: [0.6, 0.9] },       // E2, swelling
  { name: "HOOVER", btn: BTN.LFO, track: 3, band: [140, 200], win: [0.3, 0.5], want: null },   // four saws spread apart: no single peak, the shift only
];
function measureCase(c, keys) {
  render(0.3);
  press(BTN.EDIT);
  render(1.0);                                                  // what the sequencer left rings out
  const hold = (key) => { ex.web_keys(1 << key); const x = render(c.win[1] + 0.05, c.track); ex.web_keys(0); render(1.2); return x.subarray(Math.round(c.win[0] * FS), Math.round(c.win[1] * FS)); };
  const g = hold(KEY_G), a = hold(KEY_G + 2);
  const fg = peak(g, c.band[0], c.band[1]), step = shift(g, a);
  const want = c.want === null ? null : c.want ?? (c.name === "REESE" ? 11 : 4);         // Reese: its 3rd harmonic, B over the E root
  check(rms(g) > 1e-3 && (want === null || pc(semis(fg)) === want) && Math.abs(step - 2) < 0.3,
        `${c.name}: G key ${want === null ? "sounds" : fg.toFixed(1) + " Hz (pc " + pc(semis(fg)) + ")"}, A key ${step.toFixed(2)} semitones up`);
  // KEYS rests the sequencer: playing, nothing comes until a key
  press(BTN.PLAY);
  render(0.5);
  const quiet = rms(render(2.0, c.track));
  press(BTN.PLAY);
  check(quiet < 2e-3, `${c.name}: silent in KEYS while playing (rms ${quiet.toExponential(1)})`);
  press(BTN.EDIT);                                              // back to the sequencer
  if (keys) return;
  press(BTN.PLAY);
  render(0.5);
  const back = rms(render(4.0, c.track));
  press(BTN.PLAY);
  render(1.5);
  check(back > 2e-3, `${c.name}: the sequencer plays again after EDIT (rms ${back.toExponential(1)})`);
}
for (const c of cases) { homeKey(ex, TRACK_KEY[c.track]); measureCase(c); }

// Keys: load it on track 4. The MACHINE menu passes over the machines other tracks hold, so the next one
// after Hoover (Atmos, Breaks and Reese are on tracks 3, 1, 2; FX before it) is Keys
homeKey(ex, TRACK_KEY[3]);
press(BTN.REC); ex.web_encoder(ENC_SELECT, 1); press(BTN.REC);
render(0.2);
measureCase({ name: "KEYS", btn: BTN.LFO, track: 3, band: [185, 210], win: [0.05, 0.3], want: null }, true);   // MIN 9 over E: its lowest note is G3

console.log(failed ? `${failed} failed` : "all keys checks passed");
process.exit(failed ? 1 : 0);
