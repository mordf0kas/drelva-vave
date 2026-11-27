// SPDX-License-Identifier: GPL-3.0-only
// The Drelva app's protocol (docs/REMOTE.md) against the emulator build: HELLO, STATE, every MACHINE
// description, PARAM / MIX / LOAD / SELECT / MUTE / PLAY / TEMPO / ACTION, and the pushes while watched.
// Also checks that frames of other protocols (the updater, Melodee's editor) and broken frames are ignored.
//   node tools/remote_test.mjs
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const stub = new Proxy({}, { get: () => () => 0 });
const { instance } = await WebAssembly.instantiate(readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm")),
  { env: stub, wasi_snapshot_preview1: stub });
const ex = instance.exports;
ex._initialize();
ex.web_boot(1023);
const FS = 44100;
const run = (s) => { for (let n = Math.round(s * FS / 128); n > 0; n--) ex.web_render(128); };

let failed = 0;
const check = (ok, text) => { console.log(`${ok ? "ok  " : "FAIL"} ${text}`); if (!ok) failed++; };

const HDR = [0x7d, 0x44, 0x56];
const v14 = (v) => [(v + 8192) & 127, ((v + 8192) >> 7) & 127];
function send(body) {
  new Uint8Array(ex.memory.buffer, ex.web_remote_buf(), body.length).set(body);
  ex.web_remote_in(body.length);
}
function take() {
  const n = ex.web_remote_out();
  if (!n) return null;
  const f = Array.from(new Uint8Array(ex.memory.buffer, ex.web_remote_frame(), n));
  ex.web_remote_sent();
  return f;
}
function ask(cmd, ...args) {
  send([...HDR, cmd, ...args]);
  const f = take();
  if (!f) return null;
  if (f[0] !== 0xf0 || f[1] !== 0x7d || f[2] !== 0x44 || f[3] !== 0x56 || f.at(-1) !== 0xf7 || f[4] !== cmd)
    throw new Error(`bad frame for ${cmd}: ${f.slice(0, 8)}`);
  if (f.slice(1, -1).some((b) => b > 127)) throw new Error("8-bit byte inside a frame");
  return f.slice(5, -1);
}
class Reader {
  constructor(b) { this.b = b; this.at = 0; }
  byte() { return this.b[this.at++]; }
  val() { const v = this.b[this.at] | (this.b[this.at + 1] << 7); this.at += 2; return v - 8192; }
  text() { let s = ""; while (this.at < this.b.length && this.b[this.at] !== 0) s += String.fromCharCode(this.b[this.at++]); this.at++; return s; }
  block() {
    const n = this.val() + 8192, out = [];
    while (out.length < n) {
      const hi = this.byte(), k = Math.min(7, n - out.length);
      for (let i = 0; i < k; i++) out.push(this.byte() | (((hi >> i) & 1) << 7));
    }
    return out;
  }
}
function state() {
  const s = new Reader(ask(2)).block();
  const at16 = (i) => { const v = s[i] | (s[i + 1] << 8); return v & 0x8000 ? v - 0x10000 : v; };
  // header: playing, selected, page, external, mixer open, mixer base, os, live; then preset_pack
  const st = { playing: s[0], selected: s[1], page: s[2], live: s[7], bpm: at16(12), tracks: [] };
  let at = 14;
  for (let t = 0; t <= 6; t++) {
    const id = s[at], n = s[at + 1], mute = s[at + 2];
    at += 3;
    const mix = []; for (let i = 0; i < 7; i++, at += 2) mix.push(at16(at));
    const params = []; for (let i = 0; i < n; i++, at += 2) params.push(at16(at));
    st.tracks.push({ id, mute, mix, params });
  }
  return st;
}

// HELLO
const hello = new Reader(ask(1));
const proto = hello.byte(), os = hello.byte(), live = hello.byte(), nmachine = hello.byte(), presets = hello.byte(), master = hello.byte();
check(proto === 1 && live === 6 && nmachine >= 10 && presets === 8 && master === 6,
      `HELLO: protocol ${proto}, os ${os} "${hello.text()}", ${live} tracks, ${nmachine} machines, ${presets} presets`);

// MACHINE: every one, the track pages and the Master; ids unique, layouts in range
const ids = new Set(), names = [], bad = [];
let descOk = true;
for (const which of [0, ...Array.from({ length: nmachine }, (_, i) => i + 1), 127]) {
  const r = new Reader(ask(3, which));
  if (r.byte() !== which) { descOk = false; continue; }
  const id = r.byte(), name = r.text(); r.text();
  const np = r.byte(), npg = r.byte();
  for (let g = 0; g < npg; g++) { r.text(); for (let k = 0; k < 4; k++) { const p = r.byte(); if (p !== 127 && p >= np) descOk = false; } }
  if (r.at !== r.b.length) { descOk = false; bad.push(`${which}: ${r.at}/${r.b.length}`); }
  let got = 0, frames = 0;
  while (got < np && frames < 20) {
    const q = new Reader(ask(6, which, got)); frames++;
    if (q.byte() !== which || q.byte() !== got) { descOk = false; break; }
    const count = q.byte();
    if (!count) { descOk = false; bad.push(`${which}: no params from ${got}`); break; }
    for (let i = 0; i < count; i++) {
      q.text(); const lo = q.val(), hi = q.val(), def = q.val(), nc = q.byte();
      if (def < lo || def > hi || (nc && nc !== hi - lo + 1)) { descOk = false; bad.push(`${which} p${got + i}`); }
      for (let c = 0; c < nc; c++) q.text();
    }
    if (q.at !== q.b.length) { descOk = false; bad.push(`${which} params: ${q.at}/${q.b.length}`); }
    got += count;
  }
  if (which >= 1 && which <= nmachine) { if (ids.has(id)) descOk = false; ids.add(id); names.push(name); }
}
check(descOk && ids.size === nmachine, `MACHINE: ${nmachine} machines described (${names.join(", ")}), the track pages, the Master ${bad.join("; ")}`);

// STATE at switch-on
let st = state();
check(st.live === 6 && st.bpm === 134 && st.tracks[0].id === 3 && st.tracks[4].id === 19 && st.tracks[5].id === 21,
      `STATE: ${st.bpm} BPM, tracks ${st.tracks.slice(0, 6).map((t) => t.id).join(" ")}`);

// PARAM: track 5 (Umbra) param 0 to 80, and clamped past its max
check(ask(16, 4, 0, ...v14(80))[0] === 1 && state().tracks[4].params[0] === 80, "PARAM: track 5's first knob set to 80");
ask(16, 4, 0, ...v14(5000));
check(state().tracks[4].params[0] === 100, "PARAM: past the maximum it stops at 100");
check(ask(16, 4, 99, ...v14(1))[0] === 0, "PARAM: a parameter the machine does not have is refused");

// MIX, MUTE, SELECT
ask(17, 5, 0, ...v14(33)); ask(20, 2, 1); ask(19, 5, 1);
st = state();
check(st.tracks[5].mix[0] === 33 && st.tracks[2].mute === 1 && st.selected === 5 && st.page === 1,
      `MIX / MUTE / SELECT: track 6 level ${st.tracks[5].mix[0]}, track 3 muted, track 6 page 2 selected`);

// LOAD: Umbra is on track 5, so it cannot go to track 6; Pulsar can; empty works
const pulsar = names.indexOf("PULSAR") + 1, umbra = names.indexOf("UMBRA") + 1;
check(ask(18, 5, umbra)[0] === 0 && state().tracks[5].id === 21, "LOAD: Umbra, already on track 5, is refused on track 6");
check(ask(18, 5, pulsar)[0] === 1 && state().tracks[5].id === 22, "LOAD: Pulsar on track 6");
check(ask(18, 5, 0)[0] === 1 && state().tracks[5].id === 0, "LOAD: track 6 emptied");

// TEMPO, PLAY
ask(22, ...v14(128)); ask(21, 1); run(0.5);
st = state();
check(st.bpm === 128 && st.playing === 1, `TEMPO / PLAY: ${st.bpm} BPM, playing`);

// WATCH: pushes come, meters move, then stop 3 s after the last message
check(ask(4, 1)[0] === 1, "WATCH on");
let pushes = 0, meters = 0, loud = 0;
for (let i = 0; i < 60; i++) {             // one second in 1/60 s frames
  run(1 / 60); ex.web_remote_tick(16);
  const f = take();
  if (!f) continue;
  if (f[4] === 2) pushes++;
  if (f[4] === 5) { meters++; if (f.slice(6, 12).some((b) => b > 0)) loud++; }
}
check(pushes >= 1 && meters >= 10 && loud > 0, `WATCH: ${pushes} state push(es), ${meters} meter frames in 1 s (${loud} with sound)`);
send([...HDR, 16, 0, 0, ...v14(10)]); take();
let pushedChange = false;
for (let i = 0; i < 20 && !pushedChange; i++) { run(1 / 60); ex.web_remote_tick(16); const f = take(); if (f && f[4] === 2) pushedChange = true; }
check(pushedChange, "WATCH: a change pushes the state");
for (let i = 0; i < 240; i++) { ex.web_remote_tick(16); take(); }
let after = 0;
for (let i = 0; i < 60; i++) { ex.web_remote_tick(16); if (take()) after++; }
check(after === 0, "WATCH: silent 3 s after the last message");

// Bluetooth (dv_remote_slow): meters 5 a second, the state at most once a second, no echo of a knob
ex.web_remote_slow(1);
check(ask(4, 1)[0] === 1, "WATCH on (slow link)");
let slowPushes = 0, slowMeters = 0;
for (let i = 0; i < 120; i++) {            // two seconds; a knob turned 15 times a second
  if (i % 4 === 0) { send([...HDR, 16, 0, 0, ...v14(10 + i)]); }
  run(1 / 60); ex.web_remote_tick(16);
  const f = take();
  if (f && f[4] === 2) slowPushes++;
  if (f && f[4] === 5) slowMeters++;
}
check(slowMeters >= 8 && slowMeters <= 12 && slowPushes <= 3,
  `slow link: ${slowMeters} meter frames and ${slowPushes} state push(es) in 2 s with a knob turning`);
ex.web_remote_slow(0);
ask(4, 0);

// foreign and broken frames: no reply, no change
const before = JSON.stringify(state());
const foreign = [[0x22, 0x24, 0x35, 0x7f], [0x22, 0x24, 0x35, 0x7d], [0x7d, 0x46, 0x4c, 1], [0x7d, 0x44, 0x56, 99], [0x7d, 0x44], [0x7d, 0x44, 0x56, 16, 0, 0, 0x80, 0]];
let quiet = true;
for (const f of foreign) { send(f); if (take()) quiet = false; }
check(quiet && JSON.stringify(state()) === before, "foreign frames (updater, editor, unknown, short, 8-bit) are ignored");

// ACTION: SEQ on track 2
check(ask(24, 1)[0] === 1, "ACTION: SEQ on track 2");

console.log(failed ? `remote test: ${failed} failed` : "remote test: all ok");
process.exit(failed ? 1 : 0);
