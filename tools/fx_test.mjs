// SPDX-License-Identifier: GPL-3.0-only
// The master effects one after another on the default song: renders a stereo WAV with a segment per
// setting (the switch happens mid-play, so clicks at the change are in it too) and checks each
// segment for NaN, overload and silence.
// usage: node tools/fx_test.mjs OUT.wav [seconds per segment]
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const out = process.argv[2];
const seg = Number(process.argv[3] || 8);
if (!out) throw new Error("usage: node tools/fx_test.mjs OUT.wav [seconds]");

const stub = new Proxy({}, { get: () => () => 0 });
const wasm = readFileSync((process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm")));
const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);

const BTN = { OCT_DN: 0, OCT_UP: 1, ARP: 10, PLAY: 12 };
const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
const KNOB = [2, 3, 4, 5];
const page = (p) => { for (let i = 0; i < 8; i++) press(BTN.OCT_DN); for (let i = 0; i < p; i++) press(BTN.OCT_UP); };
const knob = (k, n) => ex.web_encoder(KNOB[k], n);
const MAX = 300, MIN = -300;

press(BTN.ARP);      // the master
press(BTN.PLAY);
// pages: 0 DELAY, 1 REVERB, 2 MOD, 3 CORPUS, 4 OUTPUT, 5 GLUE
const steps = [
  ["dry (as before)", () => {}],
  ["chorus", () => { page(2); knob(1, 10); knob(2, 30); knob(3, MAX); }],
  ["flanger", () => { page(2); knob(0, 1); knob(1, 10); knob(2, MAX); }],
  ["phaser", () => { page(2); knob(0, 1); knob(1, 20); }],
  ["mod off, corpus", () => { page(2); knob(3, MIN); page(3); knob(1, MAX); knob(3, 70); }],
  ["corpus bright", () => { page(3); knob(0, 5); knob(2, MAX); knob(3, MAX); }],
  ["corpus off, glue", () => { page(3); knob(3, MIN); page(5); knob(0, MAX); knob(3, MAX); }],
  ["glue chaos", () => { page(5); knob(1, MIN); knob(2, MAX); }],
  ["everything, long delay", () => { page(0); knob(0, MAX); knob(1, 30); page(2); knob(3, 60); page(3); knob(3, 40); }],
];

const fs = 44100, per = Math.round(seg * fs), total = per * steps.length;
const L = new Float32Array(total), R = new Float32Array(total);
let fail = 0;
for (let s = 0; s < steps.length; s++) {
  steps[s][1]();
  let peak = 0, sum = 0, nan = 0;
  for (let done = 0; done < per; done += 128) {
    const n = Math.min(128, per - done);
    ex.web_render(n);
    const l = new Float32Array(ex.memory.buffer, ex.web_out_l(), n), r = new Float32Array(ex.memory.buffer, ex.web_out_r(), n);
    for (let i = 0; i < n; i++) {
      const a = l[i], b = r[i];
      if (!Number.isFinite(a) || !Number.isFinite(b)) nan++;
      peak = Math.max(peak, Math.abs(a), Math.abs(b));
      sum += a * a + b * b;
      L[s * per + done + i] = a; R[s * per + done + i] = b;
    }
  }
  const rms = Math.sqrt(sum / (2 * per));
  const bad = nan || peak > 1.0001 || rms < 0.01;
  if (bad) fail++;
  console.log(`${bad ? "FAIL" : "ok  "} ${steps[s][0].padEnd(24)} peak ${peak.toFixed(3)}  rms ${rms.toFixed(3)}${nan ? `  NaN ${nan}` : ""}`);
}

const pcm = Buffer.alloc(44 + total * 4);
pcm.write("RIFF", 0); pcm.writeUInt32LE(36 + total * 4, 4); pcm.write("WAVEfmt ", 8);
pcm.writeUInt32LE(16, 16); pcm.writeUInt16LE(1, 20); pcm.writeUInt16LE(2, 22); pcm.writeUInt32LE(fs, 24);
pcm.writeUInt32LE(fs * 4, 28); pcm.writeUInt16LE(4, 32); pcm.writeUInt16LE(16, 34); pcm.write("data", 36); pcm.writeUInt32LE(total * 4, 40);
for (let i = 0; i < total; i++) {
  pcm.writeInt16LE(Math.max(-32767, Math.min(32767, Math.round(L[i] * 32767))), 44 + i * 4);
  pcm.writeInt16LE(Math.max(-32767, Math.min(32767, Math.round(R[i] * 32767))), 46 + i * 4);
}
writeFileSync(out, pcm);
console.log(fail ? `${fail} segment(s) failed` : `all ${steps.length} segments ok -> ${out}`);
process.exit(fail ? 1 : 0);
