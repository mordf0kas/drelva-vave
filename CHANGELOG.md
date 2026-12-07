# Changelog

## Unreleased

- Added `TFAM` (`src/machines/tfam.c`), a percussive analog FM synthesizer inspired by the Moog DFAM / JLTZ aesthetic:
  - Dual band-limited oscillators (Triangle, PolyBLEP Saw/Square, `T+S` split) with VCO1 -> VCO2 FM + noise feeding a 2x-oversampled nonlinear ZDF ladder filter (`LP 24`, `HP 24` 12 dB resonant high-pass, `BP 12`) with soft attack envelopes and DC blocker.
  - 8-step polymetric sequencer (`STEPS 1..8`, `STYLE`: `HYPNO`/`SUB`/`CLANG`/`ACID`, `SEED`, `SWING`, velocity-to-filter/VCA modulation) with preset-persisted pattern arrays and chromatic `KEYS` playback.

- Core DSP, ISR concurrency, clock sync, Master FX, and machine stability overhaul across Vave OS & Breaks OS:
  - Added nested `audio_lock()`/`audio_unlock()` around preset unpack/init, machine load/switch, clock toggle, and Master updates, plus ISR barriers (`DV_BARRIER()`) and local `machine` pointer caching in `dv_core.c` and `drelva_audio.c`.
  - Fixed external/internal clock `volatile` visibility, `ext_locked` clearing on internal switch, 200 ms `0xFA` fallback alignment, `dv_clock_skip()` `out_phase` advance, and `drelva_audio.c` early-tick wraparound.
  - Replaced non-unity Schroeder allpass gain and eliminated DC drift across `dv_fx.c` Reverb, `liga.c`, `umbra.c`, `phrase_box.c`, `prisma.c`, `mini_atlantis.c`, and `dv_pulse_blep()`. Switched high-cutoff/resonant filters to clamped `dv_svf2_t` with denormal flushing (`dv_ftz`) and soft attack envelopes (removing clicks).
  - Fixed `dv_mod.c` multi-LFO slot collisions, dynamic target labels (`dv_mod_target_name` + compact LCD display), bounds refreshing on preset load / machine change, and LFO release restoration.
  - Reordered Page 1 of `bleeps.c` (`VOICE`: `TONE`, `DECAY`, `PENV`, `ECHO`), `swarm_engine.c` (`SOUND`), and `sismo_box.c` (`KICK`), enlarged `bleeps.c` echo buffer to fit 1/4-note delays at 134 BPM, fixed Breaks OS live pattern-generator knobs (`breaks.c`, `reese.c`, `hoover.c`, `keys.c`), made `fx.c` decay to silence when stopped, and fixed FM-1 keyboard root mapping on Breaks OS melodic engines.
  - Fixed LCD meter overwrite (`y=31`), message-width truncation, HUD keyboard/REC/SEQ badge visibility, hidden unwired `BITS`/`BRIGHT` settings, `RM_ACTION` BLE reply, and web emulator (`emu/index.html`, `emu/apps.html`, `emu/mirror.html`, `emu/dv_web.c`, `emu/worklet.js`) drag/routing/realtime-MIDI bugs.

- Slimmed `UMBRA` SRAM & CPU load (`src/machines/umbra.c`), deepened `LIGA` & `PHRASE BOX`, and improved mirror scaling:
  - `UMBRA`: removed ~9 KB redundant internal comb/diffuser buffers in favor of a 512-sample (1 KB) bitmasked metallic waveguide resonator + resonant SVF sweep, self-feedback 2-op FM, fast pitch punch, `SPACE` harmonic fifth bloom, and breathing `DRONE` sub-root (`-8 KB` static RAM and significantly lower CPU/draw load).
  - `LIGA` (`src/machines/liga.c`): halved `ECHO_LEN` to `2048u` (bitmasked, `-4 KB` SRAM) while strengthening sub fundamental weight, modular pitch snap, and driven resonant SVF clarity.
  - `PHRASE BOX` (`src/machines/phrase_box.c`): trimmed internal chamber lines (~3.1 KB saved) while adding dotted-8th regenerative dub echoes on `SONAR`, saturated warm filter sweeps on `CHORD`/`FOG`, resonant FM filter plucks on `PULSE`, and bolder `STEAM` tension contrast.
  - Added integer-snapped `FilterQuality.none` crisp scaling (`emu/mirror.html` pixelated mode and `DRELVAAPP` `CRISP/SMOOTH` toggle).

- External MIDI clock and hardware sync hardened (`src/dv_clock.c`, `platform/firmware/src/drelva_audio.c`,
  `platform/firmware/src/midi_ble.c`):
  - Suspected lost ticks are confirmed on the following tick instead of immediately advancing the tick
    counter on a single long gap, eliminating permanent +1-tick forward drift caused by delayed ticks over
    TRS, USB, or Bluetooth.
  - `0xFA` Start now waits for the first `0xF8` tick (with a 200 ms safety fallback) so step 0 never
    double-triggers across block boundaries, and `ext_align` is armed when the external clock times out.
  - `drelva_half_edge()` now matches the FM-1 codec's actual `544` TIMER4 ticks/sample rate (`44117.6 Hz`)
    and rounds overrun detection (`>= 3/4` half) so single-half overruns always report `dv_clock_skip()`.
  - `ble_app_midi_in()` tracks the peer's 13-bit BLE MIDI timestamps against a minimum-latency envelope
    to strip connection-interval sawtooth jitter.
  - `DV_SET_CLOCK_SEND` (SYSTEM > CLOCK > SEND) now emits `0xFA`/`0xFC`/`0xF8` via `dv_clock_out()`.
- Futuristic Monolith HUD UI and low-resolution LCD tuning (`src/dv_core.c`, `src/dv_system.c`,
  `emu/index.html`, `emu/apps.html`, `emu/mirror.html`):
  - Full-width centered widescreen stage (`232x127`), top neon blade header with live `EXT` beat pulse,
    open horizontal track indices (`1..6`) with clean meter rails and amber mute strips (replacing the
    side rail), single optical 16-step transport sweep, floating page/level strip, and four open
    monolith parameter blades with vertical laser needles (keeping Michroma lettering and Drelva colors).
  - Tuned glow radii, easing constants, and `LIGA` vector stability (`53 px` step ring, phase-locked
    Lissajous lobes) for crisp, zero-shimmer rendering on the 240x240 13-20 FPS SPI LCD.
  - Added `emu/apps.html` (Drelva-styled Desktop VST/Standalone bridge + Overbridge meter simulation
    and BLE mobile mirror) and `emu/mirror.html` (edge-to-edge full-screen mobile mirror), plus 1:1
    canvas rendering in `emu/index.html`.
- Phrase Box rebuilt (`src/machines/phrase_box.c`, id 2) for dark hypnotic techno transitions
  (STNDRD / Mulero / Parker / Tozzi): replaced cheesy laser zaps, rave sirens, trailer braams, and
  digital bitcrush with pressurized bandpass `STEAM`, octave phase-locked `SHEPARD` riser, modular
  `PULSE` pings, muted `RUMB` swell, resonant `TUBE` sweep, warm analog `THUD`, Dub Techno minor-add9
  `CHORD` (`FOG`), tuned `PLATE`, submarine `SONAR`, smooth `SUB` drops, and dark reverb `SHIMMER`.
- Liga rebuilt (`src/machines/liga.c`, id 21) for abstract hypnotic techno (STNDRD / Mulero / Parker /
  Tozzi): self-feedback inharmonic FM (`ALLOY`) with gentle sine wavefolding (`FOLD`), singing SVF
  (`RESO`, `ENV`), polymetric 5- and 7-step modulation lanes (`DRIFT`), a dark low-passed micro-echo
  (`ECHO`, 8 KB buffer), dark tension intervals (`TENSION`), and a closed Lissajous + polymetric ring
  visual. Keeps G3 home, `LENGTH 3..16`, `KEYS`, no drone, no harsh distortion.

- Liga is now a sequence, not a ring (Diogo: synths that sequence, not long notes). Notes last 25 to
  800 ms, the haze between hits is gone and its knob became LENGTH (3 to 16 sixteenths, so the line can
  turn against the bar; places still come from the song position). SPREAD walks the line through G minor
  from any step, the tuned shape is a plain harmonic series, and the defaults are short, in key and
  busier (11 of 13 steps).
- The LFOs reach every track's FILTER: after all the machines' knobs, TARGET lists T1..T6 F.CUTOFF and
  F.RESO (at the end, so the LFO targets presets already hold stay the same). The knob keeps its own
  value, which presets save; the track filter now glides its cutoff (about 6 ms), so an LFO's steps do not
  zip. Test: `node tools/lfo_filter_test.mjs`.
- New panel mapping (Diogo: no direct buttons for tracks 1-4 only). HOME held: the first six white keys
  choose tracks 1 to 6 and the first six black keys mute them; they light while HOME is held. FX, SCL,
  ENV and LFO became throws while held, never stored: FX the selected track into the delay, SCL into
  the reverb (every track from MASTER or SYSTEM), ENV a high-pass sweep on the mix over a bar, LFO a roll
  of the next 1/16 (a 1/32 below about 91 BPM) that tightens to a 1/32 after a bar. The roll records
  into the low SRAM tail and acts on the mix only. Test: `node tools/throws_test.mjs`.
- BREAKS OS: Atmos, Hoover, Keys and Reese play from the keys with EDIT (KEYS), like the VAVE synths. Reese
  holds while a key is down and glides between held keys; Atmos swells the chord on the key while it is
  held; Keys plays its chord and lets it ring; Hoover fires a stab. Their sequencers rest meanwhile.
  Test: `node tools/keys_breaks_test.mjs` (after `tools/build-emu.sh --breaks`).
- The manual is interactive: a contents page whose lines are links, PDF bookmarks for every section and
  machine, and every "section N" in the text links there. New section 13, the Drelva app (USB and
  Bluetooth); the cover note says where things stand now.
- The Drelva app over Bluetooth: the remote protocol's SysEx frames now pass over Bluetooth MIDI in both
  directions (before, Bluetooth dropped all SysEx). Answers go back on the link the app used; on
  Bluetooth the state is pushed at most once a second, meters 5 times a second, and the bare "ok"
  answers to knob moves are skipped, to fit the radio's 1 to 2 KB a second. Over USB nothing changes,
  except that the push timers keep running while a frame waits to go out.
- Umbra rebuilt twice the same day. Diogo rejected the legato first version and then a clean saw line
  ("my synths have futuristic, dark sound design"). From the spectra of his own synth bounces (Powders
  II and VII, P33): grainy, metallic, full up to 8 kHz, a low line that never stops, space between the
  hits. Umbra now plays that: FM hits at an inharmonic ratio plus a noise burst, a tuned comb swept over
  four bars, a small dark room of its own (6 KB of lines), and a G2 drone that swells with each hit.
  Same id (19); its old presets load with new meanings for the same knobs.
- Pum removed (id 20; never reuse it).
- The app's mirror: `dv_remote_mirror()` makes a core match a STATE from the device, changing only what
  differs, and `dv_remote_mirror_step()` keeps its 1/16 near the device's. `emu/dv_mirror.c` builds the core
  as a native library for the app, which runs it silently to draw the device's screens and machine
  pictures. The firmware never calls them. Test: `node tools/mirror_test.mjs`.
- The Drelva app's protocol (docs/REMOTE.md): SysEx F0 7D 44 56 over USB MIDI, handled in the main loop
  (never in the audio path). HELLO, STATE (a preset plus what is playing and selected), the machines'
  pages and parameters described by the device itself (so new machines need no app update), WATCH
  (state pushed on change, meters 15 times a second), and PARAM, MIX, LOAD, SELECT, MUTE, PLAY, TEMPO,
  PRESET, ACTION. Frames of the updater and of Melodee's editor are left alone. Test:
  `node tools/remote_test.mjs`.
- Six tracks play again (`DV_LIVE` = 6; Diogo, after trying a six-track test build). Switch-on: 1 Sismo
  Box, 2 Bleeps, 3 Textura, 4 Swarm Engine, 5 Umbra, 6 Liga. Tracks 5 and 6 are reached with OCT+ (the
  four track buttons stay 1-4; in the test build EDIT and GLO wrongly selected tracks 5 and 6, so GLO
  could not open the MIXER). The rail shares its height among the tracks (KEYS a corner mark when the
  cells are short); the MIXER shows six columns, names on two rows, KNOB 1-4 set tracks 1-4 or, after
  a turn of SELECT, 3-6 (marked K1-K4 in the knobs' colours); the Master's ring has six arcs. USB still
  sends tracks 1-4 as stems (Melodee's descriptor). fm1-emu, six heavy machines: ISR 50 %, no lost
  halves over 30 s; the real load is on SYSTEM.
- Fabrica removed (id 12; never reuse it). In its place Pulsar (id 22; Diogo: "something cooler than
  Fabrica"): a dark machine voice that talks in loops. A saw hard-synced to the note through two formant
  band-passes; each hit leaps the sync up and lets it fall (ZAP). Two fixed lanes of other lengths than
  the bar (LEN A moves the sync, LEN B the vowel) turn against the sixteen steps, so the line keeps
  changing for hundreds of steps without anything random. KEYS, follows the swarm's chord, home G2.
  Presets holding Fabrica keep that track's machine.
- Liga (id 21), a new machine: struck metal, dark and futuristic, with no drone and no distortion. Five
  tuned resonators struck by a click and a noise burst; STRUCT bends them from a tuned series through a
  steel bar to a beating plate; DIVE drops each strike onto its note (a zap), SWEEP slides the structure
  over eight bars, ROLL turns steps into ratchets, HAZE keeps the metal singing between hits. Same line
  pages as Umbra (SEED, SPREAD, DENSITY, ACCENT), KEYS, follows the swarm's chord, home G3. Its picture is
  a lattice of five turning polygons, one per mode. Loadable; not on a track at switch-on.
- Less distortion on the drones (Diogo: "the drones have too much distortion"). The master's DRIVE now
  starts at 0 (was 12): at 12 it squashed about a tenth of the mix in its soft clip, now about 1 %.
  Umbra's drone is cleaner: less resonance and saw, so its filter no longer saturates (its harmonics
  above 300 Hz are 25 dB lower), at about the same level. Textura sat in its own soft clip (13 % of it
  past the knee at full level, now 1.4 %; about 4 dB quieter at the same LVL) and Swarm Engine has a
  little more headroom (about 2 dB quieter). Presets saved with DRIVE up keep their drive.
- The whole UI redrawn (Diogo: the screens, the machines' animations and the controls were boring;
  "abstract, futuristic, out of the box"). Every machine now has its own animated picture over most
  of the screen, drawn from what it plays: Sismo Box a core that swells with the kick and sends shock
  rings out, its groove as spokes and a seismograph line; Bleeps rays and echo sparks on a spiral;
  Textura clouds of light; Swarm Engine flocks on tilted orbits; Elastico a plucked string with its
  steps as beads; Fabrica rings of bits; Mini Atlantis a star; Perc Box Euclidean rings with a sweeping
  hand; Phrase Box a radar; Prisma a polar scope; Stab Box beams of light; Umbra an eclipse; in Breaks
  a lit slice grid, interfering Reese waves, an aurora, a vortex, swaying tines and climbing sparks;
  the Master a sun with the tracks as arcs; System a heartbeat. Each knob has a colour (1 green, 2
  cyan, 3 violet, 4 amber) that its parameter wears; turning a knob shows its value large over the
  picture; the tracks sit on a rail at the left; the bar runs as a scanner. New drawing: additive
  glow, anti-aliased lines, hashed particles (every band of a frame draws the same picture). On the
  device image in fm1-emu: the audio load unchanged (27.3 %), 630 screen frames in 11 s against 689.
- A new look (Diogo: the screens were "boring"; he wanted something "abstract but beautiful and
  futuristic"). Every label and value stays where it was; what changed is how they are drawn: a faint
  dot field behind everything; the beat lamps became a ruler of sixteen ticks with the step playing
  as a lime bead; the four track boxes became nodes on a line, each a ring that fills with its level
  (peak as a white dot) and a lime core that slides to the selected track; the machine's picture sits
  in corner brackets instead of a box; the knobs are rings of 21 ticks, lit up to the value with the
  value's tick white; the MIXER's faders are stacks of segments with a white cap. Rings and arcs now
  skip the rows outside the band being drawn (the device draws six bands a frame) and skip the square
  root away from the ring. Measured on the device image in fm1-emu (the LCD at its SPI speed, playing,
  a knob turning): the audio ISR load the same (27.3 % against 27.5 %), more frames sent (690 against
  561 in 11 s). The ruler's ticks, the page marks and the node rings are drawn bright and tall enough
  to read at the LCD's own size.
- The power-on menu is DRELVA OS, its choices VAVE OS and BREAKS OS (Diogo hated the lettering and
  "DRELVA VAVE" did not fit). It is drawn by the core in the house font: the chosen OS large inside a
  ring of ticks, a lime arc that empties as the 3 s run out with a white rider at its end, the two
  choices as pills below, STARTING once chosen.
- Umbra, a new synth machine (id 19), in place of Mini Axiom (removed: Diogo found it too close to
  Prisma; id 9 is never reused, a preset that holds it keeps the track's machine). Diogo asked for a
  synth "more my style, dark and not so stab": two saws, the second detuned, driven into a 24 dB
  low-pass that blooms open over SWELL (15 ms to 1.6 s) and sinks back; the level swells in, nothing
  hits; a resonant band (SHADOW) wanders over three bars against the four-bar filter sweep (MOVE). Its
  line circles G (measured: G2 with D, A flat, C sharp around it), tied notes gliding into each other;
  SEQ rolls the next seed, the keys transpose, KEYS plays it legato. Pages UMBRA, VOICE, LINE. On the
  device image it takes 4 % of the audio time on its track (SYSTEM), Sismo Box 5 %.
- Tracks stay on the bar whatever is pressed, and when (Diogo: "drift every time I make a new sequence,
  mute and unmute"). The clock follower was right; the tracks were not. Two causes, measured with the
  new `tools/phase_test.mjs` (two runs that differ only in when something is pressed must play at the
  same places afterwards; onsets compared by spectral flux, in whole 1/16s):
  - A muted track was not rendered once faded out, so whatever a machine moves sample by sample froze
    for the length of the mute and the track came back out of phase (Sismo Box's and Textura's motion,
    Swarm Engine's breathing). Muted tracks are now rendered like the others: after a mute the output
    is sample for sample what it would have been unmuted.
  - Every machine counted its own steps, so a new pattern (SEQ), KEYS or a load restarted its cycle
    wherever it was pressed: on the old build Bleeps and Mini Atlantis came back whole 1/16s off after
    SEQ. There is now one song position (`dv_song_step`, `dv_song_cycle`: 1/16s since the transport or
    the master's Start) and every sequence, stage, half-time line and tempo-synced sweep is derived
    from it: Bleeps, Elastico, Fabrica, Mini Atlantis (FWD, REV, PEND), Prisma, Stab Box, Swarm Engine,
    Textura, the master LFOs and EVOLVE; in Breaks, Breaks, Reese, Hoover, Keys, Atmos and FX. Reese
    and Hoover's half-time could even start on the off 1/16 after a restart. Atmos's SEQ now moves the
    chord on the next bar. After: 0 x 1/16 on every track and machine of both OSes (the old build: 5
    cases off). On the device image in fm1-emu, three SEQ presses and a mute and unmute while
    following MIDI clock: the kicks stay within -2.6 .. +0.1 ms of a straight line (the one beat
    muted on purpose aside); the clock follower measures as before.
- Clock measured on the device image: `tools/fw_clock_test.sh` runs the firmware in fm1-emu with MIDI
  Start and 40 s of clock at 134 BPM (ticks on the emulator's millisecond, one in 200 lost) and finds
  every kick in the recording (`tools/kick_grid.py`). Before the tick numbering: kicks up to 200 ms
  off and wandering, 16.7 ms sd even around their own line. Now: ±0.3 ms around a straight line
  (sd 0.2 ms). The line runs +399 ppm against the master's beat because the FM-1's codec runs at
  24 MHz / 544 = 44117.6 Hz, not 44100: locked, not drift.
- ALGORITHM nudges while an outside clock is followed (Diogo: give it a job; it did nothing with EXT):
  a millisecond a detent, clockwise later, -40 to +40 ms, shown on the top line (NUDGE +3 MS). It is
  System's clock OFFSET, stored when the transport stops (no flash write while playing).
- Clock OFFSET had its sign backwards (a positive offset played earlier, not later as System and the
  manual say); fixed.
- MIXER on GLO (Diogo asked): the four tracks side by side, each with its machine, a fader and its
  level meter with peak; KNOB 1 to 4 set the levels of tracks 1 to 4 (the same LEVEL as each MIX
  page), HOME + a track button mutes (grey, M). GLO lights while it is open; GLO again, REC, SAVE or
  ARP close it. KEYS recording moves from GLO to SEQ (in KEYS the machine's own action means
  nothing): SEQ is REC and lights while recording, HOME + SEQ clears the lane.
- MIDI clock: a lost tick no longer throws the grid off for good (Diogo: "drift pa caralho, sempre a
  mexer"). The follower counted ticks, so each tick lost on the way put every 1/16 a tick late (19 ms
  at 134 BPM) and bent the tempo fit for two beats; one lost tick in 500 left the steps up to 64 ms off
  the master and they never came back. Ticks are now numbered by time on a clean link (TRS, USB,
  timestamped Bluetooth): a gap of a whole number of ticks is a loss and the new tick takes its real
  number; a 1/16 boundary whose tick was lost is still taken. Two long gaps in a row are a slower tempo,
  not losses (half time). Four ticks in a row off the line restart the fit at the new tempo, and a big
  phase error is pulled in faster: a tempo jump settles in 1 to 3 s (was 5 to 7). Measured with
  `tools/clock_test.mjs` (new rows: lost ticks, tempo ramps and jumps, and a drift column): 1% ticks
  lost on TRS now ±0.3 ms, drift 0; every earlier row unchanged.
- Battery on the top line (Diogo asked): three bars left of the tempo, read from the FM-1's battery
  divider with Melodee's thresholds (ADC ch3, 531 / 561 / 591); full and lime on USB power; one bar
  or none blinks. BPM / EXT moves left of it while the machine's name leaves room. Platform:
  `dv_set_battery()`; emulator `web_battery`, `tools/shot.mjs` action `v<bars>:<usb>`.
- KEYS: play the synth machines yourself (Diogo: switch the sequencer off and record on the keys). On
  Bleeps, Elastico, Mini Atlantis, Mini Axiom, Prisma and Stab Box, EDIT turns the machine's sequencer
  off and the keys play it, also with the transport stopped: the G in the middle is the machine's home
  note in its register (ROOT or TUNE still move it), the last key pressed sounds and letting it go falls
  back to the highest still held; Stab Box plays its chord on the key. SEQ is REC (it was GLO; see MIXER): what is played lands
  on the nearest 1/16 of a one-bar lane per track, over what was there, with the length it was held, and
  plays back every bar (a key held takes the voice); HOME + SEQ clears the lane. EDIT lights in KEYS,
  SEQ while recording; the track number shows K (R while recording). Presets keep KEYS and the lanes
  (older presets load with the sequencers on). Machines gain a `play` callback, an audio root in
  `audio_ram.py`. Test: `node tools/keys_test.mjs` (pitch of each machine's G and A keys, a recorded bar
  played back on its 1/16s, preset round trip).
- Phrase Box sounds bigger (Diogo: the shots sounded weak and cheap). The toy shots are gone: Laser,
  Alien, Data and Sonar became Whoosh (a noise pass-by with a doppler fall), Braam (a driven saw stack,
  trailer style), Glitch (band-passed noise and bleeps cut on the 1/32s, crushed) and Drop (a
  downlifter over a sub falling two octaves). Hit has four layers (sub, a falling body, a crack, the
  crash), Zap two detuned FM voices over a sub, Metal noise rung through four plate modes. Everything
  rings in a room of its own (TAIL sets how long) and the shots are louder, near full scale. Same
  parameters: presets keep their Phrase Box settings.
- Textura follows Swarm Engine's chord (when one is on a track) and glides there: on the swarm's Dm7
  the haze sang B flat against its A (measured per four bars); now D, F, A, C. No new parameter.
- Bleeps never plays the same twice (its level per bar repeated exactly every four bars): page MOVE.
  MOVE breathes TONE and DECAY over sixteen bars and swells the echo over eight; VARY makes a few notes
  per pass jump an octave or play as a ghost (never the first, none drops out). The stored pattern does
  not change. Old presets load Bleeps with its defaults (two more parameters).
- Screen colours brighter for the FM-1's small LCD (Diogo: hard to see): knob tracks, outlines and
  panels lighter, grey labels and the lime stronger; the black background stays.
- Phrase Box is an FX box now (Diogo: "mais bluezone, como gosto de fxs"). Between the phrase lines it
  drops sci-fi shots on the off-beats (page SHOTS: DENSITY, EVERY 1/2/4 bars, COLOR, SHOTS level), never
  over a build or on the line. Eight shots, each a pad on the keys (the next eight an octave up): Hit, Zap,
  Metal (inharmonic FM and ring partials through a resonant band), Laser (a chirp with dotted-1/8 dub
  repeats), Alien (ring modulation through a talking low-pass), Data (crushed bleeps on the 1/64s, G
  minor pentatonic), Jet (noise into a comb that shrinks to G5), Sonar (a G5 ping with repeats); the
  playing pad lights. New transitions JET and METAL, also in VARY. CRUSH (bits and rate) on the HIT
  page. SEQ fires a random shot (it fired a hit). Every envelope rises in and no oscillator restarts:
  0 clicks over the 16 pads. Old presets load Phrase Box with its new defaults (more parameters).
- PRESETS: OCT+ on an empty slot loads the switch-on sound (top line SWITCH-ON) instead of doing
  nothing, so a saved preset 1 (which power-on loads) can be replaced by the new switch-on set.
  Test: `node tools/boot_preset_test.mjs` (bit-identical to a fresh power-on).
- Swarm Engine always starts on the home chord (the first build started SEED 9 on the IV chord).
- Switch-on tracks (Diogo asked): 1 Sismo Box, 2 Bleeps, 3 Textura, 4 Swarm Engine. Elastico is loadable.
- Swarm Engine rebuilt (Diogo: "muito podre, sempre o mesmo som"; it was one fixed chord with one slow
  sweep). Same id 5; its old presets load with the new defaults. Now the swarm moves, always counted
  in beats: each voice breathes on its own cycle (3, 5, 7, 11 beats) and each oscillator's detune
  wanders every bar (DRIFT); the chord walks a four-chord PATH every CHANGE bars and glides there
  (GLIDE); a sixteen-step PULSE opens the level and the filter (HITS, DECAY, SEED), bent a little each
  bar by DRIFT on an eight-bar cycle; TONE sweeps over eight bars (MOVE). CHORD Root, 5th, Min7, Sus,
  Min9, Cluster. The paths keep a minor seventh on every root inside the key (Minor i iv i v, Dorian
  i ii i v, Pedal, Wide). The keys are the pulse's step editor (white: steps, first black: CLEAR).
  Pages SWARM, MOVE, PULSE, TONE. fm1-emu: 10 % of the audio time (was 8).
- Tuning, measured on renders (pitch classes per stem): everything now in G. Bleeps was in C (ROOT 0)
  and its seed 11 sat on D: ROOT 7 by default and the scales weighted three in eight to the root (89 %
  G now). Textura's root was A: G now, and OCTAVE 2 by default (G4) so it sits above the swarm instead
  of in its 150-400 Hz band. Swarm Engine's first paths walked to F minor (A flat on a G kick): fixed.
- MIDI clock drift on the device (Diogo, 2026-11-24: drift with outside machines, worst while turning
  knobs or switching tracks on). Two causes, both fixed. (1) The platform stamped each clock tick from
  the moment the core read it, so the time spent rendering the first block of a half (more with more
  tracks, more while a knob turned) leaked into every stamp; ticks are now placed against the
  estimated edge of the half buffer, plus 64 samples for the second block, and a tick that came after
  the block's start waits for the next block. (2) An overrun long enough to swallow a whole half buffer
  (the DMA flag merges two halves) made the core's sample count fall behind the master; the ISR now
  counts the lost halves from the timer and passes them to `dv_clock_skip`, which moves the time and
  the step grid on (owed steps fire at once). `tools/clock_test.mjs` gained overrun cases: with 1-5 %
  of halves lost the steps stay within about ±4 ms of the master (±57 ms before).
- Four tracks play, not six (Diogo: four, but flawless). `DV_LIVE` = 4: tracks 5 and 6 stay empty (kept
  in the data so presets and USB keep their shape; a six-track preset drops them), their machines
  are free to load on 1-4. Switch-on: 1 Sismo Box, 2 Elastico, 3 Textura, 4 Swarm Engine; Breaks: 1
  Breaks, 2 Reese, 3 Atmos, 4 Hoover. The track strip, SYSTEM's load line and the master's meters
  show four. fm1-emu, Drelva OS: ISR time 34.6 % -> 29.6 %, LATE 0.
- Navigation (Diogo asked): SELECT turns the pages; OCT- / OCT+ step through the tracks (1 to 4, then
  MASTER and SYSTEM). In the MACHINE and PRESETS menus SELECT, OCT- and OCT+ keep their jobs.
- Elastico: a simpler sequencer (Diogo: "uma, duas notas"). Two notes on sixteen steps instead of the
  eight ML-185 stages: each step is off, NOTE 1 or NOTE 2 (INTERVAL above, default the octave), with or
  without ACCENT. The keys are the step editor on every page, as on Perc Box (white: steps; black:
  NOTE 1, NOTE 2, ACCENT, CLEAR), lit with the playing step blinking. New NOTES page: INTERVAL, LENGTH
  (1-16), DIV, GATE. SEQ rolls a two-note figure. The voice is unchanged. Elastico's parameters
  changed, so its part of older presets loads with the new defaults.
- Device audio load, from Diogo's SYSTEM photo (tracks 11 20 5 9 5 2 FX13, peak 98 %, LATE 2987, tracks
  2-6 muted, Mini Axiom on 2): a muted track that has faded out is no longer rendered (its sequencer
  still steps), and every track's gain ramps over the block (no click on mute or level). Mini Axiom
  builds its wave a slice a block (32 points) into a second buffer instead of the whole wave in one
  block every 8 (that block was the spike); its folder is skipped at FOLD 0. Elastico works out its
  pitch and filter every 8 samples. SYSTEM drops the word CPU so the line no longer runs into AUDIO.
- SYSTEM's AUDIO line now alternates every 2 s with where the audio time goes: tracks 1 to 6 and the
  master (FX), in percent of the budget (`dv_set_ticker`, `dv_part_load`; the device passes its timer).
  Diogo sees LATE 4763 and spikes from power-on on the device; fm1-emu shows 5 6 4 8 2 5 FX9.
- Swarm Engine: one loop per wave (no switch in the 16-oscillator loop), the saw as an integer ramp
  with the polyBLEP only at the wrap. Same level and peak.
- A FILTER page on every track, before MIX (Diogo asked): TYPE Off, Low, High, Band, Notch; CUTOFF
  20 Hz to 20 kHz; RESO. A state-variable filter run twice a sample on the machine's output, before
  its level (USB stems filtered too); Off skips it. Presets: version 4 (seven mix values); versions 2
  and 3 still load, with the filter off.
- Mini Axiom (Diogo: loading it blew the CPU): the mixed wave is copied from the tables in flash into
  RAM every 8 blocks (or at once when the table, mip or mix changes) instead of 8 flash reads a sample;
  pitch, mip and filter are set once a block. Same level and spectrum.
- LFO TARGET as a list (Diogo asked): turning TARGET shows the targets around the chosen one for 1.5 s.
  The targets skip the hidden step parameters (STEP, GEN), so the list holds only real knobs; saved
  TARGET numbers from before may now point at another knob.
- Step editor on the keys for Sismo Box (KICK / RUMBLE / CLEAR on the black keys; the kick pattern is
  editable now, four on the floor by default), Stab Box (white keys switch stabs, first black CLEARs)
  and Bleeps (white keys pick the stage on any page, black keys set its gate and accent). All light
  their keys with the playing step blinking through; the steps are parameters (presets keep them) and
  the pattern knobs (GROOVE/SEED, RHYTHM) only rewrite when they change (GEN). Keys no longer transpose
  these; ROOT does. Phrase Box has no steps, so it keeps no key editor.
- Phrase Box ZAP rebuilt (Diogo: "mesmo podre"): an FM dub laser that rises in over 2 ms (no phase
  reset), drops from five octaves over the hit to one with a slower curve, its FM bite fading as it falls.
- Power-on loads preset 1 when it holds one (Diogo asked). Test: `node tools/boot_preset_test.mjs`.
- Perc Box: step editor on the keys, as on Breaks (Diogo asked). White keys: the 16 steps; black keys:
  HAT, CLAP, PERC, CLEAR; lit steps with the playing step blinking. The steps are parameters (presets
  keep them); HITS or ROTATE rewrite only their own voice, and only when turned (GEN remembers what the
  steps were written from, so loading a preset never overwrites edits).
- Textura rebuilt (Diogo: "uma valente merda"): noise through four resonators tuned to a chord on the
  root (CHORD, TONE breathy to singing, OCTAVE, DRIFT: each voice swells and fades on its own), still
  pumped by the beat; AIR and CRACKLE on MOTION. The keys move the root, SEQ rolls a new drift. Same
  id; its old presets load with the new defaults.
- Master MOD runs only while a track sends to it (and ~90 ms after): with no sends it costs nothing.
  fm1-emu, Drelva OS: ISR time 37.5 % -> 34.6 %. Diogo saw 74 % average on the device.
- Master MOD (chorus, flanger, phaser) is now a send/return (Diogo: keep the beat out of the chorus).
  KNOB 4 on every MIX page is the MOD send (default 0); MOD's MIX knob became RETURN (default 70).
  Machines are loaded with the REC menu only; the LOAD knob is gone. Presets: version 3 keeps four
  mix values; version 2 presets still load (MOD send 0).
- Reese again (Diogo: still not right): square waves (odd harmonics only) on E1 with the fundamental
  high-passed away, as measured on his "dark wub" reference (D1, harmonics 3, 5, 7...), level wub on
  the LFO.
- Breaks: the keyboard is the step editor on every page (Diogo: on the keys, no menu diving). White
  keys: the 16 steps of the bar; black keys: KICK, SNARE, GHOST, HAT, OPEN, RIDE, ACCENT, BAR 1, BAR 2,
  CLEAR, COPY. The keys light the drum's steps with the playing step blinking through (new optional
  `leds` hook in `dv_machine_t`; `dv_led_keys` asks the selected machine). Keys no longer retune.
- Reese rebuilt (Diogo: "muito podre"): two saws ~5 cents apart instead of three up to 2.5 % apart,
  a sine on the root, drive before a 24 dB low-pass, less resonance, a line that stays mostly on the root.
- Breaks kit matched to Diogo's reference one-shots (measured: peak frequency per window, -20 dB
  length, band energy). Kick: a 360 Hz click under 100 Hz within 10 ms, a 48 Hz sub tail (undoes the
  55-60 Hz body of the step before, which went the wrong way). Snare: no low body, a wide band of
  noise at 1-6 kHz, air above with BRIGHT (default 60), a ring at 1.4 kHz, ~290 ms long.
- MACHINE menu on REC (Diogo: a dropdown, not a knob): every machine of the OS in a column; SELECT or
  any knob moves, REC or SEQ loads, OCT- closes. Machines on other tracks are greyed with their track
  number and passed over, so nothing is taken from another track. KNOB 4 on MIX still works.
- Breaks OS heavier, measured against Diogo's 170 BPM reference loops (still "too light"). Breaks
  kick: 200 Hz down to a 55-60 Hz body (was 142 to 42 Hz, sub that small speakers lose), driven,
  longer. Reese: an octave up (E2), notes hold at SUSTAIN (replaces DECAY) instead of dying, RATE
  synced from 1/8 to 4 bars with a 1/4 wub by default, MOVE 65, level dips with the wub, about 7x
  louder (RMS 0.04 to 0.28; the reference wub is 0.22).
- Breaks: an EDIT page (Diogo: edit the break on the keys). INST picks a drum (or ACCENT), BAR one of
  the two bars, and the sixteen white keys switch it on each step. The 32 steps are now parameters
  (presets keep them); SEQ still rolls a new pattern over them.
- Breaks OS has only its own machines (Diogo: none shared between OSes): Breaks, Reese and four new
  ones. Atmos (id 15): a dark pad, four detuned saws on a minor progression, noise AIR, a low filter
  swinging slowly, long swells. Hoover (id 16): the rave stab, four detuned pulse-like saws swooping
  down onto sparse half-time notes, filtered and driven. Keys (id 17): a dark FM electric piano
  comping minor 7/9/11 chords off the beat, with tremolo. FX (id 18): a noise riser over the last bars
  of each phrase that drops on the one, a dark wind, laser zaps. Tracks: Breaks, Reese, Atmos, Hoover,
  Keys, FX.

- Breaks darker (deeper kick, fatter snare low in its band, duller hats, more CRUNCH by default) and
  a new machine, Reese (id 14): three detuned saws turning over, a resonant low-pass breathing with a
  slow LFO and each note, DRIVE, on its own half-time line of long sliding notes.
- Presets: the buffer is 1024 bytes (a Breaks preset is 531; six large machines overflowed 512 and
  wrote past it), and packing stops before the end of the buffer.

- LOAD is a list: turning KNOB 4 on MIX opens a list over the picture with only the machines no other
  track holds (and EMPTY); the middle one loads when the knob rests 0.7 s or on OCT-/OCT+. A turn no
  longer takes a machine from another track (Diogo's request).
- Prisma works out its pitch per block instead of per sample, and PARTIAL's amplitudes and STRING's
  length once per block (Diogo saw LATE 753 with Prisma on the device).

- The second OS is now BREAKS (Ecossistema removed: Diogo disliked it). New machine Breaks (id 13): a
  synthesized break (kick, snare, ghosts, hats, ride, no samples) on 32 slices from STYLE (Break, 2-Step,
  Jungle, Half) and SEED, chopped as it plays (CHOP, STUTTER, FILL, HUMAN), SPEED x2 for a drum and bass
  break over a half-time 86 BPM, SWING, CRUNCH. The OS starts at 86 BPM with Breaks, Stab Box, Textura,
  Fabrica, Bleeps and Prisma. In fm1-emu: CPU 38/39 %, no late blocks. `tools/build-emu.sh --breaks`
  builds an emulator that starts in it.

- Clock follower: the phase correction accepts a master boundary up to a whole step old (it was half),
  which a slow Bluetooth link (a packet every 90 ms) needs: steps wandered +-5 ms there, now under
  0.1 ms. The tempo estimate is smoothed more (Diogo saw it move 133.9-134.1). `tools/clock_test.mjs`
  also measures recovery from a 3 ms slip (a late audio block): 1.4 s.

- SYSTEM shows what the clock follower sees: the input (USB, TRS, BT), the tempo to a tenth and how
  unevenly the ticks arrive (`BT 134.0 +-3MS`), and AUDIO adds the worst block of the last two
  seconds (`CPU 45/80%`), to find on the device why the sync wanders.

- One image, several OSes, chosen at power-on: a menu lists them (Drelva Vave, Ecossistema), the one
  started last is marked; OCT-/OCT+ or SELECT move, PLAY starts at once, else it starts after 3 s. The
  choice is kept; each OS keeps its own presets and settings. The core picks its machines at run time
  (`dv_set_os`); Drelva Vave renders bit-identically. Image 256 KB, RAM 60 KB of 96 KB. Tested in
  fm1-emu (menu, OCT+, PLAY, timeout).

- New machine, Fabrica (id 12): experimental techno from three Turing-machine lanes (METAL: an
  inharmonic FM hit; BREAK: noise through a band the loop retunes; DRONE: a gliding saw through a
  screaming low-pass), each with LOCK, DENSITY, LENGTH and its own DIV, so loops hold, drift or melt
  and run against each other (a 1/4 DRONE under 1/16 METAL: half-time over techno). SEQ redraws every
  loop; a held key freezes them. Every hit rises over ~1 ms: no clicks. Ideas from the Turing lanes of
  Exsiderurgica's groovebox; no code from it.

- Modulation matrix: four LFOs on new Master pages (LFO 1-4: SHAPE Sine/Tri/Saw/Square/S&H/Drunk, RATE
  1/16 to 32 bars locked to the tempo, DEPTH, TARGET any knob of tracks 1-6) and EVOLVE (a chance, each
  bar, that an LFO changes on its own; SEED). A modulated knob keeps its own value: shown, editable and
  saved by presets; the matrix runs in the main loop (`src/dv_mod.c`), never in the audio path. With the
  LFOs off the sound is bit-identical.

- New machine, Bleeps (id 11), from the Drelvarom program: a sine that drops onto each note with a
  pitch envelope, a soft low-pass, its own tempo-locked echo with a dark feedback, on an eight-stage
  ML-185-style sequencer (pitch, length, gate mode, accent; SEQ rolls a pattern in a dark scale). The
  sine is never restarted and notes rise over ~1 ms from where the last one is: no clicks (the
  original restarted the phase). Loadable on any track; in the manual.

- Ecossistema, the second OS (`python tools/build-fw.py --eco` -> `platform/build/ecossistema.fwsc`,
  identity FM-1_771; emulator `tools/build-emu.sh --eco`; install `tools\install-fw.ps1 -Eco`). Six
  species in a food chain, one per track and USB channel: Plankton (FM blips, fed by light), Coral
  (plucked strings), Jelly (soft FM bells), Eel (a gliding saw through a resonant low-pass), Shark (two
  dark detuned saws) and Whale (a slow vowel pad). Each creature has a genome (scale degree, octave, how
  often and where in the bar it sings, timbre), sings on its own grid, ages, starves or is eaten; the
  well fed have young that mutate. Pages: WORLD (SUN, MUTATE, SCALE, SEED, the same on every species),
  LIFE (BIRTH, LIFE, HUNGER, MAX), VOICE (TONE, DECAY, OCTAVE, SING) and MIX; the master, System, presets
  and the clock are Drelva Vave's. Keys move the root; SEQ brings newcomers. The picture is the whole
  sea, this track's species in lime. Presets and settings live in their own storage objects. Machine
  ids 40-45. `tools/eco_test.mjs` runs it for minutes at the knob corners: no NaN, no empty sea, stems
  within +-1; species come and go (with the defaults Plankton is absent 3 % of the time, Shark 41 %).
  In fm1-emu at maximum population: CPU 26-31 %, no late blocks; image 112 KB.

- Clock and transport are taken from one input at a time (USB, TRS or Bluetooth): the first that
  sends clock owns it until it has been quiet for 0.5 s. Two masters at once (the OXI on TRS and
  Bluetooth together, or a DAW's sync on USB) used to interleave their ticks.
- The clock lives in `src/dv_clock.c`, shared by the cores; Drelva Vave renders bit-identically.

- External clock: each tick is placed at the time it was sent (Bluetooth packets carry it; the platform
  passes it with `dv_midi_realtime_late`), and the tempo and phase come from a straight line fitted
  through the last 48 ticks, not from the first and last. In the emulator (`tools/clock_test.mjs`, a
  simulated Bluetooth link at 134 BPM) steps wandered ±8 ms with a packet every 45 ms; now under
  0.1 ms. A lost tick is not put back (Bluetooth retransmits; filling gaps misfired on jittery clocks).
- Screen: only the 8-row strips that changed are sent to the panel, drawing overlaps the transfer and
  the input is read between bands; in fm1-emu with the panel's real SPI timing, ~7 to ~17 frames a
  second. Animations keep real time at the device's frame rate (their clock was capped at 50 ms).

- Bluetooth MIDI: Melodee's port of the Optimist BLE stack, as a peripheral. BT MIDI ON (System >
  LINK, while stopped) starts the radio and the FM-1 advertises as "Drelva XXXX"; the OXI One or a
  computer connects to it, and clock follows as from any input. Address, pairing and calibration
  have their own storage object; SYSTEM's Bluetooth line shows the radio's state. The resource
  region (now with the radio program) is checked at boot. Image 240 KB; arena 232 KB (the build now
  fails if the FX lines stop fitting). In fm1-emu the radio starts and reads VISIBLE; not tried on
  hardware.
- USB OUT TRACKS now acts: tracks 1-4 as four mono inputs (Melodee's descriptor has 2 or 4), and a
  change replugs. SYSTEM and the manual no longer promise six tracks or 7/8; BITS has no effect
  (the host picks 16 or 24 bits).
- First hardware install, 2026-11-23: on Diogo's FM-1 (reporting FM-1_015 before), `tools/install-fw.ps1`
  installed the package and it runs.

- Master effects: three new pages. MOD (chorus, flanger or phaser: TYPE, RATE, DEPTH, MIX), CORPUS
  (a resonator with the four modes of a struck bar, tuned to NOTE: DECAY, BRIGHT, MIX) and GLUE
  (Axiom's chaos compressor on the whole mix: AMOUNT, RELEASE, CHAOS, MIX; on its page the picture
  adds a gain-reduction bar). The delay reaches 3/8 and 1/2. Order: delay and reverb, MOD, CORPUS,
  GLUE, filter, drive. With the three MIX knobs at 0 the mix is the same, to the bit, as before
  (`tools/fx_test.mjs` renders every effect and checks for NaN, overload and silence). Presets saved
  before load with the new pages at their defaults.
- The FX lines (196 KB) moved to the resource arena, Melodee's engine memory, unused by Drelva after
  boot; the pool holds 81 KB. In fm1-emu with MOD, CORPUS and GLUE on: CPU 47 %, no late blocks.
- The device image has its own package identity, FM-1_770, so no installer takes it for a Melodee
  build. Its update loader is still Melodee's (`ota-FM-1_900`), so an interrupted write can be
  finished. `docs/INSTALL.md` and `tools/install-fw.ps1` install it (V16 to V15 with M-VAVE's
  updater first) and say which steps have been tried. In fm1-emu, SAVE while playing works on both
  flash parts with no late blocks.
- Presets saved before new master pages existed load those pages at their defaults.

- New machine, Prisma: a macro oscillator with eight models of our own (VA, Fold, FM, Vowel,
  Partial, String, Modal, Dust), each played with HARM, TIMBRE and MORPH, through a low-pass gate
  (DECAY, COLOR), on a generative line with MOVE and TMOD on TIMBRE. Its picture is a live trace of
  the sound. In fm1-emu, PARTIAL on track 4: CPU 39 %, no late blocks; image 193 KB.
- New machine, Mini Axiom: the Axiom voice made small. Two wavetable oscillators on twelve of
  Axiom's tables (8 frames, 4 band limits, 96 KB, made by `tools/gen_wavetables.py`), POS swept by
  MOVE, a wave folder, a resonant low-pass and a modal resonator, playing its own generative line
  (SEED, HITS, LENGTH, SCALE) that EVOLVE keeps changing. Loadable on any track. In fm1-emu, on
  track 4: CPU 37 %, no late blocks; image 189 KB.
- Stab Box's picture no longer counts down inside the drawing (bands drew it several times a frame).
- `tools/emu-fw.sh` runs the device image in fm1-emu: it boots, draws, plays; SYSTEM reads CPU 39 %.
- SYSTEM shows the device's audio load (AUDIO: CPU % and late blocks; NOT MEASURED in the emulator).
- Device glue: the house palette for the boot and UBOOT screens; settings are written only when
  SYSTEM is left (a flash write stops audio briefly, as in Melodee; saving a preset while playing
  does too); the FX memory is attached only if it fits.
- First device image: `python tools/build-fw.py --drelva` builds `platform/build/drelva-vave.fwsc`
  (app 85 KB, `.data+.bss` 18 KB, pool 200 KB of 358 KB) with every Melodee build check passing:
  audio graph in SRAM (all machines' render/step/reset), stack audit, boot compression, register
  access. `platform/firmware/src/drelva.c` keeps Melodee's HAL, USB, TRS MIDI, storage, update
  entry and boot; `drelva_audio.c` and `drelva_main.c` drive the core. One core, Bluetooth and
  USB host off, Melodee's USB descriptor unchanged. Not run on hardware or in fm1-emu yet.
- `platform/`: Melodee forked as the device layer; builds byte-identical to upstream.
- Band drawing (`dv_draw_band`), checked against whole-screen drawing by `tools/band_test.mjs`.
- The core compiles cleanly with the device compiler (JieLi clang 4.0.1, Melodee's flags):
  38 KB code, 32 KB constants, 3.3 KB RAM.
- `tools/build-fw.py` builds the FM-1 firmware on Windows with JieLi's Windows toolchain
  (no Docker or WSL); unmodified Melodee builds with it.
- Screen animation, timed by the audio rendered (the same on the device at any frame rate):
  the track highlight slides, knobs glide to new values, beat lamps glow and fill through the
  beat, meters fall smoothly with a peak mark, messages slide in and fade. Sismo Box bars jump
  with the real kick and leave a trail; Perc Box has a gliding playhead and hits that flash;
  Phrase Box's bar moves smoothly and breathes past the line; Textura shimmers.
- The platform calls `dv_ui_tick()` once per frame before `dv_draw()`; drawing only reads.
- `tools/anim_frames.mjs` + `tools/anim_gif.py` record the screen as a GIF.
- Master delay and reverb memory now comes from the platform (`dv_fx_attach`), so it can live
  in the device's SRAM pool instead of static RAM; the sound is bit-identical.
- SYSTEM: with USB OUT on TRACKS, 24 bits sends the six tracks only (full-speed USB has no room
  for eight 24-bit channels); 16 bits sends the six tracks plus the mix. Manual updated.
- `docs/PORT.md`: how the core meets Melodee's platform layer, RAM budget, open risks.
- tools/pack-emu.py packs the web emulator into one HTML file that opens from disk; it is published on GitHub Pages and as a release download.
- Project created; research notes in `docs/RESEARCH.md`.
- Melodee v1.6.1 imported unmodified in `base/` as the platform to build on.
- Drelva core (`src/`): six tracks, one machine per track, one mono output per track, clock,
  one-screen UI in the house look (Michroma, lime on dark).
- First machine: Sismo Box, ported from Drelvarom to float DSP at 44.1 kHz.
- Browser emulator build (`tools/build-emu.sh`) and a headless render test (`tools/render_test.mjs`).
- Screen redrawn: anti-aliased rounded cards, house knobs with value arcs, beat lamps,
  a level meter on every track.
- External MIDI clock: tempo and transport follow incoming clock (meant for Bluetooth);
  the follower averages link jitter instead of playing it.
- Second machine: Mini Atlantis (SH-101 style voice with the stage sequencer and pattern
  generator of Atlantis Seq); the keyboard transposes it.
- Sismo Box: kick, rumble and ducking times now match Drelvarom (they were 4.6 times too long).
- Three more machines ported from Drelvarom: Phrase Box, Stab Box, Swarm Engine.
- Master section (ARP): tempo-synced dub delay, reverb, one-knob filter and drive. Every
  track has a MIX page with level, delay send and reverb send. Track outputs stay dry.
- Presets: 8 slots holding every parameter, the mix and the tempo (SAVE button).
- Sismo Box: the generated groove is now a SEED parameter, so presets recall it.
- Two new machines: Perc Box (hat, clap, FM perc on Euclidean patterns) and Textura.
- LOAD on the MIX page puts any machine on any track; presets remember it.
- SYSTEM settings (ARP twice): clock source and offset, MIDI clock send, Bluetooth MIDI,
  USB layout and bit depth, brightness, key lights.
- Manual: `docs/Drelva-Vave-Manual.pdf`, built by `tools/make_manual.py` from emulator screens.
- Tuned for techno at switch-on: all machines in G, a louder kick, a five-stage Phrygian line
  on Mini Atlantis, sparser Perc Box, Phrase Box on 8-bar phrases with VARY, darker repeats.
- Swarm Engine: TONE (low-pass) and MOVE (slow sweep). Master: PUMP ducks every track but the
  kick's on each beat (mix only).
- Mini Atlantis: the sequencer now works like an ML-185. Each of the 8 stages is edited on
  its own (pitch, pulses, gate mode, slide, accent, skip; white keys pick the stage), with
  LAST, playing order (forward, reverse, pendulum, random, drunk), clock division and gate
  length. The picture shows eight sliders and pulse lamps. Presets keep the stages. The
  FILTER page and ROOT are gone (use PLAY, TUNE; KEYTRK moved to LFO). Older presets keep the
  machine's current settings.
- `tools/fuzz_test.mjs`: random panel input, fails on any bad sample.
- Elastico replaces Mini Atlantis: Parkoid's elastic FM voice with a spring that starts from
  rest (no jump, so no click), a soft attack and a slow drift, on the ML-185 style stage
  sequencer. Mini Atlantis stays as a machine you can load, but is no longer on a track at
  switch-on.
