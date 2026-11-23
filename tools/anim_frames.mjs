// SPDX-License-Identifier: GPL-3.0-only
// Record the emulator's screen as a sequence of frames, to look at the UI animation.
//   node tools/anim_frames.mjs OUT.raw FPS ACTION...
// Actions as in tools/shot.mjs (b<N>, h<N>+b<M>, e<N>:<D>, k<N>), plus r<S> which renders S
// seconds while recording. OUT holds 240 x 240 RGB565 frames (panel byte order), one after another;
// tools/anim_gif.py turns it into a GIF.
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const [out, fpsArg, ...actions] = process.argv.slice(2);
if (!out || !fpsArg) throw new Error("usage: node tools/anim_frames.mjs OUT.raw FPS ACTION...");
const fps = Number(fpsArg), perFrame = Math.round(44100 / fps);
const stub = new Proxy({}, { get: () => () => 0 });
const { instance } = await WebAssembly.instantiate(readFileSync((process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"))),
  { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const frames = [];
const grab = () => frames.push(Buffer.from(new Uint8Array(ex.memory.buffer, ex.web_fb(), 240 * 240 * 2).slice()));
const record = (s) => {
  for (let f = Math.round(s * fps); f > 0; f--) {
    for (let left = perFrame; left > 0; left -= 882) ex.web_render(Math.min(882, left));
    grab();
  }
};
for (const a of actions) {
  let m;
  if ((m = /^h(\d+)\+b(\d+)$/.exec(a))) { ex.web_buttons(1 << m[1]); ex.web_buttons(1 << m[1] | 1 << m[2]); ex.web_buttons(0); }
  else if ((m = /^b(\d+)$/.exec(a))) { ex.web_buttons(1 << m[1]); ex.web_buttons(0); }
  else if ((m = /^e(\d+):(-?\d+)$/.exec(a))) { for (let i = Math.abs(m[2]); i > 0; i--) ex.web_encoder(+m[1], Math.sign(m[2])); }
  else if ((m = /^k(\d+)$/.exec(a))) { ex.web_keys(1 << m[1]); ex.web_keys(0); }
  else if ((m = /^r([\d.]+)$/.exec(a))) record(+m[1]);
  else throw new Error("unknown action " + a);
}
writeFileSync(out, Buffer.concat(frames));
console.log(`${frames.length} frames at ${fps} fps -> ${out}`);
