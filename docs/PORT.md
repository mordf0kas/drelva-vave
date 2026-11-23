# Porting the core to the FM-1 (2026-11-23)

How the Drelva core (`src/`) meets Melodee's platform layer (`base/firmware/`). Read from
Melodee v1.6.1 source; nothing here has run on the device yet. `base/` stays unmodified:
the port copies or wraps what it needs.

## Seams

| Need | Drelva core | Melodee platform | Port work |
| --- | --- | --- | --- |
| Audio render | `dv_render()`: 64-frame float blocks, 6 mono stems + stereo mix | `audio.c`: I2S half buffer of 128 frames (`HALF_FRAMES`), rendered in `CTL`-sized steps by `mix_block()` into int32 | Call `dv_render()` twice per half; convert float to the codec's 24-bit format. The ISR runs from SRAM: the whole render graph must sit in `.audio_text` (`tools/audio_ram.py` fails the build on any flash call reachable from audio). |
| USB audio | stems + mix per block | `usb_audio_stream.c`: UAC1, 44.1 kHz, capture stride follows the mode (stereo or 4 stems), stereo rings in `.pool`, extra stems from an arena | Widen `UA_CAP_CHANNELS` to 6 or 8 and the descriptor (`usb_audio_desc.h`). Full-speed USB carries at most 1023 B per ms: 8 ch x 16 bit = 720 B fits, 6 ch x 24 bit = 810 B fits, 8 ch x 24 bit = 1080 B does not. SYSTEM now shows this (24-bit TRACKS = 6 tracks, no mix). |
| Screen | `dv_draw(fb)`: one full 240x240 RGB565 frame (115 200 B) | `lcd.c` ST7789 240x240 on SPI1; `gfx.c` draws bands of 64..124 rows and sends only changed blocks | A full frame does not fit next to the FX. Add `dv_draw_band(fb, top, rows)` (same drawing, clipped and offset) and blit band by band. |
| Keys, knobs | `dv_buttons()`, `dv_keys()`, `dv_encoder()` | `hal/fm1_input.h`: matrix scan, `fm1__key(id, closed)` | Map Melodee key ids to our masks; knobs from `fm1_adc.h`. Panel sticker file follows this map. |
| Presets, settings | `dv_store_read/write(slot)`, 9 slots x 512 B | `storage.c` objects over `hal/fm1_flash.h` (4 KB erase, program from RAM functions) | One storage object per slot, written from the main loop only, never from audio. |
| MIDI clock | `dv_midi_realtime(status)` from any transport | `usb.c` (USB-MIDI), `midi_uart.c` (DIN), `midi_ble.c` (BLE, optional build item) already pick out 0xF8/FA/FB/FC | Forward those bytes with their arrival time. |
| Master FX memory | `dv_fx_mem_size()` = 118 928 B, handed over with `dv_fx_attach()` | `.pool` section (344 064 B; 162 112 B used by Melodee with its engines) | Take the block from the pool once at boot. Without it the master passes the dry mix. |

## Screen animation
`dv_ui_tick()` once per frame, then `dv_draw()` (or its bands): the draw only reads state, so it
may run per band. Motion is kept to the picture box (224 x 72, about 21 ms at 12 MHz SPI) and
thin strips (beat lamps, meters, the track pill, knob arcs); a full frame is about 77 ms, so no
full-screen transitions. Send only changed blocks, as Melodee's `gfx.c` does.

## RAM budget (static, measured on 32-bit objects)

| Part | Bytes | Where on the device |
| --- | --- | --- |
| Core, machines, system | about 10 000 | `.data/.bss` (Melodee's limit is 98 304 B, of which it uses 97 016 with its own UI and engines; ours replace them) |
| Fonts (`build/gen/dv_font.h`) | 24 102 | `const`: flash, not RAM |
| Delay + reverb lines | 118 928 | `.pool`, through `dv_fx_attach()` |
| Screen band (120 rows) | 57 600 | `.pool` or the canvas Melodee already reserves |

Code is about 48 KB against an application slot of just under 600 KB.

## The first Drelva image: plan (2026-11-23)
`platform/` is the fork; it builds byte-identical to `base/` before any change. A new unity file
`platform/firmware/src/drelva.c` replaces `melodee.c`:

- Kept as Melodee has them: the HAL headers, `libc.c`, `lcd.c`, `usb.c` (USB-MIDI and USB audio,
  descriptor unchanged at first: stereo, or 4 stems in its four-track mode), `midi_uart.c`
  (DIN clock), `fm1_flash.h` + `storage_hw.c` + `storage.c`, `ota.c` + `ota_hw.c` (the update
  entry: the way back without UBOOT recovery), boot (`fm1_cstart`, LZMA boot images, guard).
- Trial compile of exactly that set with `MELODEE_BLE=0`, `MELODEE_USB_HOST=0`: 5 errors, all
  small: `abuf` (the I2S buffer, audio.c), `resource_resize` and `RES_USB_TRACKS` (the arena
  for the extra USB stems, resources.c). Those three come from our glue.
- New glue, modelled on Melodee's: `drelva_audio.c` (ALNK0 ISR: two `dv_render` per 128-frame
  half, float to the codec format, the USB capture feed), `drelva_main.c` (boot, TIMER5 USB
  service, main loop: input to `dv_buttons/keys/encoder`, `dv_ui_tick` + `dv_draw_band` +
  `lcd` blits, `dv_store_*` on storage objects, UBOOT and OTA entries kept).
- Gone: Melodee's engines, UI, sequencer, projects, editor, BLE (back later for clock), USB host.
- `tools/build.py` needs a Drelva compile step (drelva.c in place of melodee.c) while keeping
  its checks: SRAM placement and the audio-graph check (`audio_ram.py`: every machine's
  `render`/`step` is an audio root reached through a function pointer), stack audit, boot
  compression, package. CPU1 stays off at first.
- Before the first flash: run the `.fwsc` in fm1-emu (joakimeriksson/fm1-emu, runs real
  packages, V16 tested; Windows build in its releases, needs a GO to download), note the V16
  rollback path, export a backup.

## First image built (2026-11-23)
`python tools/build-fw.py --drelva` (DRELVA_APP=1, one core): app 85 528 B, `.data+.bss` 18 340 B,
pool 200 152 of 357 888 B, 45 functions resident in SRAM (dv_render, dv_fx_process, every
machine's render/step/reset, Melodee's USB and input ISR parts), stack audit fm1_cstart 1136 B,
isr_alnk0 872 B. Changes to Melodee's tools, all inside `DRELVA` branches or keyed on our
symbols: `build.py` (drelva.c + the core as IR via llvm-link, single core, package name),
`audio_ram.py` (dv_machine_t audio callbacks are roots), `stack_budget.py` (no engine_t, no
CPU1 root). The plain fork build stays byte-identical to upstream.
The package identity is FM-1_770 (build.py). The update loader inside it is still Melodee's and
answers `ota-FM-1_900`, so Melodee's installer can finish an interrupted write. Install steps,
and which of them have been tried: `docs/INSTALL.md`. From V16, go to V15 with M-VAVE's updater
first (TransitFM1's notes: custom installers refuse V16).

## First emulator run (2026-11-23)
`tools/emu-fw.sh` runs `drelva-vave.fwsc` in fm1-emu 0.5.1 (Windows): it boots, the screen draws
as in our emulator (house colours, bands), PLAY starts the tracks (mix RMS 0.03 -> 0.14), SYSTEM
reads CPU 39 %, LATE 1 on one core (the emulator's timing). Upstream Melodee boots in it too (control).

## Open risks, in order
1. **CPU.** Six machines plus FX in float on the pi32v2 FPU. Only the device can tell. The first
   hardware build is a CPU-meter build that adds tracks one at a time.
2. **SRAM code space.** `.audio_text` competes with the RAM above.
3. **Stock V16 (SK16).** Diogo's unit runs V16; Melodee's recovery and "return to official"
   paths are written for V15. Check Melodee's notes on V16 before the first flash.
4. **Windows and 8 channels.** How many UAC1 channels Windows takes without a driver is unknown.

## Toolchain (working, 2026-11-23)
`python tools/build-fw.py` (vave-venv, fribidi on PATH) builds Melodee's firmware on Windows with
JieLi's Windows toolchain 2.5.3: it imports `base/tools/build.py` unchanged and maps its four
tools (clang, pi32v2 ld, llvm-objcopy, llvm-objdump) to the Windows binaries. The toolchain was
extracted from `2.5.3.exe` with innoextract into `%LOCALAPPDATA%\drelva-cc\jieli` (the installer
refuses to run without JieLi's CodeBlocks); `clang.exe` matches FM1 Open's SHA-256 pin. The three
AC79 SDK files are a sparse clone in `%LOCALAPPDATA%\drelva-cc\fw-AC79_AIoT_SDK`.

First build of unmodified Melodee v1.6.1: app 559 060 B, `.data+.bss` 97 192 of 98 304 B,
pool 133 028 of 357 888 B (about 220 KB free: enough for the FX lines and a screen band even
before Melodee's engines go), package `base/build/melodee.fwsc` 668 948 B. Not flashed.
