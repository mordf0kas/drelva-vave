// SPDX-License-Identifier: GPL-3.0-only
// Pum on its own: loads it on track 2, fires keys stopped, then plays its sequence; writes the stem.
// usage: node tools/pum_demo.mjs OUT.wav
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
const BTN = { SCL: 3, SEQ: 11, PLAY: 12, REC: 13 }, FS = 44100;
const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const press = (b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
const chunks = [];
function render(seconds) {
  const total = Math.round(seconds * FS), out = new Float32Array(total);
  for (let done = 0; done < total; done += 128) {
    const n = Math.min(128, total - done);
    ex.web_render(n);
    out.set(new Float32Array(ex.memory.buffer, ex.web_stem(1), n), done);
  }
  chunks.push(out);
  return out;
}
press(BTN.SCL);                                           // track 2
press(BTN.REC); for (let i = 0; i < 7; i++) ex.web_encoder(0, 1); press(BTN.REC);   // Bleeps -> Pum
render(0.5);
for (const key of [14, 9, 20, 4]) { ex.web_keys(1 << key); render(0.1); ex.web_keys(0); render(1.4); }
press(BTN.PLAY); render(8); press(BTN.SEQ); render(8);
const all = new Float32Array(chunks.reduce((s, c) => s + c.length, 0));
let at = 0; for (const c of chunks) { all.set(c, at); at += c.length; }
let peak = 0, bad = 0; for (const v of all) { if (!Number.isFinite(v)) bad++; else peak = Math.max(peak, Math.abs(v)); }
const pcm = Buffer.alloc(44 + all.length * 2);
pcm.write("RIFF", 0); pcm.writeUInt32LE(36 + all.length * 2, 4); pcm.write("WAVEfmt ", 8);
pcm.writeUInt32LE(16, 16); pcm.writeUInt16LE(1, 20); pcm.writeUInt16LE(1, 22); pcm.writeUInt32LE(FS, 24);
pcm.writeUInt32LE(FS * 2, 28); pcm.writeUInt16LE(2, 32); pcm.writeUInt16LE(16, 34); pcm.write("data", 36);
pcm.writeUInt32LE(all.length * 2, 40);
for (let i = 0; i < all.length; i++) pcm.writeInt16LE(Math.round(Math.max(-1, Math.min(1, all[i] || 0)) * 32767), 44 + i * 2);
writeFileSync(process.argv[2], pcm);
console.log(`${process.argv[2]}: ${(all.length / FS).toFixed(1)} s, peak ${peak.toFixed(2)}, bad ${bad}`);
