# How other FM-1 firmwares follow MIDI clock

Read 2026-11-26 (Diogo asked how the other OSes do it). The sources: Melodee in `base/` (local, read
directly); Felucca (github.com/hugelton/Felucca, `main`, `firmware/src/midi_clock.c`, `seq.c`,
`midi_uart.c`, `timer5.c`) and M-VAVE's FM1 Open SDK (github.com/m-vave/fm1_open, `app/midi_router.c`,
`app/instrument.h`), both read on GitHub. No binary was disassembled.

## Felucca (the original open firmware)
- Ticks: TRS polled from the 10 kHz TIMER5 ISR at 2 kHz; stamped in whole milliseconds (`fm1_ms`).
- Phase is tick-counted: every 0xF8 adds exactly 1/24 of a beat (1000 of 24000 units) to `pos`.
  Between ticks `midi_clock_advance()` interpolates with the last interval only and never passes the
  next tick (`offset <= pulse - 1`).
- Tempo: measured over 6 ticks, whole ms, no hysteresis; used for display and to rescale phases.
- No smoothing, no PLL, no latency compensation. A lost tick leaves the sequencer 1/24 behind for the
  rest of the run (only Start or Continue resyncs). Over 500 ms without ticks: stops.

## Melodee (our base, `base/firmware/src/midi_clock.c`)
- The same tick-counted phase (1024 units a tick, never past the next tick), with the fixes Felucca
  lacks: timer ticks instead of ms, a pulse counter from the input queue so lost ticks are counted
  back in (`pulses = count - pulse_count`), a tempo filter over two beats that locks at once on a
  change over 6.25 %, BPM display hysteresis, LFOs on the measured tempo pulled back to the song.

## M-VAVE stock (FM1 Open SDK)
- The app layer only routes: the first port that sends clock owns it until 2 s of silence. The
  follower is in the binary `sdk/lib/libfm1_engine.a`, not visible. Its header says MIDI mode
  "advances only on received F8", Start/Continue wait for the next tick, and clock loss stops
  playback: tick-counted as well, by its own description. Not verified.

## Drelva Vave (`src/dv_clock.c`)
- Ticks stamped against the audio half-buffer edge, numbered by time (a lost tick keeps its number),
  a least-squares line through two beats of ticks gives the tempo, and the 1/16 grid is pulled toward
  the master's boundaries (gain 0.15, 0.5 past a big error). Ticks' jitter is averaged out instead of
  passed on; measured on the device image: kicks within ±0.3 ms of a straight line with 1-in-200 ticks
  lost and every tick rounded to a millisecond.
- The trade: the tick-counted design can never be more than a tick off the master, but passes every
  tick's jitter (0.5-1 ms and more over USB) straight to the notes and, in Felucca, loses a tick for
  good. Ours is smoother and recovers lost ticks, but relies on the line fit: a misread (a tempo jump,
  a bunched link) costs a moment of pull. The drift Diogo heard on SEQ / mute was not the follower
  (fixed 2026-11-26: the song position, `dv_song_step`).
