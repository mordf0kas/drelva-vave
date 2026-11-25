// SPDX-License-Identifier: GPL-3.0-only
// Power-on loads preset 1: change the sound, store it in slot 1, boot a new instrument with only
// that storage, and check it plays the changed sound, not the default one. Then loading an empty
// slot (2) from PRESETS must bring back the switch-on sound exactly.
// usage: node tools/boot_preset_test.mjs      (exit code 1 on failure; DV_WASM for another build)
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const wasm = readFileSync(process.env.DV_WASM || join(root, "build/emu/drelva-vave.wasm"));
const stub = new Proxy({}, { get: () => () => 0 });
async function boot(store) {
  const { instance } = await WebAssembly.instantiate(wasm, { env: stub, wasi_snapshot_preview1: stub });
  const ex = instance.exports;
  ex._initialize();
  if (store) new Uint8Array(ex.memory.buffer, ex.web_store(), store.length).set(store);
  ex.web_boot(1023);
  return ex;
}
const press = (ex, b) => { ex.web_buttons(1 << b); ex.web_buttons(0); };
function render(ex, seconds) {
  const total = Math.round(seconds * 44100), out = new Float32Array(total);
  for (let done = 0; done < total; done += 128) {
    ex.web_render(128);
    out.set(new Float32Array(ex.memory.buffer, ex.web_out_l(), Math.min(128, total - done)), done);
  }
  return out;
}
const same = (a, b) => a.every((x, i) => x === b[i]);

const plain = await boot();
press(plain, 12);
const fresh = render(plain, 3);

const ex = await boot();
ex.web_encoder(2, -3); ex.web_encoder(4, 3); ex.web_encoder(1, -3);   // knobs and tempo
press(ex, 9); press(ex, 9);                                          // PRESETS, store in slot 1
const stored = new Uint8Array(ex.memory.buffer, ex.web_store(), ex.web_store_size()).slice();
press(ex, 12);
const changed = render(ex, 3);

const again = await boot(stored);                                    // power on with that storage
press(again, 12);
const booted = render(again, 3);

const init = await boot(stored);                                     // preset 1 on; then slot 2 (empty), OCT+
press(init, 9); init.web_encoder(0, 1); press(init, 1);
press(init, 12);
const restored = render(init, 3);
const ok = !same(fresh, changed) && same(changed, booted) && same(fresh, restored);
console.log(`power-on plays preset 1: ${same(changed, booted)}; differs from the default: ${!same(fresh, changed)}; ` +
            `an empty slot loads the switch-on sound: ${same(fresh, restored)}`);
process.exit(ok ? 0 : 1);
