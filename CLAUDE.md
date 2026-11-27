# Drelva Vave

Custom firmware for the M-Vave FM-1 pocket synth (Diogo calls it "FM-01"). Goal: bring the
Drelvarom "Maschin3s" programs over as machines that each have their own sound engine, and
send every track to the computer as its own USB audio channel (class compliant, shows up in
Ableton as separate inputs). For Diogo and friends; builds are GPL, so the source goes with
every firmware file handed out.

Read `docs/RESEARCH.md` before any work: hardware limits, base-firmware options, flashing risk.

## Rules
- Nothing is flashed to Diogo's unit without a GO, and never before the build ran in an emulator.
- Before the first custom flash: note the stock version, export a backup, confirm the rollback path.
- Never flash one custom firmware over another; go through stock V15 (or TransitFM1) first.
- Audio code: no allocation, locks or logging in the render path; 44.1 kHz, small blocks.
- One application slot of just under 600 KB: track flash size on every build.
- Changes go under `## Unreleased` in `CHANGELOG.md`. Product text in English.

## Layout
- `src/` Drelva core in C99 (no libm, no allocation): `dv_core.c` clock/tracks/UI, `dv_gfx.c`
  drawing, `dv_dsp.h` helpers, `machines/` one file per machine (`dv_machine_t` in `dv.h`).
- `emu/` browser harness; `tools/build-emu.sh` builds `build/emu` (serve it with
  `python -m http.server`), `tools/build-emu.sh --base` builds the untouched Melodee emulator.
- `tools/render_test.mjs OUT [seconds]` renders mix, per-track stems and the screen headless.
- `base/` is Melodee, unmodified: the future platform layer (USB audio, LCD, keys, boot,
  recovery). Its UI and engines are not used; Diogo found Melodee's navigation confusing and
  chose a Drelva-only interface. Not yet wired to the core. Firmware builds on Windows with
  `python tools/build-fw.py` (vave-venv; see docs/PORT.md, Toolchain).
- Six tracks play (`DV_LIVE` = 6, Diogo 2026-11-26; four from 11-24 to 11-26). Default tracks: 1 Sismo Box, 2 Bleeps, 3 Textura, 4 Swarm Engine, 5 Umbra, 6 Liga;
  Elastico, Mini Atlantis, Perc Box, Phrase Box, Prisma, Pulsar and Stab Box loadable (Diogo asked to keep Mini Atlantis, 2026-11-11;
  Prisma id 10 Bleeps id 11 and Fabrica id 12 added 2026-11-23; Diogo disliked Ecossistema). Diogo wants no more kick or sub machines (2026-11-23).
  Mini Axiom (id 9) was removed 2026-11-26 (Diogo: too close to Prisma); never reuse id 9. Umbra (id 19, 2026-11-26) is the
  dark synth he asked for instead ("dark e não tão stab"). He rejected the legato first version and a clean saw line ("os meus synths têm sound design futurista e dark"); the third is grainy FM/noise hits through a swept comb and its own room over a G2 drone, matched to the spectra of his synth bounces (memory stndrd-synth-style). Judge synth timbre against his bounces, not his rhythm. Pum (id 20) was removed: never reuse id 20. Liga (id 21, 2026-11-26): struck tuned resonators, no drone, no distortion (Diogo found the drones too distorted; the master DRIVE now starts at 0); asked for to replace a machine he could not name. Diogo 2026-11-27: "synths que sequenciem, não cenas longas": Liga is now short notes in a G minor line with LENGTH 3-16, no haze; new synths sequence too. Fabrica (id 12) was removed 2026-11-26 (Diogo wanted something cooler): never reuse id 12; Pulsar (id 22) replaces it: hard sync through formants, polymetric lanes, nothing random.
  Machines are singletons (static state): LOAD swaps tracks. Machine ids in presets are fixed
  (see each `dv_machine_t`); never renumber or reuse.
- Diogo's taste (2026-11-11): hypnotic techno. He rejected Mini Atlantis (its SH-101 voice)
  and Mini Parkoid as it was (too clicky); he likes Parkoid's sounds and wants them elastic.
  Elastico is the answer: the spring starts at rest and is pushed, the attack is soft, the
  oscillators are never restarted. Keep new voices free of jumps at note onsets.
- Elastico's sequencer: two notes on sixteen steps, edited on the keys like Perc Box (Diogo 2026-11-24
  found the ML-185 stages too much: "uma, duas notas").
- Everything at switch-on is in G (kick G1); check new defaults with a pitch-class render, not by reading code.
- Swarm Engine (rebuilt 2026-11-25, Diogo: "sempre o mesmo som"): must keep moving, in beats; its PATHs stay diatonic over a root kick.
- Phrase Box (2026-11-25, Diogo likes FX, "Bluezone" = the SFX sample house): an FX box; shots on keys and DENSITY. He found the first shots weak and cheap (sine chirps, pings): keep them layered, noise-based, saturated, in its own room.
- Harmony: Swarm Engine owns the chord (`dv_swarm_chord`); `dv_chord_shift()` gives the others its offset (0 with no swarm on a live track); Textura follows it.
- Navigation (Diogo 2026-11-24): SELECT turns pages, OCT- / OCT+ step through tracks 1-6, MASTER, SYSTEM.
  Tracks (Diogo 2026-11-27, no more direct buttons for 1-4 only): HOME + the first six white keys choose tracks 1-6,
  HOME + the first six black keys mute them. FX SCL ENV LFO are throws while held (delay, reverb, high-pass sweep,
  roll), never stored; the roll's buffer is the low SRAM tail (`dv_roll_attach`). Test: `node tools/throws_test.mjs`.
  GLO opens the MIXER (Diogo 2026-11-25): KNOB 1-4 = levels of tracks 1-4, with meters.
- KEYS (Diogo 2026-11-25: "desligar o seq e gravar eu nas teclas"): EDIT on a synth track rests its sequencer and the keys
  play the machine's `play` (key 14, G4, = its home note); SEQ (in KEYS) records a one-bar lane per track in the core (`dv_core.c`),
  stored after the tracks in presets. A new synth machine gets `play` and checks `dv_keys_on()` in its step; test `node tools/keys_test.mjs`
  (Breaks OS: Atmos, Hoover, Keys, Reese, 2026-11-27; `node tools/keys_breaks_test.mjs`).
- Song position (2026-11-26): machines never count steps themselves. Sequence places, stages and
  tempo-synced LFOs come from `dv_song_step()` / `dv_song_cycle(steps)`, so SEQ, mute, KEYS or a load
  can never move a track off the bar; muted tracks are still rendered. A new machine follows this;
  test `node tools/phase_test.mjs` (Breaks: `DV_BPM=86 DV_WASM=build/emu-breaks/drelva-vave.wasm`).
- Clock: the platform stamps MIDI ticks against the half-buffer edge (never "now": render time leaked
  into the stamps and drifted with the CPU) and passes lost halves to `dv_clock_skip`.
- `src/dv_system.c`: settings read by the platform through `dv_setting()`; only clock source,
  clock offset and brightness act in the emulator.
- Manual: `python tools/make_manual.py` (drelva-cc venv) after `tools/build-emu.sh`; rebuild it
  whenever a control, page or parameter changes. English, like all product text.
- `src/dv_fx.c` is the master section (DELAY, REVERB, MOD, CORPUS, OUTPUT, GLUE; new params only at the end); its lines (`dv_fx_mem_size()`, ~196 KB)
  are handed over by the platform with `dv_fx_attach()` (device: the resource arena). Test: `node tools/fx_test.mjs OUT.wav`. Port plan and RAM
  budget: `docs/PORT.md`. Diogo's unit runs stock V16 (SK16). Presets go through `dv_store_read/write`, which the platform provides
  (emulator: browser storage; device: flash, not written yet).
- Drelvarom times given to `CoefForMs` mean "settles to -40 dB in ms": use `dv_settle_ms`.
- Pictures (`visual`) only read state: the device draws them once per band.
- Look (Diogo 2026-11-26: "abstracto, futurista, fora da caixa"): each machine's `visual` is a full abstract animation
  (216 x 140) built from glows (`dv_glow`), lines (`dv_line_glow`) and particles placed by `dv_hash` + `dv_ui_time()`
  (never stored state: every band must draw the same frame; `node tools/band_test.mjs`). Knob colours `DV_KNOB_C`;
  rail of tracks at the left; focus gauge on a knob turn. Preview motion: `tools/anim.mjs` + `tools/anim_gif.py`.
- OSes in one image, chosen at power-on by the DRELVA OS menu (platform `drelva_choose_os` shows the core's `dv_boot_band`; core `dv_set_os`;
  Diogo 2026-11-26: the choices are named VAVE OS and BREAKS OS):
  0 Drelva Vave, 1 Breaks (86 BPM; its own machines only, Diogo: none shared between OSes: Breaks 13,
  Reese 14, Atmos 15, Hoover 16, Keys 17, FX 18). Diogo wants Breaks dark, not light: "dark" is the mood (sub, Reese, minor); his reference drums
  are a deep sub kick and a bright snare with no body, not muffled drums.
  Ecossistema (ids 40-45) was removed (Diogo disliked it); never reuse those ids. Each OS has its own
  storage objects (`drelva_obj`). `tools/build-emu.sh --breaks` starts the emulator in Breaks.
  The tools take another wasm with `DV_WASM=build/emu-breaks/drelva-vave.wasm`.
  The clock is shared in `src/dv_clock.c`; `tools/clock_test.mjs` measures the follower.
- Tests: `node tools/keys_test.mjs`, `node tools/band_test.mjs`, `node tools/preset_test.mjs` (round trip), `node tools/boot_preset_test.mjs` (power-on loads preset 1), `node tools/fuzz_test.mjs 240 <seed>`, `node tools/render_test.mjs OUT 16 0 0 <track>`.

## Owed at the end (asked by Diogo, 2026-11-10)
- The PDF manual exists (docs/); complete its "On the device" parts after the first hardware test.
- A vector file (SVG/PDF) with the control names laid out to print as stickers for the FM-1
  panel, since our functions differ from the printed legends. Measure the real panel first.
