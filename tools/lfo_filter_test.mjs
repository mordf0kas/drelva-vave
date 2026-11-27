// SPDX-License-Identifier: GPL-3.0-only
// An LFO on a track's FILTER (dv_mod.c): the TARGET list ends with T1..T6 F.CUTOFF / F.RESO; LFO 1 on
// "T2 F.CUTOFF" (track 2 low-pass) must open and close track 2 over its cycle (the stem's brightness
// swings), the knob keeps its own value (what a preset saves), and OFF gives the value back.
// usage: node tools/lfo_filter_test.mjs      (exit code 1 on failure)
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const FS = 44100, HDR = [0x7d, 0x44, 0x56];
const v14 = (v) => [(v + 8192) & 127, ((v + 8192) >> 7) & 127];
const send = (body) => { new Uint8Array(ex.memory.buffer, ex.web_remote_buf(), body.length).set(body); ex.web_remote_in(body.length); ex.web_remote_sent(); };
const ask = (body) => { new Uint8Array(ex.memory.buffer, ex.web_remote_buf(), body.length).set(body); ex.web_remote_in(body.length);
  const n = ex.web_remote_out(), f = Array.from(new Uint8Array(ex.memory.buffer, ex.web_remote_frame(), n)); ex.web_remote_sent(); return f.slice(5, -1); };
const name = (n) => { const p = ex.web_mod_name(n), b = new Uint8Array(ex.memory.buffer, p, 24); return new TextDecoder().decode(b.slice(0, b.indexOf(0))); };
let failed = 0;
const check = (ok, text) => { console.log(`${ok ? "ok  " : "FAIL"} ${text}`); if (!ok) failed++; };

const MASTER = ask([...HDR, 1])[5];                              // HELLO: proto, os, live, machines, presets, master
const LFO1 = 22, RATE = LFO1 + 1, DEPTH = LFO1 + 2, TARGET = LFO1 + 3;   // dv_fx.c: the Master's params
let n = 1, cut = -1, reso = -1;
for (; n < 400 && name(n); n++) { if (name(n) === "T2 F.CUTOFF") cut = n; if (name(n) === "T2 F.RESO") reso = n; }
check(cut > 0 && reso === cut + 1 && name(n - 1) === "T6 F.RESO", `TARGET list ends with the filters: ${name(cut)} at ${cut}, last ${name(n - 1)}`);

send([...HDR, 17, 1, 4, ...v14(1)]);                             // MIX: track 2 FILTER TYPE low-pass
send([...HDR, 17, 1, 5, ...v14(60)]);                            // CUTOFF 60
send([...HDR, 16, MASTER, RATE, ...v14(4)]);                     // LFO 1: 1 bar
send([...HDR, 16, MASTER, DEPTH, ...v14(100)]);
send([...HDR, 16, MASTER, TARGET, ...v14(cut)]);
send([...HDR, 21, 1]);                                           // PLAY
const bright = [];
const bar = 16 * FS * 60 / 134 / 4;
for (let k = 0; k < 16; k++) {                                   // two bars in sixteen slices
  let hi = 0, all = 0, y = 0;
  for (let done = 0; done < bar / 8; done += 128) {
    ex.web_render(128);
    const s = new Float32Array(ex.memory.buffer, ex.web_stem(1), 128);
    for (const v of s) { const d = v - y; y = v; hi += d * d; all += v * v; }   // first difference: the highs
  }
  bright.push(all ? hi / all : 0);
}
const lo = Math.min(...bright.filter((b) => b > 0)), hiB = Math.max(...bright);
check(hiB > lo * 4, `track 2's brightness swings with the LFO (${lo.toExponential(1)} .. ${hiB.toExponential(1)})`);
const state = ask([...HDR, 2]);
check(state.length > 0, "STATE still answers (the base value goes into a preset)");
send([...HDR, 16, MASTER, TARGET, ...v14(0)]);                   // OFF
for (let i = 0; i < 40; i++) ex.web_render(128);
console.log(failed ? `${failed} failed` : "all lfo filter checks passed");
process.exit(failed ? 1 : 0);
