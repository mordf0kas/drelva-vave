// SPDX-License-Identifier: GPL-3.0-only
// Melodee in an AudioWorklet: melodee.wasm is the firmware's UI and sound (web/emu/melodee_web.c). Each
// render quantum asks it for 128 frames, which runs the device's clock forward; about 30 times a second
// the screen and the LEDs go to the page.

class Melodee extends AudioWorkletProcessor {
  constructor() {
    super();
    this.ex = null;
    this.port.onmessage = (e) => this.onMessage(e.data);
  }

  async onMessage(m) {
    if (m.type === "load") {
      const stub = new Proxy({}, { get: () => () => 0 });   // (WASI: nothing is printed or opened)
      const { instance } = await WebAssembly.instantiate(m.wasm, { env: stub, wasi_snapshot_preview1: stub });
      const ex = instance.exports;
      ex._initialize();
      if (m.store && m.store.length === ex.web_store_size())   // presets kept by the page
        new Uint8Array(ex.memory.buffer, ex.web_store(), m.store.length).set(m.store);
      this.storeGen = 0;
      ex.web_boot(m.master);
      this.mem = ex.memory;
      this.sentFb = -1;
      this.last = 0;
      this.apps = !!m.apps;
      this.ex = ex;
      this.port.postMessage({ type: "ready" });
      return;
    }
    const ex = this.ex;
    if (!ex) return;
    if (m.type === "keys") ex.web_keys(m.mask >>> 0);
    else if (m.type === "buttons") ex.web_buttons(m.mask >>> 0);
    else if (m.type === "encoder") ex.web_encoder(m.id, m.n | 0);
    else if (m.type === "master") ex.web_master(m.value | 0);
    else if (m.type === "midi") ex.web_midi_in(m.data[0], m.data[1] || 0, m.data[2] || 0);
    else if (m.type === "remote" && m.body) {
      const maxLen = ex.web_remote_buf_size ? ex.web_remote_buf_size() : 1600;
      if (m.body.length > maxLen) return;
      new Uint8Array(this.mem.buffer, ex.web_remote_buf(), m.body.length).set(m.body);
      ex.web_remote_in(m.body.length);
      this.drainRemote();
    }
  }

  drainRemote() {
    const ex = this.ex;
    if (!ex) return;
    for (let k = 0; k < 16; k++) {
      const n = ex.web_remote_out();
      if (!n) break;
      const frame = new Uint8Array(this.mem.buffer, ex.web_remote_frame(), n).slice();
      ex.web_remote_sent();
      this.port.postMessage({ type: "remote", frame }, [frame.buffer]);
    }
  }

  process(inputs, outputs) {
    const ex = this.ex;
    if (!ex) return true;
    const out = outputs[0], n = out[0].length;
    try {
      ex.web_render(n);
    } catch (err) {
      this.ex = null;
      this.port.postMessage({ type: "crash", message: String(err && err.message || err) });
      return true;
    }
    out[0].set(new Float32Array(this.mem.buffer, ex.web_out_l(), n));
    if (out[1]) out[1].set(new Float32Array(this.mem.buffer, ex.web_out_r(), n));
    if (this.apps) {
      if (!this.peaks) this.peaks = new Float32Array(8);
      for (let t = 0; t < 6; t++) {
        const s = new Float32Array(this.mem.buffer, ex.web_stem(t), n);
        let p = this.peaks[t] * 0.85;
        for (let i = 0; i < n; i += 4) { const a = Math.abs(s[i]); if (a > p) p = a; }
        this.peaks[t] = p;
      }
      const l = out[0], r = out[1] || out[0];
      let pl = this.peaks[6] * 0.85, pr = this.peaks[7] * 0.85;
      for (let i = 0; i < n; i += 4) {
        const al = Math.abs(l[i]), ar = Math.abs(r[i]);
        if (al > pl) pl = al; if (ar > pr) pr = ar;
      }
      this.peaks[6] = pl; this.peaks[7] = pr;
    }
    if (currentTime - this.last >= 1 / 30) {
      this.last = currentTime;
      if (this.apps) { ex.web_remote_tick(33); this.drainRemote(); }
      const msg = { type: "frame", ms: ex.web_now(), keys: ex.web_led_keys() >>> 0, buttons: ex.web_led_buttons() >>> 0 };
      if (this.apps && this.peaks) msg.peaks = Array.from(this.peaks);
      const gen = ex.web_fb_gen(), transfer = [];
      if (gen !== this.sentFb) {
        this.sentFb = gen;
        msg.fb = new Uint16Array(this.mem.buffer, ex.web_fb(), 240 * 240).slice();
        transfer.push(msg.fb.buffer);
      }
      if (ex.web_store_gen() !== this.storeGen) {
        this.storeGen = ex.web_store_gen();
        msg.store = new Uint8Array(this.mem.buffer, ex.web_store(), ex.web_store_size()).slice();
      }
      this.port.postMessage(msg, transfer);
    }
    return true;
  }
}

registerProcessor("melodee", Melodee);
