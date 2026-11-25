// SPDX-License-Identifier: GPL-3.0-only
// How well the external clock is followed: renders with MIDI clock from an ideal master and measures
// where each of our 1/16 steps starts against the master's. Three links:
//   even      every tick late by a random 0..J ms (a USB or TRS clock with jitter)
//   ble       ticks gathered into Bluetooth connection events every I ms, all arriving together;
//             with timestamps (the platform passes each tick's own send time) and without
//   overruns  the device lost a half buffer now and then (dv_clock_skip); the grid must not drift
//   usage: node tools/clock_test.mjs [bpm] [seconds]
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const bpm = Number(process.argv[2] || 134), seconds = Number(process.argv[3] || 30);
const wasm = readFileSync((process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm")));
const FS = 44100, BLOCK = 64;

async function run(mode, param, stamped, drop = 0, slip = 0, lose = 0, change = null) {
  const stub = new Proxy({}, { get: () => () => 0 });
  const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
  const ex = instance.exports;
  ex._initialize();
  ex.web_boot(1023);
  let rnd = 12345;
  const rand = () => ((rnd = (rnd * 1103515245 + 12345) >>> 0) / 4294967296);
  const tick = FS * 60 / bpm / 24, t0 = 4410;
  // change: [at s, to BPM, over s]: the master's tempo moves (0 s: a jump)
  const tickAt = (t) => {
    if (!change) return tick;
    const [at, to, over] = change, f = over ? Math.min(1, Math.max(0, (t / FS - at) / over)) : (t / FS >= at ? 1 : 0);
    return FS * 60 / (bpm + (to - bpm) * f) / 24;
  };
  // each tick: [the master's time, when it reaches us]
  const ticks = [], master = [];
  for (let k = 0, t = t0; t < seconds * FS; k++, t += tickAt(t)) {
    master.push(t);
    let at = t;
    if (mode === "even") at = t + rand() * param * FS / 1000;
    if (mode === "ble") { const iv = param * FS / 1000; at = Math.ceil((t + 1) / iv) * iv; }   // in order, per event
    if (k > 30 && rand() < drop) continue;          // a lost tick
    const shift = slip && t > 10 * FS ? slip * FS / 1000 : 0;   // from 10 s our audio is `slip` ms behind the master
    ticks.push([t + shift, at + shift]);
  }
  ticks.sort((a, b) => a[1] - b[1]);
  const steps = [];
  let next = 0, sample = 0, last = 0, started = false;
  while (sample < seconds * FS) {
    while (next < ticks.length && ticks[next][1] <= sample) {
      const [t] = ticks[next++];
      const ago = stamped ? Math.max(0, Math.round(sample - t)) : 0;
      if (!started) { ex.web_midi_late(0xFA, ago); started = true; }
      ex.web_midi_late(0xF8, ago);
    }
    if (lose && sample > 2 * FS && rand() < lose) {   // an overrun on the device: a half buffer (128) never rendered
      ex.web_clock_skip(128);
      sample += 128;
      continue;
    }
    ex.web_render_block();
    sample += BLOCK;
    const s = ex.web_last_step();
    if (s !== last) { steps.push(s); last = s; }
  }
  // offset of each step from the master's nearest 1/16 (its grid moved by the slip from 10 s), after 6 s
  const step = tick * 6, off = [], when = [];
  const grid = master.filter((_, k) => k % 6 === 0);
  for (const s of steps) if (s > 6 * FS) {
    if (change) {                                   // against the master's own 1/16s, wherever its tempo went
      let best = grid[0];
      for (const g of grid) if (Math.abs(g - s) < Math.abs(best - s)) best = g;
      off.push((s - best) * 1000 / FS); when.push(s);
      continue;
    }
    const g = t0 + (slip && s > 10 * FS ? slip * FS / 1000 : 0), k = Math.round((s - g) / step);
    off.push((s - (g + k * step)) * 1000 / FS); when.push(s);
  }
  const mean = off.reduce((a, b) => a + b, 0) / off.length;
  // drift: where the steps sit in the last 10 s against the first 10 s (after the settle)
  const avg = (sel) => { const v = off.filter((_, i) => sel(when[i])); return v.reduce((a, b) => a + b, 0) / Math.max(1, v.length); };
  const drift = avg((w) => w > seconds * FS - 10 * FS) - avg((w) => w < 16 * FS);
  const wander = Math.max(...off.map((o) => Math.abs(o - mean)));
  const sd = Math.sqrt(off.reduce((a, b) => a + (b - mean) ** 2, 0) / off.length);
  let back = 0;                                     // after the slip: until steps are within 0.5 ms of the end
  if (slip) { const fin = off[off.length - 1]; off.forEach((o, i) => { if (when[i] > 10 * FS && Math.abs(o - fin) > 0.5) back = (when[i] - 10 * FS) / FS; }); }
  if (change) { const at = change[0] * FS, fin = avg((w) => w > seconds * FS - 10 * FS); off.forEach((o, i) => { if (when[i] > at && Math.abs(o - fin) > 1) back = (when[i] - at) / FS; }); }
  if (process.env.DUMP) off.forEach((o, i) => { if (when[i] > (change ? change[0] - 1 : 6) * FS && when[i] < (change ? change[0] + 6 : 12) * FS) console.log((when[i] / FS).toFixed(3), o.toFixed(2)); });
  return { mean, wander, sd, n: off.length, back, drift };
}

const cases = [["even", 0, 0], ["even", 10, 0], ["even", 20, 0], ["ble", 15, 0], ["ble", 30, 0], ["ble", 45, 0],
               ["ble", 15, 1], ["ble", 30, 1], ["ble", 45, 1], ["ble", 90, 1], ["even", 1, 0, 0, 3],
               ["even", 1, 1, 0, 0, 0.01], ["even", 1, 1, 0, 0, 0.05], ["ble", 30, 1, 0, 0, 0.05],
               ["even", 1, 0, 0.002], ["even", 1, 0, 0.01], ["ble", 30, 1, 0.005], ["ble", 30, 0, 0.005],
               ["even", 1, 0, 0, 0, 0, [20, bpm + 6, 8]], ["even", 1, 0, 0, 0, 0, [20, bpm - 34, 0]],
               ["even", 1, 0, 0, 0, 0, [20, bpm / 2, 0]], ["even", 1, 0, 0, 0, 0, [20, bpm * 0.55, 0]],
               ["even", 1, 0, 0.01, 0, 0, [20, bpm + 10, 0]]];
console.log(`${bpm} BPM, ${seconds} s`);
for (const [m, p, st, drop, slip, lose, change] of cases) {
  const name0 = `${m}${p}${st ? "s" : ""}${drop ? "d" + drop : ""}${change ? "c" + Math.round(change[1]) : ""}`;
  if (process.env.ONLY && process.env.ONLY !== name0) continue;
  const r = await run(m, p, st, drop || 0, slip || 0, lose || 0, change);
  const name = (m === "even" ? `even, up to ${p} ms late` : `BLE every ${p} ms${st ? ", timestamped" : ""}`) +
               (drop ? `, ${drop * 100}% lost` : "") + (slip ? `, a ${slip} ms slip at 10 s` : "") +
               (lose ? `, ${lose * 100}% halves lost` : "") +
               (change ? `, to ${Math.round(change[2] ? change[1] : change[1])} BPM ${change[2] ? `over ${change[2]} s` : "at once"}` : "");
  console.log(`${name.padEnd(44)} late ${r.mean.toFixed(1).padStart(6)} ms  wander ±${r.wander.toFixed(1).padStart(5)} ms  sd ${r.sd.toFixed(2)} ms  drift ${r.drift.toFixed(1).padStart(5)} ms  (${r.n} steps)${slip || change ? `  back in ${r.back.toFixed(2)} s` : ""}`);
}
