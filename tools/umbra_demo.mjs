// SPDX-License-Identifier: GPL-3.0-only
// Umbra on track 2: plays its line, writes the stem (OUT_umbra.wav) and the full mix (OUT_mix.wav).
// usage: node tools/umbra_demo.mjs OUT [seconds] [steps from Bleeps: 12 Umbra, 2 Liga, 7 Pulsar]
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
const BTN = { SCL: 3, PLAY: 12, REC: 13 }, FS = 44100;
// HOME + the first six white keys choose tracks 1..6, the first six black keys mute them (dv_core.c)
const TRACK_KEY = [0, 2, 4, 6, 7, 9], MUTE_KEY = [1, 3, 5, 8, 10, 13];
const homeKey = (ex, key) => { ex.web_buttons(1 << 8); ex.web_keys(1 << key); ex.web_keys(0); ex.web_buttons(0); };
const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
homeKey(ex, TRACK_KEY[1]);                                 // track 2
press(BTN.REC); for (let i = 0; i < Number(process.argv[4] || 12); i++) ex.web_encoder(0, 1); press(BTN.REC);   // Bleeps -> Umbra (or argv[4])
press(BTN.PLAY);
const total = Math.round(Number(process.argv[3] || 16) * FS);
const stem = new Float32Array(total), mix = new Float32Array(total);
for (let done = 0; done < total; done += 128) {
  const n = Math.min(128, total - done);
  ex.web_render(n);
  stem.set(new Float32Array(ex.memory.buffer, ex.web_stem(1), n), done);
  mix.set(new Float32Array(ex.memory.buffer, ex.web_out_l(), n), done);
}
function wav(path, a) {
  let peak = 0, bad = 0; for (const v of a) { if (!Number.isFinite(v)) bad++; else peak = Math.max(peak, Math.abs(v)); }
  const pcm = Buffer.alloc(44 + a.length * 2);
  pcm.write("RIFF", 0); pcm.writeUInt32LE(36 + a.length * 2, 4); pcm.write("WAVEfmt ", 8);
  pcm.writeUInt32LE(16, 16); pcm.writeUInt16LE(1, 20); pcm.writeUInt16LE(1, 22); pcm.writeUInt32LE(FS, 24);
  pcm.writeUInt32LE(FS * 2, 28); pcm.writeUInt16LE(2, 32); pcm.writeUInt16LE(16, 34); pcm.write("data", 36);
  pcm.writeUInt32LE(a.length * 2, 40);
  for (let i = 0; i < a.length; i++) pcm.writeInt16LE(Math.round(Math.max(-1, Math.min(1, a[i] || 0)) * 32767), 44 + i * 2);
  writeFileSync(path, pcm);
  console.log(`${path}: ${(a.length / FS).toFixed(1)} s, peak ${peak.toFixed(2)}, bad ${bad}`);
}
wav(`${process.argv[2]}_umbra.wav`, stem);
wav(`${process.argv[2]}_mix.wav`, mix);
