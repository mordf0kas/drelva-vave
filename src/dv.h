/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Drelva Vave core: six tracks, one machine per track, each with its own voice and its own
 * mono output (one USB channel per track on the device), plus a master section with a delay,
 * a reverb and an output stage that only the stereo mix goes through. The core knows nothing
 * about the hardware: the platform feeds it buttons, keys, encoder turns and MIDI real-time
 * bytes, asks it for audio blocks and for a 240 x 240 RGB565 frame, and stores presets. */
#ifndef DV_H
#define DV_H
#include <stdint.h>

#define DV_FS 44100
#define DV_BLOCK 64u
#define DV_TRACKS 6u
#define DV_LIVE 6u                  /* tracks that play (Diogo, 2026-11-26: six again; was four from 2026-11-24) */
#define DV_LCD 240u
#define DV_PRESETS 8u
#define DV_PRESET_BYTES 1024u           /* six tracks of the biggest machines and the master fit (about 600 B) */
#define DV_STORE_SLOTS (DV_PRESETS + 1u)   /* the presets, then the system settings */

/* panel ids, as the FM-1 key matrix reports them */
enum { DV_BTN_OCT_DN, DV_BTN_OCT_UP, DV_BTN_FX, DV_BTN_SCL, DV_BTN_ENV, DV_BTN_LFO, DV_BTN_EDIT,
       DV_BTN_GLO, DV_BTN_HOME, DV_BTN_SAVE, DV_BTN_ARP, DV_BTN_SEQ, DV_BTN_PLAY, DV_BTN_REC };
enum { DV_ENC_SELECT, DV_ENC_ALGORITHM, DV_ENC_KNOB1, DV_ENC_KNOB2, DV_ENC_KNOB3, DV_ENC_KNOB4,
       DV_ENC_PRESETS };

typedef struct {
    const char *name;
    int16_t min, max, def;
    const char *const *choices;   /* names for min..max, or 0 for a number */
} dv_param_t;

typedef struct {
    const char *name, *short_name;   /* short: six letters at most, for a knob */
    uint8_t id;                      /* stored in presets: never reuse or renumber */
    uint8_t nparams, npages;
    const dv_param_t *params;
    const char *const *page_names;
    const int8_t (*layout)[4];    /* parameter index per page and knob, -1: empty */
    int16_t *values;
    void (*init)(void);
    void (*update)(void);                          /* values changed; UI context */
    void (*reset)(void);                           /* the pattern restarts; may be 0 */
    void (*step)(unsigned step16, float step_len); /* audio context, each 1/16; length in samples; may be 0 */
    void (*render)(float *out, unsigned n);        /* audio context, mono; may be 0 */
    void (*action)(void);                          /* SEQ button; may be 0 */
    void (*key)(int note);                         /* a key went down, 0..26 from the left; -1: all up; may be 0 */
    void (*visual)(uint16_t *fb, int x, int y, int w, int h, unsigned step16);
    uint32_t (*leds)(void);                        /* keys to light, bit n = key n; may be 0 (main loop) */
    /* KEYS (EDIT): a note played on the keys or by the track's recorded lane. Audio context. semi: semitones
       over the machine's home note (G at its register, moved by its own root or tune), from the G key in
       the middle; on 0: let go. A machine with play can have its sequencer switched off; may be 0. */
    void (*play)(int semi, int on);
} dv_machine_t;

/* audio critical section provided by the platform (e.g. interrupts off around preset/machine swaps) */
void dv_set_lock(void (*lock)(void), void (*unlock)(void));

/* the OS this image runs (several are built in; the platform chooses at power-on, before dv_init) */
unsigned dv_os_count(void);
const char *dv_os_name(unsigned which);
void dv_set_os(unsigned which);
/* the power-on menu, a band of it (as dv_draw_band); at: the OS marked; left: 0..1 of the wait to go, < 0 chosen */
void dv_boot_band(uint16_t *fb, int top, int rows, unsigned at, float left);
unsigned dv_os(void);
void dv_init(void);
void dv_buttons(uint32_t held);            /* current mask; the core finds the edges */
void dv_keys(uint32_t held);
int dv_keys_on(const dv_machine_t *m);   /* its track plays from the keys (KEYS): its own sequencer rests */
void dv_encoder(unsigned id, int delta);
/* MIDI real-time bytes from any input (USB, DIN, Bluetooth): 0xF8 clock, 0xFA start,
 * 0xFB continue, 0xFC stop. With a clock coming in the tempo follows it. */
void dv_midi_realtime(uint8_t status);
/* the same for a message that arrived `samples_ago` before the block now starting (a Bluetooth packet carries
 * several clock ticks; the platform knows when each was sent) */
void dv_midi_realtime_late(uint8_t status, uint32_t samples_ago);
uint32_t dv_last_step_sample(void);          /* when the last 1/16 started, in samples (tests) */
/* one block: DV_TRACKS dry mono stems of DV_BLOCK samples, and the stereo mix with the effects */
void dv_render(float stems[DV_TRACKS][DV_BLOCK], float *left, float *right);
/* Screen. The platform calls dv_ui_tick() once per frame (it advances every animation by
 * the audio time rendered since the last call), then dv_draw(), which only reads state and
 * may run more than once per frame (band drawing). */
void dv_ui_tick(void);
void dv_draw(uint16_t *fb);                /* host-order RGB565 */
/* the same picture, only screen rows top..top+rows-1, into fb of rows x 240 pixels */
void dv_draw_band(uint16_t *fb, int top, int rows);
uint32_t dv_led_buttons(void);
uint32_t dv_led_keys(void);

/* system settings (dv_system.c), for the core and the platform */
enum { DV_SET_CLOCK_SOURCE,   /* 0 auto: follow MIDI clock when it comes; 1 internal only */
       DV_SET_CLOCK_OFFSET,   /* ms added to the followed clock; negative plays earlier */
       DV_SET_CLOCK_SEND,     /* 1: send MIDI clock (platform) */
       DV_SET_BLUETOOTH,      /* 1: Bluetooth MIDI on (platform) */
       DV_SET_USB_AUDIO,      /* 0 stereo mix; 1 six tracks + mix (platform) */
       DV_SET_USB_BITS,       /* 0: 16 bit; 1: 24 bit (platform) */
       DV_SET_BRIGHT,         /* screen brightness, 10..100 (platform) */
       DV_SET_KEY_LEDS,       /* 1: key lights on (platform) */
       DV_SET_COUNT };
int dv_setting(unsigned which);
int dv_clock_nudge(int delta);             /* the clock OFFSET moved by delta ms; returns it */
void dv_system_save(void);                 /* writes the settings if they changed */
void dv_set_load(int cpu_percent, unsigned late);   /* the platform's audio load, shown on SYSTEM; -1: unknown */
void dv_set_load_peak(int cpu_percent);             /* the worst block of the last seconds, for SYSTEM */
/* the platform's clock, to measure each track's render and the master (SYSTEM shows them); optional */
void dv_set_ticker(uint32_t (*now)(void), uint32_t ticks_per_second);
int dv_part_load(unsigned part);           /* percent of the audio budget: 0..5 the tracks, 6 the master; -1 unknown */
void dv_set_battery(int bars, int powered);  /* the header's battery: 0..3 bars, -1 unknown (none drawn); powered: USB */
void dv_set_clock_input(const char *name); /* where the followed clock comes from: "USB", "TRS", "BT" */
int dv_clock_ext_tenths(void);             /* the followed tempo in tenths of a BPM; 0: not following */
float dv_clock_jitter_ms(void);            /* how unevenly its ticks arrive, on average */
unsigned dv_clock_gaps(void);              /* clock ticks that seem lost on the way, since power-on */
/* the modulation matrix (dv_mod.c): call from the main loop often (it acts at most every 5 ms) */
void dv_mod_tick(void);
int16_t *dv_mod_value(const dv_machine_t *m, int param, int16_t *value);   /* a modulated knob's own value */
/* a track's FILTER knob for the LFOs: which 0 CUTOFF, 1 RESO; its value and definition; 0 past the live tracks */
int16_t *dv_track_filter(unsigned track, unsigned which, const dv_param_t **d);
int16_t dv_mod_saved(const dv_machine_t *m, int param);                     /* what a preset keeps */
void dv_mod_forget(void);                                                   /* the values in place are the bases */
void dv_set_bluetooth(const char *status, int connected);   /* the radio's state for SYSTEM; 0: the setting alone */

/* for the machines and the master section */
int dv_is_playing(void);
int dv_clock_is_external(void);
int dv_machine_page(const dv_machine_t *m); /* the page shown of the track (or the master) holding m; -1 if none */
float dv_step_phase(void);                 /* 0..1 through the current 1/16; 0 when stopped */
/* The song position: 1/16s since the transport (or the master's Start) began, the step playing now.
 * Everything a machine plays in time is derived from it, never counted by the machine itself: a
 * sequence's place, a pattern's stage, a tempo-synced sweep. Then a new pattern (SEQ), a mute, KEYS or a
 * machine loaded mid-bar can never leave a track off the bar (Diogo 2026-11-26: "drift every time I make
 * a new sequence, mute and unmute"). Stopped, it walks on at the internal tempo, so drones keep moving. */
uint32_t dv_song_step(void);
float dv_song_cycle(unsigned steps);       /* 0..1 through a cycle of `steps` 1/16s, from the song start */
int dv_chord_shift(void);                  /* semitones (-6..5) the swarm's chord is from its home; 0 with no swarm on a track */
int dv_swarm_chord(void);                  /* Swarm Engine: its chord's root on its PATH, in semitones */
float dv_ui_dt(void);                      /* seconds the last dv_ui_tick() covered (at most 0.05) */
float dv_ui_time(void);                    /* seconds of UI time, for slow motion in pictures */
float dv_ease(float now, float target, float tau);   /* one UI step of a smooth follow, tau in s */
float dv_meter(unsigned track);            /* recent peak of a track, 0..1 */
float dv_level_of(const void *machine);    /* the eased level of the track holding a machine, 0..1 (pictures) */
float dv_meter_out(unsigned channel);      /* recent peak of the mix, left / right */

/* master effects (dv_fx.c): sends in, stereo mix in and out */
unsigned dv_fx_mem_size(void);             /* bytes of delay/reverb memory the platform must provide */
void dv_fx_attach(void *mem);
unsigned dv_fx_mod_mem_size(void);         /* MOD's lines, a second block (16 KB); without it MOD is silent */
void dv_fx_attach_mod(void *mem);              /* once, before audio starts; 4-byte aligned; no FX until then */
float dv_fx_pump(void);                    /* 0..1: how far each beat ducks the tracks without the kick */
void dv_fx_sweep(float amount);            /* ENV held: 0 none .. 1 a high-pass swept up to about 3 kHz (audio) */
/* the platform's memory for the roll (LFO held: the mix repeats a 1/16 or 1/32), any size, 4-byte aligned;
   stereo 16-bit frames, about 28 KB holds a 1/16 at 134 BPM. Without it the roll does nothing. */
void dv_roll_attach(void *mem, unsigned bytes);
void dv_fx_process(const float *to_delay, const float *to_reverb, const float *to_mod, float *left, float *right,
                   float step_len);

/* the Drelva app: remote control over MIDI SysEx F0 7D 44 56 cmd .. F7 (docs/REMOTE.md); main loop only */
void dv_remote_in(const uint8_t *body, unsigned n);  /* one received frame: the bytes between F0 and F7 */
unsigned dv_remote_out(const uint8_t **frame);       /* a whole F0..F7 frame to send (its length), 0: none */
void dv_remote_sent(void);                           /* it went out */
void dv_remote_tick(float dt);                       /* pushes the state and meters while an app watches */
void dv_remote_slow(int on);                          /* 1: the app is on a slow link (Bluetooth): fewer pushes */
int dv_remote_mirror(const uint8_t *state, unsigned n);  /* the app's mirror: match a STATE body */
void dv_remote_mirror_step(unsigned step16);          /* the app's mirror: the device's 1/16 (METERS) */

/* preset storage, provided by the platform: bytes read (0: empty slot), 1 on a successful write */
unsigned dv_store_read(unsigned slot, uint8_t *data, unsigned size);
int dv_store_write(unsigned slot, const uint8_t *data, unsigned size);

extern const dv_machine_t DV_ATMOS, DV_BLEEPS, DV_BREAKS, DV_ELASTICO, DV_FX, DV_HOOVER, DV_KEYS, DV_REESE, DV_LIGA, DV_MASTER, DV_MINI_ATLANTIS, DV_PERC_BOX, DV_PHRASE_BOX, DV_PRISMA, DV_PULSAR, DV_SISMO_BOX, DV_STAB_BOX,
    DV_SWARM_ENGINE, DV_SYSTEM, DV_TEXTURA, DV_TFAM, DV_UMBRA;
#endif
