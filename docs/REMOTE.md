# Drelva app protocol (remote control)

The Drelva app (Windows, macOS, Android, iOS) controls the FM-1 over MIDI SysEx. The core side is
`src/dv_remote.inc` (included by `dv_core.c`), the platform side `drelva_remote()` in
`platform/firmware/src/drelva_main.c`, the test `node tools/remote_test.mjs`.

## Transport

- USB MIDI (class compliant). Frames arrive through Melodee's SysEx frame slot (`usb.c`, at most 640 bytes
  between F0 and F7) and are handled in the main loop, never in the audio interrupt.
- Bluetooth MIDI carries the same frames (SYSTEM > BT MIDI on; the FM-1 is visible as "Drelva XXXX" and the
  radio starts only while stopped). `midi_ble.c` gathers the app's frames (F0 7D 44 56 only; the updater and
  the editor stay USB) and answers on the link the app spoke on last. Bluetooth carries about 1 to 2 KB a
  second, so there: the state is pushed at most once a second and not after a PARAM or MIX the app sent,
  meters come 5 times a second, and the plain "ok" answers to PARAM, MIX, SELECT, MUTE, PLAY, TEMPO and
  ACTION are not sent (the app never waits for them). The Bluetooth link is one: a phone and the OXI (or a
  computer) cannot both be connected. Test: `sh tools/ble_sysex_test.sh`.

## Frames

`F0 7D 44 56 cmd args.. F7`. 7D is the MIDI non-commercial ID, 44 56 is "DV". The updater's frames
(`F0 22 24 35 ..`) and Melodee's editor (`F0 7D 46 4C ..`) are different and are never answered here.

- Bytes inside a frame are 7 bit; a frame with a byte of 0x80 or more is ignored.
- A value is 14 bit, two bytes, least significant first, offset by 8192 (-8192 .. 8191).
- Text is ASCII, ended by a 0 byte.
- A block (binary data) is its length as a value (+8192), then groups of up to 7 bytes, each group led by
  a byte holding their high bits (bit i: byte i).
- Every request gets one reply with the same cmd. Commands that change something reply with one byte:
  1 done, 0 refused. Unknown commands get no reply.

## Commands

| cmd | name | app sends | device replies |
|---|---|---|---|
| 1 | HELLO | - | protocol (1), OS (0 Vave, 1 Breaks), live tracks, machines, presets, index of the Master, OS name |
| 2 | STATE | - | a block: 8 header bytes, then a preset (see below) |
| 3 | MACHINE | which: 0 the tracks' FILTER and MIX pages, 1..n a machine, 127 the Master | which, id, name, short name, params, pages; each page its name and four param indices (127: none) |
| 6 | PARAMS | which, first | which, first, count, then count params: name, min, max, default, number of choices (0: a number), the choices |
| 4 | WATCH | 1 on / 0 off | 1 / 0. While on, STATE is pushed when it changes (at most 8 a second) and METERS 15 times a second. Any frame renews it; it lapses 3 s after the last one. |
| 5 | METERS | (pushed only) | the 1/16 playing (127: stopped), the live tracks' meters 0..127, the mix left and right |
| 16 | PARAM | track (0..5, 6 the Master), param, value | 1 / 0 |
| 17 | MIX | track, mix param (0 LEVEL, 1 DELAY, 2 REVERB, 3 MOD, 4 TYPE, 5 CUTOFF, 6 RESO), value | 1 / 0 |
| 18 | LOAD | track, machine (0 empty, 1..n as MACHINE) | 1 / 0 (0: that machine is on another track) |
| 19 | SELECT | track (0..5, 6 Master, 7 System), page | 1 |
| 20 | MUTE | track, 1 / 0 | 1 |
| 21 | PLAY | 1 play / 0 stop | 1 |
| 22 | TEMPO | BPM (60..200) | 1, or 0 while an outside clock leads |
| 23 | PRESET | 0 load / 1 save, slot (0..7) | 1 / 0 |
| 24 | ACTION | track | 1 / 0: the machine's SEQ action |

## STATE

Header: playing, selected (0..5 tracks, 6 Master, 7 System), its page, following an outside clock, MIXER
open, MIXER base (0 or 2), OS, live tracks.

Then a preset as `preset_pack` writes it (version 4): `D V 4 0`, the tempo (16 bit little endian), then for
each of the six tracks and the Master: machine id (0: none), number of params, mute, the seven mix values,
the params (16 bit little endian each); then `K`, 16, and for each live track its KEYS flag, the 16 lane
notes and the 16 gates.

The params are the knobs' own values (an LFO's movement is not in them). Machine ids are fixed (see each
`dv_machine_t`); the app learns names, pages and ranges from MACHINE and PARAMS, never from a list of its own.

## The app's mirror

The app does not receive pictures. It runs this core itself, silently, beside the device
(`emu/dv_mirror.c`, built as a native library: `dvm_boot`, `dvm_state`, `dvm_step`, `dvm_run`,
`dvm_draw`) and gives it every STATE body the device pushes (`dv_remote_mirror`) and the 1/16 from each
METERS (`dv_remote_mirror_step`). The mirror then draws the device's screen at the app's frame rate.
What STATE does not carry (keys held, chord shift, the song step past the bar) is not mirrored, and the
random sparkle of the pictures differs. Test: `node tools/mirror_test.mjs` (two cores, one following the
other).
