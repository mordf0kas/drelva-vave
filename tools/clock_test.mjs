// SPDX-License-Identifier: GPL-3.0-only
// How well the external clock is followed: renders with MIDI clock from an ideal master and measures
// where each of our 1/16 steps starts against the master's. Three links:
//   even      every tick late by a random 0..J ms (a USB or TRS clock with jitter)
//   ble       ticks gathered into Bluetooth connection events every I ms, all arriving together;
//             with timestamps (the platform passes each tick's own send time) and without
//   usage: node tools/clock_test.mjs [bpm] [seconds]
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const bpm = Number(process.argv[2] || 134), seconds = Number(process.argv[3] || 30);
const wasm = readFileSync((process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm")));
const FS = 44100, BLOCK = 64;

async function run(mode, param, stamped, drop = 0) {
  const stub = new Proxy({}, { get: () => () => 0 });
  const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
  const ex = instance.exports;
  ex._initialize();
  ex.web_boot(1023);
  let rnd = 12345;
  const rand = () => ((rnd = (rnd * 1103515245 + 12345) >>> 0) / 4294967296);
  const tick = FS * 60 / bpm / 24, t0 = 4410;
  // each tick: [the master's time, when it reaches us]
  const ticks = [];
  for (let k = 0; t0 + k * tick < seconds * FS; k++) {
    const t = t0 + k * tick;
    let at = t;
    if (mode === "even") at = t + rand() * param * FS / 1000;
    if (mode === "ble") { const iv = param * FS / 1000; at = Math.ceil((t + 1) / iv) * iv; }   // in order, per event
    if (k > 30 && rand() < drop) continue;          // a lost tick
    ticks.push([t, at]);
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
    ex.web_render_block();
    sample += BLOCK;
    const s = ex.web_last_step();
    if (s !== last) { steps.push(s); last = s; }
  }
  // offset of each step from the master's nearest 1/16, after 6 s to settle
  const step = tick * 6, off = [];
  for (const s of steps) if (s > 6 * FS) { const k = Math.round((s - t0) / step); off.push((s - (t0 + k * step)) * 1000 / FS); }
  const mean = off.reduce((a, b) => a + b, 0) / off.length;
  const wander = Math.max(...off.map((o) => Math.abs(o - mean)));
  const sd = Math.sqrt(off.reduce((a, b) => a + (b - mean) ** 2, 0) / off.length);
  return { mean, wander, sd, n: off.length };
}

const cases = [["even", 0, 0], ["even", 10, 0], ["even", 20, 0], ["ble", 15, 0], ["ble", 30, 0], ["ble", 45, 0],
               ["ble", 15, 1], ["ble", 30, 1], ["ble", 45, 1], ["ble", 90, 1]];
console.log(`${bpm} BPM, ${seconds} s`);
for (const [m, p, st, drop] of cases) {
  const r = await run(m, p, st, drop || 0);
  const name = (m === "even" ? `even, up to ${p} ms late` : `BLE every ${p} ms${st ? ", timestamped" : ""}`) +
               (drop ? `, ${drop * 100}% lost` : "");
  console.log(`${name.padEnd(30)} late ${r.mean.toFixed(1).padStart(6)} ms  wander ±${r.wander.toFixed(1).padStart(5)} ms  sd ${r.sd.toFixed(2)} ms  (${r.n} steps)`);
}
