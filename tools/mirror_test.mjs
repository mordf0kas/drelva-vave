// SPDX-License-Identifier: GPL-3.0-only
// The app's mirror (dv_remote_mirror, docs/REMOTE.md): two emulator instances, a "device" and a "mirror".
// The device is played and changed; each STATE it pushes is given to the mirror, and its 1/16 too (as
// METERS carries it). The mirror must then hold the same state and draw nearly the same screen.
//   node tools/mirror_test.mjs
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
async function core() {
  const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
  const ex = instance.exports;
  ex._initialize();
  ex.web_boot(1023);
  const io = {
    ex,
    send(body) {
      new Uint8Array(ex.memory.buffer, ex.web_remote_buf(), body.length).set(body);
      ex.web_remote_in(body.length);
    },
    take() {
      const n = ex.web_remote_out();
      if (!n) return null;
      const f = Array.from(new Uint8Array(ex.memory.buffer, ex.web_remote_frame(), n));
      ex.web_remote_sent();
      return f;
    },
    ask(cmd, ...args) { io.send([0x7d, 0x44, 0x56, cmd, ...args]); const f = io.take(); return f ? f.slice(5, -1) : null; },
    mirror(body) {
      new Uint8Array(ex.memory.buffer, ex.web_remote_buf(), body.length).set(body);
      return ex.web_remote_mirror(body.length);
    },
    fb() { return new Uint16Array(ex.memory.buffer, ex.web_fb(), 240 * 240).slice(); },
  };
  return io;
}

let failed = 0;
const check = (ok, text) => { console.log(`${ok ? "ok  " : "FAIL"} ${text}`); if (!ok) failed++; };
const v14 = (v) => [(v + 8192) & 127, ((v + 8192) >> 7) & 127];

const dev = await core(), mir = await core();
const CHUNK = 128;
// both run side by side; the device's pushes go to the mirror as the app would pass them on
function run(seconds) {
  for (let n = Math.round(seconds * 44100 / CHUNK); n > 0; n--) {
    dev.ex.web_render(CHUNK);
    mir.ex.web_render(CHUNK);
    dev.ex.web_remote_tick(3);
    for (let f = dev.take(); f; f = dev.take()) {
      if (f[4] === 2) mir.mirror(f.slice(5, -1));
      if (f[4] === 5 && f[5] !== 127) mir.ex.web_remote_mirror_step(f[5]);
    }
  }
}
const same = () => {
  const a = dev.ask(2), b = mir.ask(2);
  return a && b && a.length === b.length && a.every((x, i) => x === b[i]);
};
function screens() {
  const a = dev.fb(), b = mir.fb();
  let off = 0;
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) off++;
  return off / a.length;
}

// the app connects while the device has already run a while (the mirror starts out of phase)
for (let n = Math.round(0.37 * 44100 / 128); n > 0; n--) dev.ex.web_render(128);
dev.ask(21, 1); for (let n = Math.round(0.21 * 44100 / 128); n > 0; n--) dev.ex.web_render(128);
dev.ask(4, 1);                                     // the app watches
run(0.5);
check(same(), "after switch-on the mirror holds the device's state");

dev.ask(21, 0); run(0.3); dev.ask(21, 1);          // stop and play again
dev.ask(17, 0, 0, ...v14(55));                     // track 1 level
dev.ask(16, 1, 0, ...v14(20));                     // track 2, param 0
dev.ask(18, 4, 0);                                 // track 5 emptied
dev.ask(18, 4, 3);                                 // and given machine 3
dev.ask(19, 1, 1);                                 // track 2 selected, page 2
dev.ask(20, 2, 1);                                 // track 3 muted
dev.ask(22, ...v14(128));                          // 128 BPM
run(2);
check(same(), "after play, params, levels, a load, select, mute and tempo: the same state");
const off = screens();
check(off < 0.15, `the screens agree (${(off * 100).toFixed(1)} % of pixels differ)`);

dev.ask(19, 4, 0);                                 // the loaded machine's own screen
run(1);
const off2 = screens();
check(same() && off2 < 0.15, `track 5's machine screen (${(off2 * 100).toFixed(1)} % differ)`);

dev.ask(21, 0);
run(0.5);
check(same(), "stopped again: the same state");

console.log(failed ? `${failed} FAILED` : "all mirror checks passed");
process.exit(failed ? 1 : 0);
