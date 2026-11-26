// SPDX-License-Identifier: GPL-3.0-only
// The screen in motion: run tools/shot.mjs-style actions, then record frames of the screen while it
// plays and write them as one file of raw frames (240 x 240 RGB565, the panel's byte order, one after
// the other) for tools/anim_gif.py.
//   node tools/anim.mjs OUT.raw SECONDS FPS ACTION...      (actions as tools/shot.mjs; DV_WASM, DV_OS)
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const [out, seconds, fps, ...actions] = process.argv.slice(2);
const stub = new Proxy({}, { get: () => () => 0 });
const { instance } = await WebAssembly.instantiate(readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm")),
  { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const render = (s) => { for (let n = Math.round(s * 44100 / 128); n > 0; n--) ex.web_render(128); };
for (const a of actions) {
  let m;
  if ((m = /^h(\d+)\+b(\d+)$/.exec(a))) { ex.web_buttons(1 << m[1]); ex.web_buttons(1 << m[1] | 1 << m[2]); ex.web_buttons(0); }
  else if ((m = /^b(\d+)$/.exec(a))) { ex.web_buttons(1 << m[1]); ex.web_buttons(0); }
  else if ((m = /^e(\d+):(-?\d+)$/.exec(a))) { for (let i = Math.abs(m[2]); i > 0; i--) ex.web_encoder(+m[1], Math.sign(m[2])); }
  else if ((m = /^k(\d+)$/.exec(a))) { ex.web_keys(1 << m[1]); ex.web_keys(0); }
  else if ((m = /^r([\d.]+)$/.exec(a))) render(+m[1]);
  else throw new Error("unknown action " + a);
}
const frames = Math.round(+seconds * +fps), chunks = [];
for (let f = 0; f < frames; f++) {
  render(1 / +fps);
  chunks.push(Buffer.from(new Uint8Array(ex.memory.buffer, ex.web_fb(), 240 * 240 * 2).slice()));
}
writeFileSync(out, Buffer.concat(chunks));
