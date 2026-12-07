// SPDX-License-Identifier: GPL-3.0-only
// KEYS on the emulator build, without a browser. On track 2, for each synth machine (loaded in turn):
//   EDIT turns KEYS on; the middle G key and the A above are played with the transport stopped and their
//   pitch is measured on the track's stem (G at the machine's register, A a whole tone up).
// Then on Elastico: PLAY, SEQ (REC), three notes played at known times, REC off; the next bar must
// play them back on the same 1/16s (and nothing where nothing was played), and EDIT back to the
// sequencer must sound again.
// usage: node tools/keys_test.mjs      (exit code 1 on failure)
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
const BTN = { OCT_UP: 1, SCL: 3, EDIT: 6, GLO: 7, HOME: 8, SAVE: 9, SEQ: 11, PLAY: 12, REC: 13 }, ENC_SELECT = 0, FS = 44100;
const KEY_G = 14;
// HOME + the first six white keys choose tracks 1..6, the first six black keys mute them (dv_core.c)
const TRACK_KEY = [0, 2, 4, 6, 7, 9], MUTE_KEY = [1, 3, 5, 8, 10, 13];
const homeKey = (ex, key) => { ex.web_buttons(1 << 8); ex.web_keys(1 << key); ex.web_keys(0); ex.web_buttons(0); };

const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
function render(seconds, track = 1) {
  const total = Math.round(seconds * FS), out = new Float32Array(total);
  for (let done = 0; done < total; done += 128) {
    const n = Math.min(128, total - done);
    ex.web_render(n);
    out.set(new Float32Array(ex.memory.buffer, ex.web_stem(track), n), done);
  }
  return out;
}
// the fundamental by autocorrelation (difference function, first clear dip), 45 .. 1500 Hz
function pitch(x) {
  const lo = Math.floor(FS / 1500), hi = Math.ceil(FS / 45), n = x.length - hi;
  const d = new Float64Array(hi + 1);
  for (let lag = lo; lag <= hi; lag++) {
    let s = 0;
    for (let i = 0; i < n; i++) { const e = x[i] - x[i + lag]; s += e * e; }
    d[lag] = s;
  }
  let energy = 0;
  for (let i = 0; i < n; i++) energy += x[i] * x[i];
  if (energy < 1e-6) return 0;
  // cumulative mean normalised difference (YIN)
  const c = new Float64Array(hi + 1);
  let sum = 0;
  for (let lag = 1; lag <= hi; lag++) { sum += d[lag] || 0; c[lag] = lag < lo ? 1 : d[lag] * lag / (sum || 1); }
  let best = -1;
  for (let lag = lo; lag < hi; lag++) if (c[lag] < 0.2 && c[lag] <= c[lag + 1]) { best = lag; break; }
  if (best < 0) { best = lo; for (let lag = lo; lag <= hi; lag++) if (c[lag] < c[best]) best = lag; }
  const a = c[best - 1], b = c[best], e = c[best + 1], den = a - 2 * b + e;
  return FS / (best + (den ? 0.5 * (a - e) / den : 0));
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
const semis = (hz) => 12 * Math.log2(hz / 440) + 69;          // MIDI note number
const pc = (midi) => ((Math.round(midi) % 12) + 12) % 12;
const rms = (x) => Math.sqrt(x.reduce((s, v) => s + v * v, 0) / Math.max(1, x.length));

let failed = 0;
const check = (ok, text) => { console.log(`${ok ? "ok  " : "FAIL"} ${text}`); if (!ok) failed++; };

// tracks 5 and 6 (Umbra, Liga at switch-on) emptied first, so the walk below meets every synth on track 2
homeKey(ex, TRACK_KEY[1]);                                     // track 2
for (let t = 0; t < 3; t++) { ex.web_buttons(1 << BTN.OCT_UP); ex.web_buttons(0); }   // track 5
for (let t = 0; t < 2; t++) {
  ex.web_buttons(1 << BTN.REC); ex.web_buttons(0); for (let i = 0; i < 20; i++) ex.web_encoder(ENC_SELECT, -1);   // one step a detent: down to EMPTY
  ex.web_buttons(1 << BTN.REC); ex.web_buttons(0);
  ex.web_buttons(1 << BTN.OCT_UP); ex.web_buttons(0);          // then track 6
}
homeKey(ex, TRACK_KEY[1]);                                     // track 2 (Bleeps)
// one turn of the MACHINE menu from Bleeps walks: Elastico, Liga, Mini Atlantis, Perc Box, Phrase Box,
// Prisma, Pulsar, (Sismo Box is on track 1) Stab Box, (Swarm Engine and Textura are on tracks 4 and 3) TFAM, Umbra
const order = ["BLEEPS", "ELASTICO", "LIGA", "MINI ATLANTIS", "PERC BOX", "PHRASE BOX", "PRISMA", "PULSAR", "STAB BOX", "TFAM", "UMBRA"];
const synths = new Set(["BLEEPS", "ELASTICO", "LIGA", "MINI ATLANTIS", "PRISMA", "PULSAR", "STAB BOX", "TFAM", "UMBRA"]);
function note(key, seconds) {
  ex.web_keys(1 << key);
  const x = render(seconds);
  ex.web_keys(0);
  render(0.4);                                                 // let it ring out
  return x;
}
for (let i = 0; i < order.length; i++) {
  if (i) { press(BTN.REC); ex.web_encoder(ENC_SELECT, 1); press(BTN.REC); }   // the next machine
  const name = order[i];
  if (!synths.has(name)) continue;
  render(0.3);
  press(BTN.EDIT);                                             // KEYS
  render(0.6);                                                 // whatever the sequencer left rings out
  // the plucked voices are measured early; Bleeps, Elastico, Prisma, TFAM and Umbra once their pitch has settled
  const [from, to] = name === "BLEEPS" || name === "ELASTICO" || name === "PRISMA" || name === "TFAM" || name === "UMBRA" ? [0.12, 0.42] : [0.02, 0.2];
  const g = note(KEY_G, 0.5).subarray(Math.round(from * FS), Math.round(to * FS));
  const a = note(KEY_G + 2, 0.5).subarray(Math.round(from * FS), Math.round(to * FS));
  // Stab Box a chord: its root alone in 70 .. 130 Hz; Umbra its G2 drone; Liga its lowest mode (G3), the others inharmonic
  const measure = name === "STAB BOX" || name === "TFAM" || name === "UMBRA" || name === "PULSAR" ? (x) => peak(x, 70, 130) : name === "LIGA" ? (x) => peak(x, 150, 260) : pitch;
  const fg = measure(g), fa = measure(a), step = semis(fa) - semis(fg);
  check(fg > 0 && pc(semis(fg)) === 7 && Math.abs(step - 2) < 0.35,
        `${name}: G key ${fg.toFixed(1)} Hz (midi ${semis(fg).toFixed(2)}), A key ${step.toFixed(2)} semitones up`);
  press(BTN.EDIT);                                             // back to the sequencer
}

// recording, on Elastico
// back from Umbra: TFAM, Stab Box, Pulsar, Prisma, Phrase Box, Perc Box, Mini Atlantis, Liga, Elastico
press(BTN.REC);
for (let i = 0; i < 9; i++) ex.web_encoder(ENC_SELECT, -1);
press(BTN.REC);
press(BTN.EDIT);
render(0.5);
const stepLen = FS * 60 / 134 / 4;                              // 134 BPM
press(BTN.PLAY);
press(BTN.SEQ);                                                // REC
// play on steps 0, 6 (a little late) and 11 (a little early) of the second bar; each held one 1/16
const plan = [[0, 0.1, KEY_G], [6, 0.3, KEY_G + 5], [11, -0.3, KEY_G + 7]];
const firstBar = 16 * stepLen;
let at = 0;
const play = (n) => { render(n / FS); at += n; };
// the clock starts with the first block after PLAY: the first 1/16 is at sample 0 of the run
for (const [s, off, key] of plan) {
  const when = Math.round(firstBar + (s + off) * stepLen);
  play(when - at);
  ex.web_keys(1 << key);
  play(Math.round(stepLen * 0.8));
  ex.web_keys(0);
}
play(Math.round(2 * firstBar) - at);                            // to the end of the second bar
press(BTN.SEQ);                                                // REC off
const bar3 = render(16 * stepLen / FS);
// onsets: the level in each 1/16 against the one before
const level = [];
for (let s = 0; s < 16; s++) level.push(rms(bar3.subarray(Math.round(s * stepLen), Math.round(s * stepLen + stepLen * 0.5))));
const hits = level.map((v, s) => v > 0.02 && v > 1.6 * (level[s - 1] ?? 0) ? s : -1).filter((s) => s >= 0);
console.log("  bar 3 level per 1/16:", level.map((v) => v.toFixed(2)).join(" "));
check(JSON.stringify(hits) === JSON.stringify([0, 6, 11]), `ELASTICO: the lane plays back on 1/16s ${hits.join(", ")} (want 0, 6, 11)`);
// what the lane holds, read from the key lights in the middle of each recorded 1/16
let pos = 0;
const lit = [];
for (const [s16, , key] of plan) {
  const mid = Math.round((s16 + 0.5) * stepLen);
  render((mid - pos) / FS); pos = mid;
  lit.push([ex.web_led_keys(), 1 << key]);
}
render((16 * stepLen - pos) / FS);
check(lit.every(([got, want]) => got === want), `ELASTICO: the lane holds the keys played (lights ${lit.map(([g]) => Math.log2(g)).join(", ")}, want ${plan.map((p) => p[2]).join(", ")})`);
press(BTN.EDIT);                                               // the sequencer again
const seq = render(2 * 16 * stepLen / FS);
check(rms(seq) > 0.02, `ELASTICO: back on the sequencer it plays (rms ${rms(seq).toFixed(3)})`);

// a preset keeps KEYS and the lane: store, clear the lane and leave KEYS, load, and the lights come back
press(BTN.EDIT);                                               // KEYS again (the lane is still there)
press(BTN.SAVE); press(BTN.SAVE);                              // slot 1
ex.web_buttons(1 << BTN.HOME); ex.web_buttons((1 << BTN.HOME) | (1 << BTN.SEQ)); ex.web_buttons(0);   // clear
press(BTN.EDIT);                                               // the sequencer
press(BTN.SAVE); press(BTN.OCT_UP);                            // load slot 1
press(BTN.PLAY); press(BTN.PLAY);                              // restart: the lane from its first 1/16
render(0.05);
pos = 0;
const back = [];
for (const [s16, , key] of plan) {
  const mid = Math.round((s16 + 0.5) * stepLen);
  render((mid - pos) / FS); pos = mid;
  back.push(ex.web_led_keys() === 1 << key);
}
check(back.every(Boolean) && (ex.web_led_buttons() & (1 << BTN.EDIT)) !== 0, `preset: KEYS and the lane come back (${back.join(", ")})`);

// a machine swapped away while it holds a note lets it go: hold a key, load another machine, let go, load
// it back, stop; it must fall silent (and Bleeps back on its sequencer must still decay)
const load = (turn) => { press(BTN.REC); ex.web_encoder(ENC_SELECT, turn); press(BTN.REC); };
function swapWhileHeld(name, away, keys) {
  if (!(ex.web_led_buttons() & (1 << BTN.PLAY))) press(BTN.PLAY);
  if (!(ex.web_led_buttons() & (1 << BTN.EDIT))) press(BTN.EDIT);
  render(0.3);
  ex.web_keys(1 << KEY_G);
  render(0.3);
  load(away);                                                  // another machine, the key still down
  ex.web_keys(0);
  render(0.2);
  load(-away);                                                 // back
  if (!keys) press(BTN.EDIT);                                  // the sequencer
  press(BTN.PLAY);                                             // stop
  const tail = render(3).subarray(Math.round(2.5 * FS));
  check(rms(tail) < 0.003, `${name}: swapped away with a key held, then stopped: silent (rms ${rms(tail).toFixed(4)})`);
}
swapWhileHeld("ELASTICO", 1, true);                            // Elastico, Liga, back
load(-1);                                                      // Bleeps
swapWhileHeld("BLEEPS", 1, false);                             // Bleeps, Elastico, back; then on its sequencer
// the MIXER: GLO opens it, KNOB 2 sets track 2's level (shown on its MIX page), GLO closes it
if (ex.web_led_buttons() & (1 << BTN.EDIT)) press(BTN.EDIT);  // its sequencer
if (!(ex.web_led_buttons() & (1 << BTN.PLAY))) press(BTN.PLAY);
const loud = render(2).subarray(FS);
press(BTN.GLO);
check((ex.web_led_buttons() & (1 << BTN.GLO)) !== 0 && rms(loud) > 0.01, `MIXER: GLO opens it (GLO lit); track 2 playing (rms ${rms(loud).toFixed(3)})`);
for (let i = 0; i < 100; i++) ex.web_encoder(3, -1);          // KNOB 2 to 0
render(0.5);
const quiet = render(1);
press(BTN.GLO);
check(rms(quiet) === 0 && (ex.web_led_buttons() & (1 << BTN.GLO)) === 0, `MIXER: KNOB 2 at 0 silences track 2 (rms ${rms(quiet)}), GLO closes it`);
process.exit(failed ? 1 : 0);
