// SPDX-License-Identifier: GPL-3.0-only
// Does a track stay on the bar whatever is pressed, and when? For the switch-on machines of tracks 1, 3
// and 4 and each machine loadable on track 2 (internal clock, 134 BPM), two runs that differ only in WHEN something happened are compared over the
// same window afterwards; a machine whose sequence and tempo-synced motion follow the song position plays
// at the same times there, one that counts for itself is shifted (Diogo: "drift every time I make a new
// sequence, mute and unmute").
//   MUTE: muted from 2.0 s to 3.37 s against never muted     (compared from 5 s: the fade back in is over)
//   SEQ:  SEQ pressed at 2.0 s against at 2.61 s             (the same new pattern, pressed later)
// What is printed is how many 1/16s apart the two runs play (0 passes). DV_BPM: the tempo of the build's
// OS (Breaks: DV_BPM=86).
// usage: node tools/phase_test.mjs [machine index on track 2 ...]      (exit code 1 on failure)
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
const BTN = { FX: 2, HOME: 8, SEQ: 11, PLAY: 12, REC: 13 }, ENC_SELECT = 0, FS = 44100;
// HOME + the first six white keys choose tracks 1..6, the first six black keys mute them (dv_core.c)
const TRACK_KEY = [0, 2, 4, 6, 7, 9], MUTE_KEY = [1, 3, 5, 8, 10, 13];
const homeKey = (ex, key) => { ex.web_buttons(1 << 8); ex.web_keys(1 << key); ex.web_keys(0); ex.web_buttons(0); };

async function boot(machine, track) {
  const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
  const ex = instance.exports;
  ex._initialize();
  ex.web_boot(1023);
  const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
  homeKey(ex, TRACK_KEY[track]);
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
// compared as onsets: the spectral flux, how much the spectrum (50 Hz .. 4 kHz, in dB) grows from one
// 11.6 ms frame to the next. A note starting or changing pitch shows, even on a legato voice whose level
// hardly moves; oscillators run free (Diogo: never restarted), so the same note can start on another phase
// of its wave and two detuned ones beat differently, which the flux hardly sees.
const W = 512, N = 1024;
function fft(re, im) {
  const n = re.length;
  for (let i = 1, j = 0; i < n; i++) {
    let bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { [re[i], re[j]] = [re[j], re[i]]; [im[i], im[j]] = [im[j], im[i]]; }
  }
  for (let len = 2; len <= n; len <<= 1) {
    const a = -2 * Math.PI / len, wr = Math.cos(a), wi = Math.sin(a);
    for (let i = 0; i < n; i += len) {
      let cr = 1, ci = 0;
      for (let k = 0; k < len / 2; k++) {
        const ur = re[i + k], ui = im[i + k], vr = re[i + k + len / 2] * cr - im[i + k + len / 2] * ci, vi = re[i + k + len / 2] * ci + im[i + k + len / 2] * cr;
        re[i + k] = ur + vr; im[i + k] = ui + vi; re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
        const t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
      }
    }
  }
}
const onsets = (x) => {
  const frames = Math.floor((x.length - N) / W), o = new Float64Array(frames), lo = Math.round(50 * N / 44100), hi = Math.round(4000 * N / 44100);
  let last = null;
  for (let f = 0; f < frames; f++) {
    const re = new Float64Array(N), im = new Float64Array(N);
    for (let i = 0; i < N; i++) re[i] = x[f * W + i] * (0.5 - 0.5 * Math.cos(2 * Math.PI * i / N));
    fft(re, im);
    const mag = new Float64Array(hi - lo);
    for (let b = lo; b < hi; b++) mag[b - lo] = 10 * Math.log10(re[b] * re[b] + im[b] * im[b] + 1e-9);
    if (last) { let s = 0; for (let b = 0; b < mag.length; b++) s += Math.max(0, mag[b] - last[b]); o[f] = s; }
    last = mag;
  }
  return o;
};
// how many 1/16s apart the two runs are: the shift, in whole 1/16s within half a bar, where their onsets
// line up best (an off pattern is off by whole steps; less than a step is the waves, not the time)
const STEP = 44100 * 15 / Number(process.env.DV_BPM || 134) / W;
const lag = (x, y) => {
  const a = onsets(x), b = onsets(y), ma = a.reduce((p, q) => p + q, 0) / a.length, mb = b.reduce((p, q) => p + q, 0) / b.length;
  let energy = 0;
  for (let i = 0; i < a.length; i++) energy += (a[i] - ma) ** 2;
  if (energy < 1e-12) return NaN;
  const span = Math.ceil(8 * STEP) + 1;
  let best = 0, bestC = -Infinity;
  for (let k = -8; k <= 8; k++) {
    const l = Math.round(k * STEP);
    let c = 0, e = 0;                              /* normalised: the same signal peaks at 0 */
    for (let i = span; i < a.length - span; i++) { c += (a[i] - ma) * (b[i + l] - mb); e += (b[i + l] - mb) ** 2; }
    c /= Math.sqrt(e + 1e-12);
    if (c > bestC) { bestC = c; best = k; }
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
  homeKey(b.ex, MUTE_KEY[track]);   // mute
  a.to(3.37); b.to(3.37);
  homeKey(b.ex, MUTE_KEY[track]);   // unmute
  a.to(5); b.to(5);
  const mute = lag(a.to(15, true), b.to(15, true));
  const c = await boot(m, track), d = await boot(m, track);
  c.to(2.0); c.press(BTN.SEQ); d.to(2.61); d.press(BTN.SEQ);
  c.to(5); d.to(5);
  const seq = lag(c.to(15, true), d.to(15, true));
  const show = (x) => Number.isNaN(x) ? "silent" : `${x} x 1/16`;
  const ok = (x) => Number.isNaN(x) || x === 0;
  console.log(`${ok(mute) && ok(seq) ? "ok  " : "FAIL"} track ${track + 1} machine ${m}: mute ${show(mute)}, seq ${show(seq)}`);
  if (!ok(mute) || !ok(seq)) failed++;
}
process.exit(failed ? 1 : 0);
