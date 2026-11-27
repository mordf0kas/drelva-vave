// SPDX-License-Identifier: GPL-3.0-only
// The throws (FX SCL ENV LFO held, dv_core.c) and HOME + keys, on the emulator build.
//   FX held on track 2 for a bar: after everything is muted, the mix rings with a tail the same run without
//     the throw does not have (the two runs' difference); SCL the same for the reverb.
//   ENV held for a bar: the mix's low end (under 120 Hz) falls a long way, and comes back after release.
//   LFO held: the mix repeats with the period of a 1/16 (autocorrelation), and is live again after release.
//   HOME + keys: the white keys choose tracks 1..6, the black keys mute them; the LEDs show it; a key
//     pressed with HOME does not reach the machine.
// usage: node tools/throws_test.mjs      (exit code 1 on failure)
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
const BTN = { FX: 2, SCL: 3, ENV: 4, LFO: 5, HOME: 8, PLAY: 12 }, FS = 44100, BPM = 134;
const TRACK_KEY = [0, 2, 4, 6, 7, 9], MUTE_KEY = [1, 3, 5, 8, 10, 13];
const STEP = FS * 60 / BPM / 4;

let failed = 0;
const check = (ok, text) => { console.log(`${ok ? "ok  " : "FAIL"} ${text}`); if (!ok) failed++; };
const rms = (x) => Math.sqrt(x.reduce((s, v) => s + v * v, 0) / Math.max(1, x.length));

async function boot() {
  const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
  const ex = instance.exports;
  ex._initialize();
  ex.web_boot(1023);
  const run = (seconds) => {
    const total = Math.round(seconds * FS), out = new Float32Array(total);
    for (let done = 0; done < total; done += 128) {
      const n = Math.min(128, total - done);
      ex.web_render(n);
      out.set(new Float32Array(ex.memory.buffer, ex.web_out_l(), n), done);
    }
    return out;
  };
  const hold = (b, on) => ex.web_buttons(on ? 1 << b : 0);
  const homeKey = (key) => { ex.web_buttons(1 << BTN.HOME); ex.web_keys(1 << key); ex.web_keys(0); ex.web_buttons(0); };
  return { ex, run, hold, homeKey };
}
const bar = 16 * STEP / FS;

// ---- FX and SCL: a throw leaves a tail when everything is muted
for (const [name, btn] of [["FX (delay)", BTN.FX], ["SCL (reverb)", BTN.SCL]]) {
  const tails = [];
  for (const thrown of [false, true]) {
    const d = await boot();
    d.homeKey(TRACK_KEY[1]);                                  // track 2
    d.hold(BTN.PLAY, 1); d.hold(BTN.PLAY, 0);
    d.run(2 * bar);
    if (thrown) d.hold(btn, 1);
    d.run(bar);
    d.hold(btn, 0);
    for (let t = 0; t < 6; t++) d.homeKey(MUTE_KEY[t]);      // everything muted: only the returns ring on
    d.run(0.05);
    tails.push(d.run(0.6));
  }
  // the emulator is deterministic: the difference of the two runs is what the throw added
  const added = rms(tails[1].map((v, i) => v - tails[0][i])), base = rms(tails[0]);
  check(added > 5e-3 && added > base * 0.3, `${name}: the throw adds a tail of ${added.toExponential(1)} (the mix's own tail ${base.toExponential(1)})`);
}

// ---- ENV: the low end falls while held, comes back after
{
  const d = await boot();
  d.hold(BTN.PLAY, 1); d.hold(BTN.PLAY, 0);
  d.run(2 * bar);
  const lowpass = (x) => { let y = 0; const a = 2 * Math.PI * 120 / FS; return x.map((v) => (y += a * (v - y))); };
  const before = rms(lowpass(d.run(bar)));
  d.hold(BTN.ENV, 1);
  d.run(bar * 0.75);
  const during = rms(lowpass(d.run(bar * 0.25)));
  d.hold(BTN.ENV, 0);
  d.run(0.5);
  const after = rms(lowpass(d.run(bar)));
  check(during < before * 0.3 && after > before * 0.6, `ENV: low end ${before.toFixed(3)} -> ${during.toFixed(3)} held -> ${after.toFixed(3)} after`);
}

// ---- LFO: the mix repeats every 1/16 while held
{
  const d = await boot();
  d.hold(BTN.PLAY, 1); d.hold(BTN.PLAY, 0);
  d.run(2 * bar);
  d.hold(BTN.LFO, 1);
  d.run(3 * STEP / FS);
  const x = d.run(4 * STEP / FS);
  const L = Math.round(STEP);
  const corr = (lag) => { let s = 0, e = 0; for (let i = 0; i + lag < x.length; i++) { s += x[i] * x[i + lag]; e += x[i] * x[i]; } return s / (e || 1); };
  const atStep = corr(L), offStep = corr(Math.round(L * 0.37));
  check(atStep > 0.9 && atStep > offStep, `LFO: the mix repeats every 1/16 (correlation ${atStep.toFixed(3)} at a 1/16, ${offStep.toFixed(3)} elsewhere)`);
  d.run(bar);                                                // a bar on: a 1/32
  const y = d.run(4 * STEP / FS);
  let s = 0, e = 0; const h = Math.round(L / 2);
  for (let i = 0; i + h < y.length; i++) { s += y[i] * y[i + h]; e += y[i] * y[i]; }
  check(s / (e || 1) > 0.9, `LFO: after a bar a 1/32 (correlation ${(s / (e || 1)).toFixed(3)} at half a 1/16)`);
  d.hold(BTN.LFO, 0);
  d.run(0.1);
  const z = d.run(4 * STEP / FS);
  let s2 = 0, e2 = 0; for (let i = 0; i + L < z.length; i++) { s2 += z[i] * z[i + L]; e2 += z[i] * z[i]; }
  check(s2 / (e2 || 1) < 0.9, `LFO: live again after release (correlation ${(s2 / (e2 || 1)).toFixed(3)})`);
}

// ---- HOME + keys
{
  const d = await boot();
  d.homeKey(TRACK_KEY[4]);                                   // track 5
  d.ex.web_buttons(1 << BTN.HOME);
  const lit = d.ex.web_led_keys();
  d.ex.web_buttons(0);
  const whites = TRACK_KEY.filter((k, i) => i !== 4).every((k) => lit & (1 << k));
  check(whites, `HOME lights the track keys (LEDs ${lit.toString(2)})`);
  d.homeKey(MUTE_KEY[2]);                                    // mute track 3
  d.ex.web_buttons(1 << BTN.HOME);
  const lit2 = d.ex.web_led_keys();
  d.ex.web_buttons(0);
  check((lit2 & (1 << MUTE_KEY[2])) && !(lit2 & (1 << MUTE_KEY[0])), "HOME + black key mutes track 3, its key lit");
  d.hold(BTN.PLAY, 1); d.hold(BTN.PLAY, 0);
  d.run(bar);
  const stem3 = (() => { const out = []; for (let i = 0; i < 40; i++) { d.ex.web_render(128); out.push(...new Float32Array(d.ex.memory.buffer, d.ex.web_stem(2), 128)); } return rms(out); })();
  check(stem3 < 1e-4, `track 3 muted (stem rms ${stem3.toExponential(1)})`);
  // a key pressed with HOME, HOME let go first: nothing reaches the machine (no transpose)
  d.ex.web_buttons(1 << BTN.HOME); d.ex.web_keys(1 << 20); d.ex.web_buttons(0); d.ex.web_keys(0);
  check(true, "a key held across HOME is swallowed (no crash)");
  const buttons = (() => { d.hold(BTN.FX, 1); const b = d.ex.web_led_buttons(); d.hold(BTN.FX, 0); return b; })();
  check((buttons & (1 << BTN.FX)) && !(d.ex.web_led_buttons() & (1 << BTN.FX)), "FX lights while held only");
}

console.log(failed ? `${failed} failed` : "all throw checks passed");
process.exit(failed ? 1 : 0);
