/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The Drelva Vave instrument: clock, six tracks, the master section, presets and one screen.
 *
 * Panel:
 *   PLAY            start / stop (the patterns restart)
 *   HOME + keys     the tracks (Diogo 2026-11-27): while HOME is held the first six white keys (F3 G3 A3 B3 C4
 *                   D4) choose track 1..6 and the first six black keys (F#3 G#3 A#3 C#4 D#4 F#4) mute it;
 *                   they light (white: the tracks, black: the muted ones); a key pressed with HOME does
 *                   nothing else until it is let go
 *   FX SCL ENV LFO  throws, while held, never stored (Diogo 2026-11-27): FX the selected track to the delay,
 *                   SCL to the reverb (every track from MASTER or SYSTEM), ENV a high-pass sweep on the mix
 *                   rising over a bar, LFO a roll: the mix repeats from the next 1/16 (a 1/32 when slower
 *                   than the memory allows), down to 1/32 after a bar. Let go: back, the tails ring on
 *   ARP             the master section (delay, reverb, output); again: SYSTEM (clock, links, panel)
 *   SELECT          page (or the preset slot while PRESETS is open); after a track's own pages come
 *                   FILTER (TYPE off, low-pass, high-pass, band-pass, notch; CUTOFF; RESO) and MIX:
 *                   level and the three sends, DELAY, REVERB and MOD (the master's chorus /
 *                   flanger / phaser as a return)
 *   OCT- / OCT+     previous / next track: 1..6, then MASTER and SYSTEM
 *   KNOB 1..4       the four parameters of the page
 *   ALGORITHM       tempo; while an outside clock is followed: NUDGE, the clock OFFSET in ms (later / earlier)
 *   PRESETS         level of the track
 *   SEQ             the machine's action (a new pattern, a hit)
 *   keys            go to the track's machine (transpose, gate, or picking a stage)
 *   EDIT            KEYS on a synth track: its sequencer rests and the keys play it (the G in the middle
 *                   is its home note); the notes recorded on the track's lane play back; EDIT again: SEQ
 *   SEQ             in KEYS: REC on / off (what is played lands on the nearest 1/16 of a one-bar lane,
 *                   over what was there); with HOME held: clear the lane
 *   GLO             the MIXER: the six tracks' levels and meters; KNOB 1..4 set four of them (SELECT: tracks
 *                   1-4 or 3-6); GLO again closes
 *   REC             the MACHINE menu of the track: SELECT or any knob moves, REC or SEQ loads,
 *                   OCT- closes; machines on other tracks are shown but passed over
 *   SAVE            opens PRESETS: SELECT picks one of 8, SAVE stores, OCT+ loads (an empty slot: the
 *                   switch-on sound), OCT- closes
 *
 * Clock: internal by default. When MIDI clock arrives (USB, DIN or Bluetooth) the tempo
 * follows it: the tick period is measured over the last two beats, the internal 1/16 clock
 * runs at that tempo and is pulled gently towards the master's 1/16 grid (steps are counted
 * on both sides, so it cannot settle a step away). The jitter of a Bluetooth link is averaged
 * out instead of being played. MIDI Start, Continue and Stop drive the transport. */
#include "dv.h"
#include "dv_dsp.h"
#include "dv_gfx.h"
#include "dv_clock.h"
#include "dv_mod.h"

#if defined(__GNUC__) || defined(__clang__)
#define DV_BARRIER() __asm__ volatile("" ::: "memory")
#else
#define DV_BARRIER() do { } while (0)
#endif
static void (*plat_lock)(void), (*plat_unlock)(void);
void dv_set_lock(void (*lock)(void), void (*unlock)(void)) { plat_lock = lock; plat_unlock = unlock; }
static void audio_lock(void) { if (plat_lock) plat_lock(); }
static void audio_unlock(void) { if (plat_unlock) plat_unlock(); }

#define MASTER DV_TRACKS           /* the master section is selected like a seventh track */
#define SYSTEM (DV_TRACKS + 1u)     /* and the settings like an eighth */

/* every machine a track can load, in the order MACHINE shows them */
/* The OSes in one image: the platform picks one at power-on (dv_set_os) before dv_init. Each has its
 * machines, its switch-on tracks and mix, and (on the device) its own presets. */
static const dv_machine_t *const MACHINES_BRK[] = {   /* Breaks: its own machines only (Diogo: none shared) */
    &DV_ATMOS, &DV_BREAKS, &DV_FX, &DV_HOOVER, &DV_KEYS, &DV_REESE};
static const dv_machine_t *const MACHINES_DV[] = {
    &DV_BLEEPS, &DV_ELASTICO, &DV_LIGA, &DV_MINI_ATLANTIS, &DV_PERC_BOX, &DV_PHRASE_BOX, &DV_PRISMA, &DV_PULSAR, &DV_SISMO_BOX, &DV_STAB_BOX, &DV_SWARM_ENGINE, &DV_TEXTURA, &DV_TFAM, &DV_UMBRA};
#ifndef DV_DEFAULT_OS
#define DV_DEFAULT_OS 0u
#endif
static unsigned os = DV_DEFAULT_OS;
static const dv_machine_t *const *MACHINES = MACHINES_DV;
static unsigned NMACHINE = sizeof MACHINES_DV / sizeof MACHINES_DV[0];
#define PUMP_EXEMPT (os == 0u ? &DV_SISMO_BOX : &DV_BREAKS)   /* the track with the kick is not ducked */
/* Diogo 2026-11-26: the menu is DRELVA OS, the choices VAVE OS and BREAKS OS ("DRELVA VAVE" did not fit) */
static const char *const OS_NAMES[] = {"VAVE OS", "BREAKS OS"};
static const char *const OS_WORDS[] = {"VAVE", "BREAKS"};
unsigned dv_os_count(void) { return sizeof OS_NAMES / sizeof OS_NAMES[0]; }
const char *dv_os_name(unsigned which) { return OS_NAMES[which < dv_os_count() ? which : 0u]; }
unsigned dv_os(void) { return os; }
void dv_set_os(unsigned which)
{
    os = which < dv_os_count() ? which : 0u;
    MACHINES = os ? MACHINES_BRK : MACHINES_DV;
    NMACHINE = os ? sizeof MACHINES_BRK / sizeof MACHINES_BRK[0] : sizeof MACHINES_DV / sizeof MACHINES_DV[0];
}
enum { MIX_LEVEL, MIX_DELAY, MIX_REVERB, MIX_MOD, F_TYPE, F_CUTOFF, F_RESO, NMIX };   /* the MIX page, then FILTER */
enum { F_OFF, F_LP, F_HP, F_BP, F_NOTCH };
static const char *const FILTER_TYPES[5] = {"OFF", "LOW", "HIGH", "BAND", "NOTCH"};
static const dv_param_t MIX_PARAMS[NMIX] = {
    {"LEVEL", 0, 100, 80, 0}, {"DELAY", 0, 100, 0, 0}, {"REVERB", 0, 100, 0, 0}, {"MOD", 0, 100, 0, 0},
    {"TYPE", 0, 4, 0, FILTER_TYPES}, {"CUTOFF", 0, 100, 50, 0}, {"RESO", 0, 100, 20, 0}};

#define LANE 16                    /* the KEYS lane: one bar of 1/16s */
#define NO_NOTE (-128)
#define KEY_G 14                   /* the key that plays a machine's home note: G4, the middle of F3 .. G5 */
typedef struct {
    const dv_machine_t *machine;
    uint8_t page, mute;
    int16_t mix[NMIX];
    float f_low, f_band;                         /* the track filter's state (audio) */
    float f_cut, f_res, f_f, f_q;                /* smoothed CUTOFF / RESO and block-interpolated SVF coeffs */
    float gain_now;                              /* the gain applied, ramping to the level: no zipper, no click */
    /* KEYS: the keys and the lane play the machine (its play), its own sequencer rests */
    uint8_t keys;
    int8_t lane[LANE];                           /* semitones over the home note, NO_NOTE: none */
    uint8_t lane_gate[LANE];                     /* how many 1/16 each lasts */
    int8_t lane_note, skip;                      /* audio: the lane's note sounding; a step not to play this pass */
    uint8_t lane_left, live_held;                /* audio: 1/16s left of it; a key's note is down */
    const dv_machine_t *played;                  /* audio: the machine given the last note (a swap lets it go) */
} track_t;

static track_t tracks[DV_TRACKS + 2u];
static uint8_t last_track;
static uint32_t held_buttons, held_keys;
static uint32_t home_keys;                       /* keys pressed while HOME was held: ignored until let go */
/* the throws (FX SCL ENV LFO held): bit 0 delay, 1 reverb, 2 sweep, 3 roll; temporary, never in a preset */
static volatile uint8_t throws;
static float throw_d[DV_TRACKS], throw_r[DV_TRACKS], sweep_amt;
/* HOME + keys: the first six white keys choose the tracks, the first six black keys mute them */
static const uint8_t TRACK_KEY[6] = {0, 2, 4, 6, 7, 9}, MUTE_KEY[6] = {1, 3, 5, 8, 10, 13};
static uint8_t selected;
static int16_t bpm = 134;
static volatile uint8_t step16;
static float meter[DV_TRACKS], meter_out[2];
static float pump_env;             /* 1 on each beat, falling: the master's PUMP */

/* presets */
static uint8_t preset_open, preset_slot, preset_used;   /* preset_used: one bit per slot */
static uint8_t mixer_open;                       /* GLO: the tracks' levels on the knobs */
static uint8_t mixer_base;                       /* the MIXER: the track KNOB 1 sets (0: 1-4, 2: 3-6) */
static uint8_t focus_knob;                       /* the knob turned last: its gauge shows over the picture */
static float focus_left;                         /* seconds the gauge stays up */
static uint8_t nudged;                           /* ALGORITHM moved the clock offset: stored once stopped */
static const char *message;
static float message_left = 0.0f, message_age;     /* seconds; the text slides in, then fades */


#define playing dv_is_playing()
const dv_machine_t *dv_track_machine(unsigned track) { return track < DV_TRACKS ? tracks[track].machine : 0; }
int16_t *dv_track_filter(unsigned track, unsigned which, const dv_param_t **d)
{
    if (track >= DV_LIVE || which > 1u) return 0;
    *d = &MIX_PARAMS[F_CUTOFF + which];
    return &tracks[track].mix[F_CUTOFF + which];
}
/* the harmony: Swarm Engine walks its chords and the others may follow; nothing moves without it */
int dv_chord_shift(void)
{
    for (unsigned t = 0; t < DV_LIVE; t++)
        if (tracks[t].machine == &DV_SWARM_ENGINE) return (dv_swarm_chord() % 12 + 18) % 12 - 6;   /* the nearest move */
    return 0;
}

int dv_machine_page(const dv_machine_t *m)
{
    for (unsigned t = 0; t <= DV_TRACKS; t++)       /* the master too */
        if (tracks[t].machine == m) return tracks[t].page;
    return -1;
}
float dv_meter(unsigned track) { return meter[track % DV_TRACKS]; }
static float anim_meter[DV_TRACKS];
float dv_level_of(const void *machine)
{
    for (unsigned t = 0; t < DV_LIVE; t++)
        if (tracks[t].machine == machine) return tracks[t].mute ? 0.0f : anim_meter[t];
    return 0.0f;
}
float dv_meter_out(unsigned channel) { return meter_out[channel & 1u]; }


/* ----------------------------------------------------------------- presets --- */
/* "DV" version, tempo, then for each track and the master: machine id (0: none), parameter
 * count, mute, the three mix values and the parameters, 16-bit little-endian. A machine whose
 * parameter count differs from the stored one keeps its current values. */
#define PRESET_VERSION 4u                /* 4: seven mix values (FILTER); 3 had four, 2 three */
static uint8_t preset_data[DV_PRESET_BYTES];

/* ------------------------------------------------------------------- KEYS --- */
/* A key's note goes to the audio side through a small ring (the keys are read in the main loop, the
 * machines play in the audio interrupt): one writer each side, no lock. */
static struct { uint8_t track; int8_t semi; uint8_t on; } live_ev[16];
static volatile uint8_t live_w, live_r;
static volatile uint32_t steps_run;          /* 1/16s since power-on: a recorded note's length */
static volatile uint32_t song_step;          /* dv_song_step(): the step playing, from the song start */
static float idle_frac;                      /* stopped: where the walking position is in its 1/16 */
static uint8_t rec;                          /* REC (SEQ in KEYS): the keys write the selected track's lane */
static int8_t live_key = -1, rec_step = -1;  /* the key sounding (last pressed wins); the lane step it writes */
static uint8_t live_track;
static float rec_from;

static int has_keys(const track_t *t) { return t->keys && t->machine && t->machine->play; }
int dv_keys_on(const dv_machine_t *m)
{
    for (unsigned k = 0; k < DV_LIVE; k++)
        if (tracks[k].machine == m) return has_keys(&tracks[k]);
    return 0;
}
static void live_send(unsigned track, int semi, int on)
{
    uint8_t w = live_w;
    if ((uint8_t)(w - live_r) >= 16u) return;   /* full: sixteen notes inside one block; drop */
    live_ev[w & 15u].track = (uint8_t)track;
    live_ev[w & 15u].semi = (int8_t)semi;
    live_ev[w & 15u].on = (uint8_t)on;
    DV_BARRIER();
    live_w = (uint8_t)(w + 1u);
}
static void lane_clear(track_t *t)
{
    for (unsigned i = 0; i < LANE; i++) { t->lane[i] = NO_NOTE; t->lane_gate[i] = 1; }
    t->skip = -1;
}
/* REC: the note lands on the nearest 1/16; when that is the next one, the lane does not play it again
   on this pass (it is sounding already) */
static void rec_begin(int semi)
{
    if (!rec || !playing) return;
    track_t *t = &tracks[selected];
    float phase = dv_step_phase();
    unsigned s = step16 & (LANE - 1u);
    if (phase >= 0.5f) { s = (s + 1u) & (LANE - 1u); t->skip = (int8_t)s; }
    t->lane_gate[s] = 1;
    t->lane[s] = (int8_t)semi;
    rec_step = (int8_t)s;
    rec_from = (float)steps_run + phase;
}
static void rec_end(void)
{
    if (rec_step < 0) return;
    int g = (int)((float)steps_run + dv_step_phase() - rec_from + 0.5f);
    tracks[live_track].lane_gate[rec_step] = (uint8_t)(g < 1 ? 1 : g > (int)LANE ? (int)LANE : g);
    rec_step = -1;
}
static void live_release(void)
{
    if (live_key < 0) return;
    rec_end();
    live_send(live_track, 0, 0);
    live_key = -1;
}
static int top_key(uint32_t mask)
{
    for (int k = 26; k >= 0; k--)
        if (mask & (1u << k)) return k;
    return -1;
}
/* the keys in KEYS: the last pressed sounds; letting it go falls back to the highest still held */
static void keys_play(uint32_t held, uint32_t pressed)
{
    if (pressed) {
        rec_end();
        live_key = (int8_t)top_key(pressed);
        live_track = selected;
        live_send(live_track, live_key - KEY_G, 1);
        rec_begin(live_key - KEY_G);
    } else if (live_key >= 0 && !(held & (1u << live_key))) {
        rec_end();
        live_key = (int8_t)top_key(held);
        live_send(live_track, live_key >= 0 ? live_key - KEY_G : 0, live_key >= 0);
    }
}
/* audio: the notes of the keys, at the start of a block */
static void live_receive(void)
{
    while (live_r != live_w) {
        uint8_t r = live_r;
        DV_BARRIER();
        track_t *t = &tracks[live_ev[r & 15u].track];
        const dv_machine_t *m = t->machine;
        if (m && m->play) {
            m->play(live_ev[r & 15u].semi, live_ev[r & 15u].on);
            if (live_ev[r & 15u].on) t->played = m;
            t->live_held = live_ev[r & 15u].on;
            t->lane_left = 0;                    /* the lane's note is taken over (or let go) */
        }
        DV_BARRIER();
        live_r = (uint8_t)(r + 1u);
    }
}
/* audio, each 1/16: the lane plays its step, unless a key holds the voice */
static void lane_step(track_t *t)
{
    const dv_machine_t *m = t->machine;
    if (!t->keys || !m || !m->play) return;
    unsigned s = step16 & (LANE - 1u);
    if (t->lane_left && --t->lane_left == 0u && !t->live_held) m->play(t->lane_note, 0);
    if (t->skip == (int8_t)s) { t->skip = -1; return; }
    int n = t->lane[s];
    if (n == NO_NOTE || t->live_held) return;
    m->play(n, 1);
    t->played = m;
    t->lane_note = (int8_t)n;
    t->lane_left = t->lane_gate[s] ? t->lane_gate[s] : 1u;
}
static void lane_silence(track_t *t)
{
    const dv_machine_t *m = t->machine;
    if (t->lane_left && m && m->play && !t->live_held) m->play(t->lane_note, 0);
    t->lane_left = 0;
}

static unsigned put16(uint8_t *p, unsigned at, int v)
{
    p[at] = (uint8_t)(v & 0xFF);
    p[at + 1u] = (uint8_t)((v >> 8) & 0xFF);
    return at + 2u;
}
static int get16(const uint8_t *p, unsigned at) { return (int16_t)(p[at] | p[at + 1u] << 8); }

static unsigned preset_pack(uint8_t *p)
{
    unsigned at = 0;
    p[at++] = 'D'; p[at++] = 'V'; p[at++] = PRESET_VERSION; p[at++] = 0;
    at = put16(p, at, bpm);
    for (unsigned t = 0; t <= DV_TRACKS; t++) {
        const dv_machine_t *m = tracks[t].machine;
        if (at + 3u + 2u * NMIX + (m ? 2u * m->nparams : 0u) > DV_PRESET_BYTES) return 0;   /* never past the buffer */
        p[at++] = m ? m->id : 0;
        p[at++] = m ? m->nparams : 0;
        p[at++] = tracks[t].mute;
        for (unsigned i = 0; i < NMIX; i++) at = put16(p, at, *dv_mod_value(0, 0, &tracks[t].mix[i]));   /* (an LFO's target: its own value) */
        for (unsigned i = 0; m && i < m->nparams; i++) at = put16(p, at, dv_mod_saved(m, (int)i));
    }
    /* then KEYS and the lanes (presets without them load with the sequencers on, the lanes empty) */
    if (at + 2u + DV_LIVE * (1u + 2u * LANE) > DV_PRESET_BYTES) return at;
    p[at++] = 'K'; p[at++] = LANE;
    for (unsigned t = 0; t < DV_LIVE; t++) {
        p[at++] = tracks[t].keys;
        for (unsigned i = 0; i < LANE; i++) p[at++] = (uint8_t)tracks[t].lane[i];
        for (unsigned i = 0; i < LANE; i++) p[at++] = tracks[t].lane_gate[i];
    }
    return at;
}

static int preset_unpack(const uint8_t *p, unsigned size)
{
    unsigned at = 4;
    if (size < 6u || p[0] != 'D' || p[1] != 'V' || (p[2] != PRESET_VERSION && p[2] != 2u && p[2] != 3u)) return 0;
    unsigned nmix = p[2] == 2u ? 3u : p[2] == 3u ? 4u : NMIX;
    audio_lock();
    dv_mod_forget();                            /* what loads are the knobs' own values */
    bpm = (int16_t)get16(p, at); at += 2u;
    if (bpm < 60 || bpm > 200) bpm = 134;
    live_release();
    for (unsigned t = 0; t < DV_TRACKS; t++) { tracks[t].keys = 0; lane_clear(&tracks[t]); }
    for (unsigned t = 0; t <= DV_TRACKS && at + 3u + 2u * nmix <= size; t++) {
        if (t == DV_TRACKS) dv_mod_refresh_bounds();   /* Master LFO TARGET max must match newly loaded tracks */
        unsigned id = p[at++], count = p[at++];
        if (t < DV_TRACKS) {                    /* an id this build does not have: the track keeps its machine */
            const dv_machine_t *stored = 0;
            for (unsigned i = 0; i < NMACHINE; i++)
                if (MACHINES[i]->id == id) stored = MACHINES[i];
            if (stored || !id) {
                for (unsigned o = 0; stored && o < DV_TRACKS; o++)
                    if (o != t && tracks[o].machine == stored) tracks[o].machine = tracks[t].machine;
                tracks[t].machine = stored;
            }
        }
        const dv_machine_t *m = tracks[t].machine;
        tracks[t].mute = p[at++] & 1u;
        for (unsigned i = 0; i < NMIX; i++) tracks[t].mix[i] = MIX_PARAMS[i].def;
        tracks[t].mix[MIX_LEVEL] = 0;
        for (unsigned i = 0; i < nmix; i++, at += 2u) {
            int v = get16(p, at);
            tracks[t].mix[i] = (int16_t)(v < MIX_PARAMS[i].min ? MIX_PARAMS[i].min : v > MIX_PARAMS[i].max ? MIX_PARAMS[i].max : v);
        }
        if (at + 2u * count > size) { audio_unlock(); return 0; }
        if (m && count <= m->nparams && (count == m->nparams || m == &DV_MASTER)) {   /* the master grows at the end */
            for (unsigned i = 0; i < count; i++) {
                int v = get16(p, at + 2u * i);
                m->values[i] = (int16_t)(v < m->params[i].min ? m->params[i].min : v > m->params[i].max ? m->params[i].max : v);
            }
            for (unsigned i = count; i < m->nparams; i++) m->values[i] = m->params[i].def;   /* added since */
            m->update();
        }
        tracks[t].page = 0;
        at += 2u * count;
    }
    for (unsigned t = DV_LIVE; t < DV_TRACKS; t++) tracks[t].machine = 0;   /* six-track presets: 5 and 6 drop */
    if (at + 2u + DV_LIVE * (1u + 2u * LANE) <= size && p[at] == 'K' && p[at + 1u] == LANE) {
        at += 2u;
        for (unsigned t = 0; t < DV_LIVE; t++) {
            tracks[t].keys = p[at++] & 1u;
            for (unsigned i = 0; i < LANE; i++, at++) {
                int n = (int8_t)p[at];
                tracks[t].lane[i] = (int8_t)(n < -KEY_G || n > 26 - KEY_G ? NO_NOTE : n);
            }
            for (unsigned i = 0; i < LANE; i++, at++) tracks[t].lane_gate[i] = (uint8_t)(p[at] < 1u ? 1u : p[at] > LANE ? LANE : p[at]);
        }
    }
    dv_mod_refresh_bounds();
    audio_unlock();
    return 1;
}

static void say(const char *text) { message = text; message_left = 1.3f; message_age = 0.0f; }

static void preset_scan(void)
{
    preset_used = 0;
    for (unsigned s = 0; s < DV_PRESETS; s++)
        if (dv_store_read(s, preset_data, DV_PRESET_BYTES) >= 6u && preset_data[0] == 'D') preset_used |= (uint8_t)(1u << s);
}

/* -------------------------------------------------------------------- setup --- */
/* the switch-on sound: tempo, machines on their tracks, every parameter and the mix at their defaults
 * (not the system settings). From dv_init, and from PRESETS when an empty slot is loaded. */
static void switch_on(void)
{
    bpm = os ? 86 : 134;                        /* Breaks: half-time; the break plays at x2 (172) */
    static const dv_machine_t *const layouts[2][DV_TRACKS + 2u] = {
        {&DV_SISMO_BOX, &DV_BLEEPS, &DV_TEXTURA, &DV_SWARM_ENGINE, &DV_UMBRA, &DV_LIGA, &DV_MASTER, &DV_SYSTEM},
        {&DV_BREAKS, &DV_REESE, &DV_ATMOS, &DV_HOOVER, &DV_KEYS, &DV_FX, &DV_MASTER, &DV_SYSTEM}};
    /* level, delay send, reverb send (the MOD send starts at 0)*/
    static const int16_t mixes[2][DV_TRACKS + 2u][3] = {
        {{90, 0, 0}, {50, 0, 18}, {50, 0, 35}, {45, 8, 40}, {58, 10, 35}, {70, 6, 12}, {100, 0, 0}, {100, 0, 0}},
        {{85, 0, 10}, {75, 0, 0}, {50, 10, 50}, {45, 25, 20}, {45, 20, 35}, {50, 30, 40}, {100, 0, 0}, {100, 0, 0}}};
    const dv_machine_t *const *layout = layouts[os ? 1 : 0];
    const int16_t (*mix)[3] = mixes[os ? 1 : 0];
    audio_lock();
    dv_mod_forget();
    live_release();
    rec = 0;
    for (unsigned i = 0; i < NMACHINE; i++) MACHINES[i]->init();   /* also the ones no track has loaded */
    DV_MASTER.init();
    for (unsigned t = 0; t <= SYSTEM; t++) {
        tracks[t].machine = t >= DV_LIVE && t < DV_TRACKS ? 0 : layout[t];   /* tracks past DV_LIVE never play */
        tracks[t].page = 0;
        tracks[t].mute = 0;
        tracks[t].keys = 0;
        lane_clear(&tracks[t]);
        for (unsigned i = 0; i < NMIX; i++) tracks[t].mix[i] = i < 3u ? mix[t][i] : MIX_PARAMS[i].def;
    }
    dv_mod_refresh_bounds();
    audio_unlock();
}

void dv_init(void)
{
    dv_set_os(os);                              /* (MACHINES follow the OS chosen) */
    DV_SYSTEM.init();
    switch_on();
    selected = last_track = 0;
    dv_clock_reset();
    step16 = 15;
    preset_open = 0;
    preset_scan();
    /* power-on: preset 1, if it holds one (Diogo: always start from the first preset) */
    if (preset_used & 1u) {
        unsigned size = dv_store_read(0, preset_data, DV_PRESET_BYTES);
        if (size && preset_unpack(preset_data, size)) preset_slot = 0;
    }
}

static int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }

/* the pages of a selection: the machine's, then MIX on the six tracks */
static unsigned page_count(const track_t *t)
{
    return (t->machine ? t->machine->npages : 0u) + (t < &tracks[MASTER] ? 2u : 0u);
}
static int is_filter_page(const track_t *t) { return t < &tracks[MASTER] && t->page == (t->machine ? t->machine->npages : 0u); }
static int is_mix_page(const track_t *t) { return t < &tracks[MASTER] && t->page == (t->machine ? t->machine->npages : 0u) + 1u; }
static int is_track_page(const track_t *t) { return is_filter_page(t) || is_mix_page(t); }

/* where a machine sits in MACHINES, 0 for none, else index + 1 */
static unsigned machine_number(const dv_machine_t *m)
{
    for (unsigned i = 0; i < NMACHINE; i++)
        if (MACHINES[i] == m) return i + 1u;
    return 0;
}
/* the MACHINE menu (REC): the cursor moves only through the machines no other track holds (and EMPTY),
 * and the choice loads on REC or SEQ, so it never takes a machine away from another track. */
static int load_cursor = -1;                     /* machine number in the open list (0: EMPTY); -1: closed */
static uint8_t menu_open;
static float target_list_left;                   /* seconds the LFO TARGET list stays up after a turn */
static uint8_t load_track;
static int machine_free(unsigned number, const track_t *t)
{
    if (!number) return 1;
    for (unsigned k = 0; k < DV_LIVE; k++)
        if (&tracks[k] != t && tracks[k].machine == MACHINES[number - 1]) return 0;
    return 1;
}
static void load_list_turn(track_t *t, int direction)
{
    if (load_cursor < 0) { load_cursor = (int)machine_number(t->machine); load_track = (uint8_t)(t - tracks); }
    for (int n = load_cursor + (direction > 0 ? 1 : -1); n >= 0 && n <= (int)NMACHINE; n += direction > 0 ? 1 : -1)
        if (machine_free((unsigned)n, t)) { load_cursor = n; break; }
}
static void load_list_apply(void)
{
    if (load_cursor < 0) return;
    track_t *t = &tracks[load_track];
    const dv_machine_t *wanted = load_cursor ? MACHINES[load_cursor - 1] : 0;
    if (wanted != t->machine && machine_free((unsigned)load_cursor, t)) {
        audio_lock();
        if (load_track == selected) live_release();
        t->machine = wanted;
        t->page = 0;
        if (wanted && wanted->reset) wanted->reset();
        dv_mod_refresh_bounds();
        audio_unlock();
    }
    load_cursor = -1;
    menu_open = 0;
}

static void select(unsigned which)
{
    load_list_apply();
    if (which != selected) { live_release(); rec = 0; }      /* held note and REC do not follow to another track */
    if (selected == SYSTEM && which != SYSTEM) dv_system_save();
    if (which < DV_LIVE) last_track = (uint8_t)which;
    selected = (uint8_t)which;
}
/* the parameter under a knob: its definition and where its value lives; 0 if the knob is free */
static const dv_param_t *knob_param(track_t *t, unsigned kn, int16_t **value)
{
    if (is_mix_page(t)) {
        if (kn >= 4u) return 0;
        *value = &t->mix[kn];
        return &MIX_PARAMS[kn];
    }
    if (is_filter_page(t)) {
        if (kn >= 3u) return 0;
        *value = dv_mod_value(0, 0, &t->mix[F_TYPE + kn]);   /* CUTOFF and RESO may be an LFO's target */
        return &MIX_PARAMS[F_TYPE + kn];
    }
    if (!t->machine) return 0;
    int p = t->machine->layout[t->page][kn];
    if (p < 0) return 0;
    *value = dv_mod_value(t->machine, p, &t->machine->values[p]);   /* an LFO's target: its own value */
    return &t->machine->params[p];
}

void dv_buttons(uint32_t held)
{
    uint32_t pressed = held & ~held_buttons;
    held_buttons = held;
    if (pressed & (1u << DV_BTN_PLAY)) {
        audio_lock();
        dv_clock_toggle();
        audio_unlock();
    }
    if (menu_open) {                             /* the MACHINE menu has the panel until it closes */
        throws = 0;
        if (pressed & ((1u << DV_BTN_REC) | (1u << DV_BTN_SEQ))) load_list_apply();
        else if (pressed & (1u << DV_BTN_OCT_DN)) { load_cursor = -1; menu_open = 0; }
        return;
    }
    if (pressed & ((1u << DV_BTN_REC) | (1u << DV_BTN_SAVE) | (1u << DV_BTN_ARP))) mixer_open = 0;
    if (pressed & (1u << DV_BTN_GLO)) mixer_open = !mixer_open;
    if ((pressed & (1u << DV_BTN_REC)) && selected < MASTER && !preset_open) {
        load_list_apply();
        load_cursor = (int)machine_number(tracks[selected].machine);
        load_track = selected;
        menu_open = 1;
        throws = 0;
        return;
    }
    if (pressed & (1u << DV_BTN_SAVE)) {
        if (!preset_open) {
            preset_open = 1;
            preset_scan();
        } else {
            unsigned size = preset_pack(preset_data);
            if (size && dv_store_write(preset_slot, preset_data, size)) {
                preset_used |= (uint8_t)(1u << preset_slot);
                say("SAVED");
            } else {
                say("NOT SAVED");
            }
            preset_open = 0;
        }
    }
    if (preset_open) {
        throws = 0;
        if (pressed & (1u << DV_BTN_OCT_UP)) {
            unsigned size = dv_store_read(preset_slot, preset_data, DV_PRESET_BYTES);
            if (!(preset_used & (1u << preset_slot))) { switch_on(); say("SWITCH-ON"); }   /* an empty slot: the switch-on sound, to save */
            else say(size && preset_unpack(preset_data, size) ? "LOADED" : "EMPTY");
            preset_open = 0;
        }
        if (pressed & (1u << DV_BTN_OCT_DN)) preset_open = 0;
        return;
    }
    throws = (uint8_t)((held >> DV_BTN_FX) & 15u);   /* FX SCL ENV LFO: held, a throw (dv_render) */
    if (pressed & (1u << DV_BTN_ARP)) select(selected < MASTER ? MASTER : selected == MASTER ? SYSTEM : last_track);
    track_t *t = &tracks[selected];
    /* OCT- / OCT+ walk the tracks (Diogo: SELECT for the pages, the OCT keys for the tracks) */
    if ((pressed & (1u << DV_BTN_OCT_DN)) && selected > 0) select(selected == MASTER ? DV_LIVE - 1u : selected - 1u);
    if ((pressed & (1u << DV_BTN_OCT_UP)) && selected < SYSTEM) select(selected + 1u >= DV_LIVE && selected < MASTER ? MASTER : selected + 1u);
    t = &tracks[selected];
    if ((pressed & (1u << DV_BTN_SEQ)) && selected < DV_LIVE && has_keys(t)) {   /* KEYS: SEQ records */
        if (held & (1u << DV_BTN_HOME)) { lane_clear(t); say("LANE CLEARED"); }
        else { rec_end(); rec = !rec; say(rec ? "REC" : "REC OFF"); }
    } else if ((pressed & (1u << DV_BTN_SEQ)) && t->machine && t->machine->action) t->machine->action();
    if ((pressed & (1u << DV_BTN_EDIT)) && selected < DV_LIVE && t->machine) {
        if (!t->machine->play) say("NO KEYS");
        else {
            live_release();
            t->keys = !t->keys;
            if (!t->keys) rec = 0;
            live_send(selected, 0, 0);           /* whatever the voice held is let go */
            say(t->keys ? "KEYS" : "SEQUENCER");
        }
    }
}

void dv_keys(uint32_t held)
{
    uint32_t pressed = held & ~held_keys;
    held_keys = held;
    if (held_buttons & (1u << DV_BTN_HOME)) {     /* HOME + keys: the tracks */
        for (unsigned k = 0; k < 6u && k < DV_LIVE; k++) {
            if (pressed & (1u << TRACK_KEY[k])) select(k);
            if (pressed & (1u << MUTE_KEY[k])) tracks[k].mute = !tracks[k].mute;
        }
        home_keys |= pressed;
    }
    home_keys &= held;                           /* (a key let go is free again) */
    pressed &= ~home_keys;
    held &= ~home_keys;
    const dv_machine_t *m = tracks[selected].machine;
    static uint32_t played;                      /* the keys the machine has seen down */
    int released = played && !held;
    played = held;
    if (selected < DV_LIVE && has_keys(&tracks[selected]) && !menu_open && !preset_open) { keys_play(held, pressed); return; }
    if (live_key >= 0 && !held) live_release();
    if (!m || !m->key) return;
    for (int note = 26; note >= 0; note--)
        if (pressed & (1u << note)) { m->key(note); break; }
    if (released) m->key(-1);
}

void dv_encoder(unsigned id, int delta)
{
    track_t *t = &tracks[selected];
    if (!delta) return;
    if (menu_open) {
        if (id == DV_ENC_SELECT || (id >= DV_ENC_KNOB1 && id <= DV_ENC_KNOB4)) load_list_turn(&tracks[load_track], delta);
        return;
    }
    if (mixer_open && id == DV_ENC_SELECT && DV_LIVE > 4u) {   /* the MIXER: which four tracks the knobs set */
        mixer_base = delta > 0 ? (uint8_t)(DV_LIVE - 4u) : 0u;
        return;
    }
    if (mixer_open && id >= DV_ENC_KNOB1 && id <= DV_ENC_KNOB4) {   /* the MIXER: knob n, track base + n's level */
        int turn = delta * (delta > 2 || delta < -2 ? 3 : 1);
        int16_t *level = &tracks[mixer_base + id - DV_ENC_KNOB1].mix[MIX_LEVEL];
        *level = (int16_t)clampi(*level + turn, 0, 100);
        return;
    }
    if (id == DV_ENC_SELECT) {
        if (preset_open) preset_slot = (uint8_t)clampi((int)preset_slot + (delta > 0 ? 1 : -1), 0, (int)DV_PRESETS - 1);
        else {                                   /* the page: one detent, one page */
            load_list_apply();
            t->page = (uint8_t)clampi((int)t->page + (delta > 0 ? 1 : -1), 0, (int)page_count(t) - 1);
        }
    } else if (id == DV_ENC_ALGORITHM) {
        if (!dv_clock_is_external()) bpm = (int16_t)clampi(bpm + delta, 60, 200);
        else {                                   /* NUDGE: the grid later or earlier against the master */
            static char text[16];
            int v = dv_clock_nudge(delta > 0 ? 1 : -1), a = v < 0 ? -v : v, n = 0;
            const char *head = "NUDGE ";
            while (*head) text[n++] = *head++;
            text[n++] = v < 0 ? '-' : '+';
            if (a >= 10) text[n++] = (char)('0' + a / 10);
            text[n++] = (char)('0' + a % 10);
            text[n++] = ' '; text[n++] = 'M'; text[n++] = 'S'; text[n] = 0;
            say(text);
            nudged = 1;
        }
    } else if (id == DV_ENC_PRESETS) {
        if (selected < MASTER) t->mix[MIX_LEVEL] = (int16_t)clampi(t->mix[MIX_LEVEL] + delta, 0, 100);
    } else if (id >= DV_ENC_KNOB1 && id <= DV_ENC_KNOB4) {
        int16_t *value = 0;
        const dv_param_t *d = knob_param(t, id - DV_ENC_KNOB1, &value);
        if (!d) return;
        if (selected == MASTER && id == DV_ENC_KNOB4 && dv_fx_lfo_of_page(t->page) >= 0) target_list_left = 1.5f;
        int turn = delta * (delta > 2 || delta < -2 ? 3 : 1);   /* fast turns go further */
        int next = clampi(*value + turn, d->min, d->max);
        if (next != *value) {
            *value = (int16_t)next;
            if (!is_track_page(t)) {
                if (t->machine == &DV_MASTER) audio_lock();
                t->machine->update();
                if (t->machine == &DV_MASTER) audio_unlock();
                if (value != &t->machine->values[t->machine->layout[t->page][id - DV_ENC_KNOB1]]) dv_mod_force();
            } else if (is_filter_page(t) && value != &t->mix[F_TYPE + (id - DV_ENC_KNOB1)]) {
                dv_mod_force();
            }
        }
        focus_knob = (uint8_t)(id - DV_ENC_KNOB1);
        focus_left = 1.1f;
    }
}

/* -------------------------------------------------------------------- audio --- */
static void reset_machines(void)
{
    for (unsigned t = 0; t < DV_TRACKS; t++) {
        const dv_machine_t *m = tracks[t].machine;
        if (m && m->reset) m->reset();
    }
}

static void advance_step(void)
{
    step16 = (uint8_t)((step16 + 1u) & 15u);
    if ((step16 & 3u) == 0u) pump_env = 1.0f;
    steps_run++;
    song_step++;
    for (unsigned t = 0; t < DV_TRACKS; t++) {
        const dv_machine_t *m = tracks[t].machine;
        if (m && m->step) m->step(step16, dv_clock_step_len());
    }
    for (unsigned t = 0; t < DV_LIVE; t++) lane_step(&tracks[t]);
}

/* where the audio time goes, per track and the master, if the platform gave a clock */
static uint32_t (*ticker)(void);
static float block_ticks, part_load[DV_TRACKS + 1u];
static uint32_t part_ticks[DV_TRACKS + 1u];
void dv_set_ticker(uint32_t (*now)(void), uint32_t ticks_per_second)
{
    ticker = now;
    block_ticks = (float)ticks_per_second * (float)DV_BLOCK / (float)DV_FS;
}
uint32_t dv_song_step(void) { return song_step; }
float dv_song_cycle(unsigned steps)
{
    if (!steps) return 0.0f;
    float f = playing ? dv_step_phase() : idle_frac;
    return ((float)(song_step % steps) + f) / (float)steps;
}
int dv_part_load(unsigned part) { return ticker && part <= DV_TRACKS ? (int)(part_load[part] + 0.5f) : -1; }

/* ---- the roll (LFO held): the mix from the next 1/16 on is recorded and repeated; after a bar of it the
   slice halves to a 1/32. Each repeat is faded in and out over a millisecond, and the roll comes in and
   goes back to the live mix over a few: no clicks. It acts on the mix only (the USB stems stay dry). */
enum { ROLL_IDLE, ROLL_ARMED, ROLL_CAPTURE, ROLL_LOOP };
static int16_t *roll_buf;
static unsigned roll_cap;                        /* frames */
static uint8_t roll_state;
static unsigned roll_len, roll_at, roll_played;
static float roll_g;
void dv_roll_attach(void *mem, unsigned bytes)
{
    roll_buf = (int16_t *)mem;
    roll_cap = bytes / 4u;
    for (unsigned i = 0; i < roll_cap * 2u; i++) roll_buf[i] = 0;
}
static void roll(float *left, float *right, int boundary)
{
    int held = (throws & 8u) != 0;
    if (!roll_buf) return;
    if (held && roll_state == ROLL_IDLE) roll_state = ROLL_ARMED;
    if (!held && roll_state != ROLL_LOOP) roll_state = ROLL_IDLE;   /* let go before it looped: nothing */
    if (roll_state == ROLL_IDLE) return;
    unsigned i = 0;
    if (roll_state == ROLL_ARMED) {
        if (boundary < 0) return;
        unsigned len = (unsigned)dv_clock_step_len();
        if (len > roll_cap) len /= 2u;           /* slower than the memory holds: a 1/32 */
        if (len > roll_cap || len < 64u) { roll_state = ROLL_IDLE; return; }
        roll_len = len; roll_at = 0; roll_played = 0;
        roll_state = ROLL_CAPTURE;
        i = (unsigned)boundary;
    }
    const float fade = 1.0f / 44.0f, in = 1.0f / (0.004f * (float)DV_FS), out = 1.0f / (0.010f * (float)DV_FS);
    for (; i < DV_BLOCK; i++) {
        if (roll_state == ROLL_CAPTURE) {
            roll_buf[2u * roll_at] = (int16_t)(dv_clampf(left[i], -1.99f, 1.99f) * 16383.0f);
            roll_buf[2u * roll_at + 1u] = (int16_t)(dv_clampf(right[i], -1.99f, 1.99f) * 16383.0f);
            if (++roll_at >= roll_len) { roll_state = ROLL_LOOP; roll_at = 0; roll_g = 0.0f; }
            continue;
        }
        /* ROLL_LOOP */
        roll_g += held ? in : -out;
        if (roll_g > 1.0f) roll_g = 1.0f;
        if (roll_g <= 0.0f) { roll_g = 0.0f; roll_state = ROLL_IDLE; return; }
        float w = dv_clampf((float)roll_at * fade, 0.0f, 1.0f) * dv_clampf((float)(roll_len - roll_at) * fade, 0.0f, 1.0f);
        float l = (float)roll_buf[2u * roll_at] * (1.0f / 16383.0f) * w, r = (float)roll_buf[2u * roll_at + 1u] * (1.0f / 16383.0f) * w;
        left[i] += (l - left[i]) * roll_g;
        right[i] += (r - right[i]) * roll_g;
        if (++roll_at >= roll_len) {
            roll_at = 0;
            roll_played += roll_len;
            /* after a bar of repeats a 1/16 becomes a 1/32 (the first half of the slice) */
            if (roll_played >= 16u * (unsigned)dv_clock_step_len() && roll_len >= (unsigned)dv_clock_step_len() * 3u / 4u) {
                roll_len /= 2u; roll_played = 0;
            }
        }
    }
}

void dv_render(float stems[DV_TRACKS][DV_BLOCK], float *left, float *right)
{
    static float to_delay[DV_BLOCK], to_reverb[DV_BLOCK], to_mod[DV_BLOCK];
    unsigned done = 0;
    live_receive();
    for (unsigned t = 0; t < DV_LIVE; t++) {       /* a machine swapped away while it held a note lets it go */
        const dv_machine_t *played = tracks[t].played;
        if (played && played != tracks[t].machine) {
            if (played->play) played->play(0, 0);
            tracks[t].played = 0;
            tracks[t].live_held = 0;
            tracks[t].lane_left = 0;
        }
    }
    if (dv_clock_begin(bpm) & DV_CLOCK_RESTART) {
        step16 = 15;
        song_step = 0xFFFFFFFFu;                   /* the first step is 0 */
        reset_machines();
        for (unsigned t = 0; t < DV_LIVE; t++) lane_silence(&tracks[t]);
    }
    if (!playing) {
        for (unsigned t = 0; t < DV_LIVE; t++) lane_silence(&tracks[t]);
        idle_frac += (float)DV_BLOCK / dv_clock_step_len();
        while (idle_frac >= 1.0f) { idle_frac -= 1.0f; song_step++; }
    } else {
        idle_frac = 0.0f;
    }
    int boundary = -1;                           /* where in this block a 1/16 began (the roll starts there) */
    while (done < DV_BLOCK) {
        int step;
        unsigned n = dv_clock_chunk(DV_BLOCK - done, &step);
        if (step > 0 && boundary < 0) boundary = (int)done;
        while (step-- > 0) advance_step();
        for (unsigned t = 0; t < DV_TRACKS; t++) {
            /* a muted track is rendered all the same: whatever a machine moves sample by sample (an
               envelope, a gate, a chop) carries on, so it comes back exactly where it would be. Skipping
               it (as this did, to save time) froze that motion for as long as the mute lasted and the
               track came back late by as much */
            const dv_machine_t *m = tracks[t].machine;
            if (m && m->render) {
                uint32_t t0 = ticker ? ticker() : 0u;
                m->render(stems[t] + done, n);
                if (ticker) part_ticks[t] += ticker() - t0;
            } else {
                for (unsigned i = 0; i < n; i++) stems[t][done + i] = 0.0f;
            }
        }
        done += n;
    }
    for (unsigned i = 0; i < DV_BLOCK; i++) left[i] = to_delay[i] = to_reverb[i] = to_mod[i] = 0.0f;
    float duck = 1.0f - pump_env * dv_fx_pump();
    pump_env *= 0.9717f;                        /* per block: back up in about 230 ms */
    /* each track's filter: a state-variable filter run twice a sample (stable up high), coefficients interpolated */
    for (unsigned t = 0; t < DV_TRACKS; t++) {
        track_t *tr = &tracks[t];
        int type = tr->mix[F_TYPE];
        tr->f_cut += ((float)tr->mix[F_CUTOFF] - tr->f_cut) * 0.25f;               /* about 6 ms */
        tr->f_res += ((float)tr->mix[F_RESO] - tr->f_res) * 0.25f;
        if (type == F_OFF) {
            tr->f_low = tr->f_band = 0.0f;
            tr->f_cut = (float)tr->mix[F_CUTOFF];
            tr->f_res = (float)tr->mix[F_RESO];
            tr->f_f = 0.0f;
            continue;
        }
        float hz = 20.0f * dv_exp2(tr->f_cut * 0.0996f);                           /* 20 Hz .. 19.6 kHz */
        float f_tgt = dv_clampf(3.14159265f * hz / (float)DV_FS, 0.0005f, 0.85f);
        float q_tgt = 1.4f - tr->f_res * 0.0137f;                                  /* 1.4 soft .. 0.03 singing */
        if (tr->f_f <= 0.0f) { tr->f_f = f_tgt; tr->f_q = q_tgt; }
        float f = tr->f_f, df = (f_tgt - f) * (1.0f / (float)DV_BLOCK);
        float q = tr->f_q, dq = (q_tgt - q) * (1.0f / (float)DV_BLOCK);
        tr->f_f = f_tgt; tr->f_q = q_tgt;
        for (unsigned i = 0; i < DV_BLOCK; i++) {
            f += df; q += dq;
            float x = stems[t][i], high = 0.0f;
            for (int r = 0; r < 2; r++) {
                tr->f_low = dv_clampf(tr->f_low + f * tr->f_band, -4.0f, 4.0f);
                high = x - tr->f_low - q * tr->f_band;
                tr->f_band = dv_clampf(tr->f_band + f * high, -4.0f, 4.0f);
            }
            tr->f_low = dv_ftz(tr->f_low);
            tr->f_band = dv_ftz(tr->f_band);
            float y = type == F_LP ? tr->f_low : type == F_HP ? high : type == F_BP ? tr->f_band : x - q * tr->f_band;
            stems[t][i] = dv_softclip(y);
        }
    }
    for (unsigned t = 0; t < DV_TRACKS; t++) {
        float target = tracks[t].mute ? 0.0f : (float)tracks[t].mix[MIX_LEVEL] * 0.01f;
        target *= target;                                   /* a gentler taper */
        float gain = tracks[t].gain_now, gain_step = (target - gain) * (1.0f / (float)DV_BLOCK);
        tracks[t].gain_now = target;
        float delay = (float)tracks[t].mix[MIX_DELAY] * 0.01f, reverb = (float)tracks[t].mix[MIX_REVERB] * 0.01f;
        float mod = (float)tracks[t].mix[MIX_MOD] * 0.01f;
        /* FX / SCL held: this track (every one from MASTER or SYSTEM) all the way into the delay / reverb,
           in and out over about 15 ms; what was sent rings on */
        int mine = t < DV_LIVE && (selected == t || selected >= MASTER);
        float td = throw_d[t], tr = throw_r[t], ramp = (float)DV_BLOCK / (0.015f * (float)DV_FS);
        throw_d[t] = dv_clampf(td + ((throws & 1u) && mine ? ramp : -ramp), 0.0f, 1.0f);
        throw_r[t] = dv_clampf(tr + ((throws & 2u) && mine ? ramp : -ramp), 0.0f, 1.0f);
        /* (a reverb throw goes past the knob's top, to 2.5: the room swells over the rest of the mix) */
        float delay_step = (1.0f - delay) * (throw_d[t] - td) / (float)DV_BLOCK, reverb_step = (2.5f - reverb) * (throw_r[t] - tr) / (float)DV_BLOCK;
        delay += (1.0f - delay) * td;
        reverb += (2.5f - reverb) * tr;
        float peak = meter[t] * 0.985f;
        for (unsigned i = 0; i < DV_BLOCK; i++) {
            gain += gain_step;
            float x = stems[t][i] *= gain;         /* the track's own output: level and mute only */
            float mixed = tracks[t].machine == PUMP_EXEMPT ? x : x * duck;
            left[i] += mixed;
            delay += delay_step;
            reverb += reverb_step;
            to_delay[i] += mixed * delay;
            to_reverb[i] += mixed * reverb;
            to_mod[i] += mixed * mod;
            if (x < 0.0f) x = -x;
            if (x > peak) peak = x;
        }
        meter[t] = peak;
    }
    for (unsigned i = 0; i < DV_BLOCK; i++) right[i] = left[i];
    uint32_t f0 = ticker ? ticker() : 0u;
    /* ENV held: the sweep rises over a bar; let go, it falls back in a quarter second */
    sweep_amt = dv_clampf(sweep_amt + ((throws & 4u) ? (float)DV_BLOCK / (16.0f * dv_clock_step_len())
                                                      : -(float)DV_BLOCK / (0.25f * (float)DV_FS)), 0.0f, 1.0f);
    dv_fx_sweep(sweep_amt * sweep_amt);
    dv_fx_process(to_delay, to_reverb, to_mod, left, right, dv_clock_step_len());
    roll(left, right, boundary);
    if (ticker) {
        part_ticks[DV_TRACKS] += ticker() - f0;
        for (unsigned i = 0; i <= DV_TRACKS; i++) {             /* smoothed over about 30 blocks */
            part_load[i] += ((float)part_ticks[i] * 100.0f / block_ticks - part_load[i]) * 0.03f;
            part_ticks[i] = 0;
        }
    }
    for (unsigned c = 0; c < 2u; c++) {
        const float *out = c ? right : left;
        float peak = meter_out[c] * 0.985f;
        for (unsigned i = 0; i < DV_BLOCK; i++) {
            float x = out[i] < 0.0f ? -out[i] : out[i];
            if (x > peak) peak = x;
        }
        meter_out[c] = peak;
    }
}

uint32_t dv_led_buttons(void)
{
    int keys = selected < DV_LIVE && has_keys(&tracks[selected]);
    return (playing ? 1u << DV_BTN_PLAY : 0u) | (preset_open ? 1u << DV_BTN_SAVE : 0u)
         | (selected >= MASTER ? 1u << DV_BTN_ARP : 0u) | (uint32_t)throws << DV_BTN_FX
         | (keys ? 1u << DV_BTN_EDIT : 0u) | (keys && rec ? 1u << DV_BTN_SEQ : 0u) | (mixer_open ? 1u << DV_BTN_GLO : 0u);
}
uint32_t dv_led_keys(void)
{
    if (held_buttons & (1u << DV_BTN_HOME)) {     /* HOME: the six track keys, and the mute keys of the muted */
        uint32_t lit = 0;
        for (unsigned k = 0; k < 6u && k < DV_LIVE; k++) {
            if (k != selected || (steps_run & 2u)) lit |= 1u << TRACK_KEY[k];   /* the selected one blinks */
            if (tracks[k].mute) lit |= 1u << MUTE_KEY[k];
        }
        return lit;
    }
    const dv_machine_t *m = selected < MASTER && !menu_open && !preset_open ? tracks[selected].machine : 0;
    if (m && selected < DV_LIVE && has_keys(&tracks[selected])) {   /* KEYS: the key held, or the lane's note */
        const track_t *t = &tracks[selected];
        int k = live_key >= 0 ? live_key : t->lane_left ? t->lane_note + KEY_G : -1;
        return k >= 0 && k <= 26 ? 1u << k : 0u;
    }
    return m && m->leds ? m->leds() : 0u;
}

/* ------------------------------------------------------------------ screen --- */
static int8_t battery_bars = -1;                 /* from the platform; -1: not known, no battery drawn */
static uint8_t battery_powered;
void dv_set_battery(int bars, int powered)
{
    battery_bars = (int8_t)(bars < -1 ? -1 : bars > 3 ? 3 : bars);
    battery_powered = (uint8_t)(powered != 0);
}
/* the battery, 19 x 9 with its nub, right edge at x: three bars; on USB power full and lime; the last
   bar alone blinks */
static void draw_battery(uint16_t *fb, int x, int y)
{
    int bars = battery_powered ? 3 : battery_bars, low = !battery_powered && battery_bars <= 1;
    uint16_t ink = battery_powered ? DV_C_LIME : low ? DV_C_TEXT : DV_C_DIM;
    if (low && dv_sin(dv_ui_time() * 0.8f) < 0.0f) ink = DV_C_FAINT;
    dv_rframe(fb, x - 19, y, 17, 9, 2, ink, DV_C_BASE);
    dv_fill(fb, x - 2, y + 3, 2, 3, ink);
    for (int b = 0; b < bars; b++) dv_fill(fb, x - 17 + b * 5, y + 2, 4, 5, ink);
}

static const char *number(int v, char *buf)
{
    char tmp[8];
    int n = 0, neg = v < 0;
    unsigned u = (unsigned)(neg ? -v : v);
    do { tmp[n++] = (char)('0' + u % 10u); u /= 10u; } while (u);
    char *p = buf;
    if (neg) *p++ = '-';
    while (n) *p++ = tmp[--n];
    *p = 0;
    return buf;
}

/* horizontal holographic track blades across the top: 6 modules x 36 px (or 4 x 56 px) centred across 240 px */
#define TRACK_W ((234 - ((int)DV_LIVE - 1) * 3) / (int)DV_LIVE)
#define TRACK_PITCH (TRACK_W + 3)
#define TRACK_X0 (120 - ((int)DV_LIVE * TRACK_W + ((int)DV_LIVE - 1) * 3) / 2)

/* ---- UI animation: advanced once per frame by dv_ui_tick(), only read by dv_draw() ---- */
static uint32_t ui_now;
static float ui_dt, ui_time;
static float anim_pill_x = 5.0f;                 /* the selected track's laser blade, sliding horizontally */
static float anim_lamp[4];                       /* beat lamps: glow after each beat */
static uint8_t anim_last_beat = 0xFFu;
static float anim_peak[DV_TRACKS], anim_hold[DV_TRACKS];
static float anim_knob[4];                       /* knob positions 0..1, easing to the values */
static unsigned anim_knob_key = 0xFFFFu;         /* track and page they belong to: snap on change */

float dv_ui_dt(void) { return ui_dt; }
float dv_ui_time(void) { return ui_time; }
float dv_ease(float x, float target, float tau) { return x + (target - x) * (ui_dt / (tau + ui_dt)); }


static float knob_target(track_t *t, unsigned kn)
{
    int16_t *value = 0;
    const dv_param_t *d = knob_param(t, kn, &value);
    if (!d || d->max == d->min) return 0.0f;
    return (float)(*value - d->min) / (float)(d->max - d->min);
}

void dv_ui_tick(void)
{
    uint32_t now = dv_clock_now(), n = now - ui_now;
    ui_now = now;
    ui_dt = dv_clampf((float)n / (float)DV_FS, 0.0f, 0.25f);   /* the device draws ~10-30 frames a second: keep real time */
    ui_time += ui_dt;
    if (message_left > 0.0f) { message_left -= ui_dt; message_age += ui_dt; }
    if (target_list_left > 0.0f) target_list_left -= ui_dt;
    if (focus_left > 0.0f) focus_left -= ui_dt;
    if (nudged && !playing) { nudged = 0; dv_system_save(); }

    if (selected < DV_LIVE) anim_pill_x = dv_ease(anim_pill_x, (float)(TRACK_X0 + (int)selected * TRACK_PITCH), 0.03f);

    uint8_t beat = playing ? (uint8_t)(step16 >> 2) : 0xFFu;
    if (beat != anim_last_beat && beat < 4u) anim_lamp[beat] = 1.0f;
    anim_last_beat = beat;
    for (unsigned b = 0; b < 4u; b++) anim_lamp[b] = dv_ease(anim_lamp[b], 0.0f, 0.18f);

    for (unsigned k = 0; k < DV_TRACKS; k++) {
        float m = dv_clampf(meter[k] * 1.4f, 0.0f, 1.0f);
        anim_meter[k] = m > anim_meter[k] ? m : dv_ease(anim_meter[k], m, 0.12f);
        if (m >= anim_peak[k]) { anim_peak[k] = m; anim_hold[k] = 0.6f; }
        else if (anim_hold[k] > 0.0f) anim_hold[k] -= ui_dt;
        else anim_peak[k] = dv_ease(anim_peak[k], m, 0.25f);
    }

    track_t *t = &tracks[selected];
    unsigned key = selected * 64u + t->page + (preset_open ? 4096u : 0u);
    for (unsigned kn = 0; kn < 4u; kn++) {
        float target = knob_target(t, kn);
        anim_knob[kn] = key != anim_knob_key ? target : dv_ease(anim_knob[kn], target, 0.03f);
    }
    anim_knob_key = key;
}

/* the house frame (HUD): corner brackets only */
static void brackets(uint16_t *fb, int x, int y, int w, int h, int len, uint16_t c)
{
    dv_fill(fb, x, y, len, 1, c);              dv_fill(fb, x, y, 1, len, c);
    dv_fill(fb, x + w - len, y, len, 1, c);    dv_fill(fb, x + w - 1, y, 1, len, c);
    dv_fill(fb, x, y + h - 1, len, 1, c);      dv_fill(fb, x, y + h - len, 1, len, c);
    dv_fill(fb, x + w - len, y + h - 1, len, 1, c); dv_fill(fb, x + w - 1, y + h - len, 1, len, c);
}

/* the backdrop: the base and a faint dot field, as the power-on menu */
static void backdrop(uint16_t *fb, int y0, int y1)
{
    dv_fill(fb, 0, y0, (int)DV_LCD, y1 - y0, DV_C_BASE);
    for (int y = y0 + 6; y < y1; y += 12)
        for (int x = 6; x < (int)DV_LCD; x += 12) dv_fill(fb, x, y, 1, 1, DV_C_PANEL);
}

static void draw_presets(uint16_t *fb)
{
    char buf[4];
    backdrop(fb, 170, (int)DV_LCD);
    dv_text(fb, DV_FONT_SMALL, 8, 172, 0, "PRESETS", DV_C_LIME);
    dv_text(fb, DV_FONT_SMALL, 232, 172, 2, "SAVE STORE  OCT+ LOAD", DV_C_DIM);
    for (unsigned s = 0; s < DV_PRESETS; s++) {
        int x = 6 + (int)(s % 4u) * 58, y = 189 + (int)(s / 4u) * 26, used = (preset_used >> s) & 1u;
        if (s == preset_slot) { dv_rrect(fb, x, y, 54, 23, 11, DV_C_LIME); dv_glow(fb, (float)x + 27.0f, (float)y + 11.0f, 30.0f, DV_C_LIME, 0.35f); }
        else dv_rframe(fb, x, y, 54, 23, 11, used ? DV_C_FAINT : DV_C_LINE, DV_C_BASE);
        buf[0] = (char)('1' + s); buf[1] = 0;
        dv_text(fb, DV_FONT_SMALL, x + 22, y + 4, 1, buf, s == preset_slot ? DV_C_BASE : used ? DV_C_TEXT : DV_C_FAINT);
        if (used) dv_disc(fb, (float)x + 40.5f, (float)y + 11.5f, 3.0f, s == preset_slot ? DV_C_BASE : DV_C_LIME);
    }
}

/* text with extra room between the letters, centred on x */
static void spaced(uint16_t *fb, const dv_font_t *f, int x, int y, const char *s, int gap, uint16_t c)
{
    char one[2] = {0, 0};
    int w = 0, n = 0;
    for (const char *q = s; *q; q++, n++) { one[0] = *q; w += dv_text_width(f, one); }
    x -= (w + gap * (n - 1)) / 2;
    for (const char *q = s; *q; q++) { one[0] = *q; x += dv_text(fb, f, x, y, 0, one, c) + gap; }
}

/* the power-on menu, DRELVA OS (the platform draws it before dv_init; it reads only its arguments):
   a dot field, the chosen OS large inside a ring that empties as the 3 s run out, a dot riding the ring,
   the choices below. left: 0..1 of the time still to go; below 0: chosen, starting. */
void dv_boot_band(uint16_t *fb, int top, int rows, unsigned at, float left)
{
    dv_gfx_band(top, rows);
    if (at >= dv_os_count()) at = 0;
    const float cx = 120.0f, cy = 104.0f, r = 58.0f;
    dv_fill(fb, 0, 0, (int)DV_LCD, (int)DV_LCD, DV_C_BASE);
    for (int y = 6; y < (int)DV_LCD; y += 12)                    /* the field */
        for (int x = 6; x < (int)DV_LCD; x += 12) {
            float dx = (float)x - cx, dy = (float)y - cy, d2 = dx * dx + dy * dy;
            if (d2 > (r + 14.0f) * (r + 14.0f)) dv_fill(fb, x, y, 1, 1, DV_C_PANEL);
        }
    spaced(fb, DV_FONT_SMALL, 120, 10, "DRELVA OS", 4, DV_C_DIM);
    dv_fill(fb, 108, 29, 24, 2, DV_C_LIME);
    /* the ring: 48 ticks around it, a thin track, the time left in lime and the rider at its end */
    for (int i = 0; i < 48; i++) {
        float a = (float)i / 48.0f, s = dv_sin(a), c = dv_sin(a + 0.25f), l = (i % 4) ? 3.0f : 6.0f;
        for (float k = 0.0f; k < l; k += 1.0f)
            dv_disc(fb, cx + (r + 8.0f + k) * s, cy - (r + 8.0f + k) * c, 0.6f, i % 4 ? DV_C_LINE : DV_C_FAINT);
    }
    dv_arc(fb, cx, cy, r, 1.5f, 0.0f, 1.0f, DV_C_LINE);
    dv_arc(fb, cx, cy, r - 12.0f, 1.0f, 0.0f, 1.0f, DV_C_PANEL);
    float t = left < 0.0f ? 1.0f : dv_clampf(left, 0.0f, 1.0f);
    if (t > 0.003f) dv_arc(fb, cx, cy, r, 4.0f, 0.0f, t, DV_C_LIME);
    dv_disc(fb, cx + r * dv_sin(t), cy - r * dv_sin(t + 0.25f), 5.0f, DV_C_TEXT);
    int big = dv_text_width(DV_FONT_LARGE, OS_WORDS[at]) <= (int)(2.0f * r) - 30;   /* else it touches the ring */
    dv_text(fb, big ? DV_FONT_LARGE : DV_FONT_MEDIUM, 120, big ? 82 : 87, 1, OS_WORDS[at], DV_C_TEXT);
    spaced(fb, DV_FONT_SMALL, 120, 114, "OS", 6, DV_C_LIME);
    /* the choices */
    unsigned n = dv_os_count();
    int pill = 104, gap = 8, x0 = 120 - ((int)n * pill + ((int)n - 1) * gap) / 2;
    for (unsigned i = 0; i < n; i++) {
        int x = x0 + (int)i * (pill + gap);
        if (i == at) dv_rrect(fb, x, 182, pill, 22, 11, DV_C_LIME);
        else dv_rframe(fb, x, 182, pill, 22, 11, DV_C_LINE, DV_C_BASE);
        dv_text(fb, DV_FONT_SMALL, x + pill / 2, 186, 1, OS_NAMES[i], i == at ? DV_C_BASE : DV_C_DIM);
    }
    spaced(fb, DV_FONT_SMALL, 120, 218, left < 0.0f ? "STARTING" : "PLAY STARTS", 2, left < 0.0f ? DV_C_LIME : DV_C_FAINT);
    dv_gfx_band(0, (int)DV_LCD);
}

void dv_draw_band(uint16_t *fb, int top, int rows)
{
    dv_gfx_band(top, rows);
    dv_draw(fb);
    dv_gfx_band(0, (int)DV_LCD);
}

/* the MIXER (GLO), full-width over the stage and controls: six level stacks + peak meters */
static void draw_mixer(uint16_t *fb)
{
    char buf[12];
    backdrop(fb, 21, (int)DV_LCD);
    const int colw = 232 / (int)DV_LIVE, mid = colw / 2, top = colw < 42 ? 52 : 44, segs = colw < 42 ? 29 : 30, seg = 5;
    const int bar = colw > 42 ? 16 : 13, bx = mid - bar / 2 - 3, mx = bx + bar + 3;
    for (unsigned k = 0; k < DV_LIVE; k++) {
        const track_t *tr = &tracks[k];
        int x = 4 + (int)k * colw, mute = tr->mute || !tr->machine;
        int knob = (int)k - (int)mixer_base, on = knob >= 0 && knob < 4;
        uint16_t c = on ? DV_KNOB_C[knob] : DV_C_DIM;
        brackets(fb, x + 1, 22, colw - 2, 216, 6, k == selected ? DV_C_LIME : on ? c : DV_C_LINE);
        int ny = colw < 42 && (k & 1u) ? 37 : 25;                 /* narrow columns: names on two rows */
        dv_text(fb, DV_FONT_SMALL, x + mid, ny, 1, tr->machine ? tr->machine->short_name : "-", mute ? DV_C_FAINT : c);
        int lit = (tr->mix[MIX_LEVEL] * segs + 50) / 100;
        int level = (int)(anim_meter[k] * (float)segs + 0.5f), peak = (int)(anim_peak[k] * (float)segs + 0.5f);
        for (int g = 0; g < segs; g++) {
            int y = top + (segs - 1 - g) * seg;
            dv_fill(fb, x + bx, y, bar, seg - 1, g < lit ? (mute ? DV_C_FAINT : c) : DV_C_PANEL);
            dv_fill(fb, x + mx, y, 4, seg - 1, g < level && !mute ? DV_C_TEXT : g == peak - 1 && !mute ? c : DV_C_PANEL);
        }
        if (!mute && lit > 0 && on) dv_glow(fb, (float)(x + bx + bar / 2), (float)(top + (segs - lit) * seg), 14.0f, c, 0.5f);
        if (lit > 0) dv_fill(fb, x + bx - 3, top + (segs - lit) * seg - 2, bar + 6, 2, mute ? DV_C_DIM : DV_C_TEXT);   /* the cap */
        dv_text(fb, DV_FONT_MEDIUM, x + mid, 200, 1, tr->mute ? "M" : number(tr->mix[MIX_LEVEL], buf),
                tr->mute ? DV_C_K4 : !tr->machine ? DV_C_FAINT : on ? DV_C_TEXT : DV_C_DIM);
        if (on) { buf[0] = 'K'; buf[1] = (char)('1' + knob); buf[2] = 0; }
        else { buf[0] = (char)('1' + k); buf[1] = 0; }
        dv_text(fb, DV_FONT_SMALL, x + mid, 222, 1, buf, mute ? DV_C_LINE : on ? c : DV_C_LINE);
    }
}

/* futuristic Drelva monolith blade for a parameter (open width for wide choice text like PHRYG):
   floating glass plinth with top colour laser bar, crisp label, open central readout, and bottom
   segmented energy blade + glowing vertical needle */
static void compact_target(const char *src, char *dst)
{
    int i = 0;
    while (*src && i < 11) {
        if (src[0] == 'F' && src[1] == '.' && src[2] == 'C' && src[3] == 'U' && src[4] == 'T') {
            const char *c = "F.CUT";
            while (*c && i < 11) dst[i++] = *c++;
            break;
        }
        dst[i++] = *src++;
    }
    dst[i] = 0;
    while (i > 0 && dv_text_width(DV_FONT_SMALL, dst) > 53) dst[--i] = 0;
}

static void param_cell(uint16_t *fb, int x, unsigned kn, const dv_param_t *d, const int16_t *value, float pos, int is_lfo_target)
{
    char buf[24], short_t[16];
    uint16_t c = DV_KNOB_C[kn];
    const int cw = 57, cell_x = 2 + (int)kn * 59, cy = 182, ch = 56;
    const int bx = cell_x + 5, bw = cw - 10, by = 229;
    (void)x;
    dv_fill(fb, cell_x, cy, cw, ch, DV_RGB(0x09, 0x0C, 0x11));
    dv_fill(fb, cell_x, cy, cw, 1, d ? DV_RGB(0x1C, 0x25, 0x33) : DV_RGB(0x12, 0x17, 0x1E));
    dv_fill(fb, cell_x, cy + ch - 1, 5, 1, d ? DV_RGB(0x24, 0x30, 0x42) : DV_C_PANEL);
    dv_fill(fb, cell_x + cw - 5, cy + ch - 1, 5, 1, d ? DV_RGB(0x24, 0x30, 0x42) : DV_C_PANEL);
    if (!d) { dv_fill(fb, bx, by + 2, bw, 1, DV_RGB(0x14, 0x1A, 0x24)); return; }

    /* top accent beam */
    dv_fill(fb, cell_x + 8, cy, cw - 16, 2, c);
    dv_text(fb, DV_FONT_SMALL, cell_x + cw / 2, 186, 1, d->name, c);

    /* wide unobstructed telemetry readout (57 px clear across) */
    if (is_lfo_target) {
        if (!dv_mod_target_name(*value, buf)) { buf[0] = 'O'; buf[1] = 'F'; buf[2] = 'F'; buf[3] = 0; }
        compact_target(buf, short_t);
        dv_text(fb, DV_FONT_SMALL, cell_x + cw / 2, 207, 1, short_t, DV_C_TEXT);
    } else if (d->choices) {
        dv_text(fb, DV_FONT_SMALL, cell_x + cw / 2, 207, 1, d->choices[*value - d->min], DV_C_TEXT);
    } else {
        dv_text(fb, DV_FONT_MEDIUM, cell_x + cw / 2, 202, 1, number(*value, buf), DV_C_TEXT);
    }

    /* futuristic plasma energy track + laser crosshair needle */
    float zero = d->min < 0 ? (float)(0 - d->min) / (float)(d->max - d->min) : 0.0f;
    float lo = pos < zero ? pos : zero, hi = pos < zero ? zero : pos;
    dv_fill(fb, bx, by, bw, 5, DV_RGB(0x11, 0x17, 0x20));
    for (int i = 0; i < bw; i += 3) {
        float f = ((float)i + 1.0f) / (float)bw;
        dv_fill(fb, bx + i, by + 1, 2, 3, f >= lo && f <= hi ? c : DV_RGB(0x24, 0x2E, 0x3D));
    }
    if (d->min < 0) {
        int zx = bx + (int)(zero * (float)(bw - 1));
        dv_fill(fb, zx, by - 1, 1, 7, DV_C_LINE);
    }
    int nx = bx + (int)(pos * (float)(bw - 2) + 0.5f);
    dv_glow(fb, (float)nx + 1.0f, (float)by + 2.5f, 4.5f, c, 0.65f);
    dv_fill(fb, nx, by - 2, 2, 9, DV_C_TEXT);
}

/* target-lock telemetry HUD when turning a knob: centred cleanly over the widescreen stage */
static void draw_focus(uint16_t *fb, track_t *t)
{
    char buf[24];
    int16_t *value = 0;
    const dv_param_t *d = knob_param(t, focus_knob, &value);
    if (!d || d->max == d->min) return;
    int is_lfo_target = selected == MASTER && dv_fx_lfo_of_page(t->page) >= 0 && focus_knob == 3u;
    float a = dv_clampf(focus_left / 0.3f, 0.0f, 1.0f), pos = anim_knob[focus_knob];
    float zero = d->min < 0 ? (float)(0 - d->min) / (float)(d->max - d->min) : 0.0f;
    uint16_t c = dv_mix565(DV_C_BASE, DV_KNOB_C[focus_knob], a), ink = dv_mix565(DV_C_BASE, DV_C_TEXT, a);
    uint16_t ret = dv_mix565(DV_C_BASE, DV_C_LINE, a * 0.75f);
    const float cx = 120.0f, cy = 102.0f;
    dv_disc(fb, cx, cy, 51.0f, DV_C_BASE);
    dv_arc(fb, cx, cy, 51.0f, 1.0f, 0.0f, 1.0f, ret);
    dv_fill(fb, (int)cx, (int)cy - 56, 1, 5, c);
    dv_fill(fb, (int)cx, (int)cy + 52, 1, 5, c);
    dv_fill(fb, (int)cx - 56, (int)cy, 5, 1, c);
    dv_fill(fb, (int)cx + 52, (int)cy, 5, 1, c);
    dv_ticks(fb, cx, cy, 44.0f, 8.0f, 0.625f, 0.75f, 33, 0.52f, pos < zero ? pos : zero, pos < zero ? zero : pos, pos,
             c, ink, dv_mix565(DV_C_BASE, DV_C_LINE, a));
    float tip = 0.625f + 0.75f * pos;
    dv_glow(fb, cx + 44.0f * dv_sin(tip), cy - 44.0f * dv_sin(tip + 0.25f), 14.0f, DV_KNOB_C[focus_knob], 0.9f * a);
    if (is_lfo_target) {
        if (!dv_mod_target_name(*value, buf)) { buf[0] = 'O'; buf[1] = 'F'; buf[2] = 'F'; buf[3] = 0; }
        dv_text(fb, DV_FONT_SMALL, (int)cx, (int)cy - 8, 1, buf, ink);
    } else if (d->choices) {
        dv_text(fb, DV_FONT_MEDIUM, (int)cx, (int)cy - 12, 1, d->choices[*value - d->min], ink);
    } else {
        dv_text(fb, DV_FONT_LARGE, (int)cx, (int)cy - 16, 1, number(*value, buf), ink);
    }
    dv_text(fb, DV_FONT_SMALL, (int)cx, (int)cy + 16, 1, d->name, c);
}

static void draw_main(uint16_t *fb)
{
    char buf[12];
    track_t *t = &tracks[selected];
    const dv_machine_t *m = t->machine;
    backdrop(fb, 0, (int)DV_LCD);
    dv_fill(fb, 0, 0, (int)DV_LCD, 19, DV_RGB(0x09, 0x0D, 0x13));
    dv_fill(fb, 0, 19, (int)DV_LCD, 1, DV_RGB(0x18, 0x22, 0x30));

    /* top telemetry bar (y = 0..19): crisp neon blade + machine title + clock & battery */
    int ext_locked = dv_clock_is_external(), shown = ext_locked ? dv_clock_ext_bpm() : bpm;
    uint16_t badge_c = selected < DV_LIVE ? (tracks[selected].mute ? DV_C_K4 : DV_C_LIME) : (selected == MASTER ? DV_C_K2 : DV_C_TEXT);
    dv_fill(fb, 4, 3, 3, 13, badge_c);
    dv_glow(fb, 5.5f, 9.5f, 7.0f, badge_c, 0.45f);
    if (selected >= DV_LIVE) {
        buf[0] = selected == MASTER ? 'M' : 'S'; buf[1] = 0;
        dv_text(fb, DV_FONT_SMALL, 12, 2, 0, buf, badge_c);
    }
    int title_x = selected >= DV_LIVE ? 24 : 12;

    const char *shown_title = message_left > 0.0f ? message : (m ? m->name : "EMPTY");
    if (message_left > 0.0f) {
        float in = dv_clampf(message_age / 0.08f, 0.0f, 1.0f), out = dv_clampf(message_left / 0.2f, 0.0f, 1.0f);
        int slide = (int)((1.0f - in) * 12.0f);
        dv_text(fb, DV_FONT_MEDIUM, title_x + slide, -1, 0, message, dv_mix565(DV_C_BASE, DV_C_LIME, in < out ? in : out));
    } else {
        dv_text(fb, DV_FONT_MEDIUM, title_x, -1, 0, m ? m->name : "EMPTY", m ? DV_C_TEXT : DV_C_FAINT);
    }
    dv_text(fb, DV_FONT_MEDIUM, 236, -1, 2, number(shown, buf), ext_locked ? DV_C_LIME : DV_C_TEXT);
    int name_w = title_x + dv_text_width(DV_FONT_MEDIUM, shown_title), label_x = 236 - 44;
    if (battery_bars >= 0) {
        draw_battery(fb, 236 - 42, 5);
        label_x -= 24;
    }
    if (name_w < label_x - 36) {
        dv_text(fb, DV_FONT_SMALL, label_x, 2, 2, ext_locked ? "EXT" : "BPM", ext_locked ? DV_C_LIME : DV_C_FAINT);
        if (ext_locked && name_w < label_x - 48) {
            float p = dv_clock_ext_pulse();
            uint16_t pc = dv_mix565(DV_C_DEEP, DV_C_TEXT, p);
            if (p > 0.2f) dv_glow(fb, (float)(label_x - 31), 9.5f, 4.5f, DV_C_LIME, p * 0.6f);
            dv_disc(fb, (float)(label_x - 31), 9.5f, 2.0f, pc);
        }
    }

    /* open-air track channels (y = 21..33): floating track indices over razor level rails (zero boxes) */
    for (unsigned k = 0; k < DV_LIVE; k++) {
        int tx = TRACK_X0 + (int)k * TRACK_PITCH, cx_t = tx + TRACK_W / 2, mute = tracks[k].mute || !tracks[k].machine;
        buf[0] = (char)('1' + k); buf[1] = 0;
        dv_text(fb, DV_FONT_SMALL, cx_t, 20, 1, buf,
                tracks[k].mute ? DV_RGB(0x98, 0x60, 0x28) : !tracks[k].machine ? DV_RGB(0x36, 0x42, 0x52) : k == selected ? DV_C_TEXT : DV_C_DIM);
        if (has_keys(&tracks[k]))
            dv_fill(fb, cx_t + 8, 25, 2, 3, (rec && k == selected) ? DV_C_TEXT : DV_C_LIME);
        dv_fill(fb, tx + 2, 31, TRACK_W - 4, 2, DV_RGB(0x13, 0x1A, 0x24));
        if (tracks[k].mute) {
            dv_fill(fb, tx + 2, 31, TRACK_W - 4, 2, DV_RGB(0x98, 0x60, 0x28));
        } else if (!mute) {
            int mw = TRACK_W - 4, fill = (int)(anim_meter[k] * (float)mw + 0.5f);
            if (fill > 0) dv_fill(fb, tx + 2, 31, fill, 2, k == selected ? DV_C_LIME : DV_C_DEEP);
            int peak = (int)(anim_peak[k] * (float)mw + 0.5f);
            if (peak > 1 && peak < mw) dv_fill(fb, tx + 2 + peak, 30, 1, 3, DV_C_TEXT);
        }
    }
    if (selected < DV_LIVE) {
        int tx = (int)(anim_pill_x + 0.5f), k = selected;
        uint16_t edge_c = tracks[k].mute ? DV_C_K4 : DV_C_LIME;
        dv_glow(fb, (float)tx + (float)TRACK_W * 0.5f, 22.0f, 9.0f, edge_c, 0.35f);
        dv_fill(fb, tx + 4, 20, TRACK_W - 8, 1, edge_c);
    }

    /* razor-thin optical 16-step timeline across full width (y = 34..37) */
    {
        const float x0 = 5.0f, w = 230.0f;
        dv_fill(fb, 5, 35, 230, 1, DV_RGB(0x19, 0x22, 0x30));
        for (unsigned b = 0; b < 4u; b++) {
            int bx = 5 + (int)b * 230 / 4;
            dv_fill(fb, bx, 34, 1, 3, dv_mix565(DV_C_LINE, DV_C_TEXT, anim_lamp[b]));
        }
        if (playing) {
            float at = ((float)step16 + dv_step_phase()) / 16.0f, hx = x0 + at * w;
            float tail = hx - 30.0f < x0 ? x0 : hx - 30.0f;
            dv_fill(fb, (int)tail, 35, (int)(hx - tail), 1, DV_C_DEEP);
            dv_glow(fb, hx, 35.5f, 4.5f, DV_C_LIME, 0.85f);
            dv_disc(fb, hx, 35.5f, 1.8f, DV_C_TEXT);
        }
    }

    /* widescreen holographic viewport (y = 38..165, full 232 px width centred at cx = 120, cy = 101) */
    brackets(fb, 3, 38, 234, 127, 6, DV_RGB(0x20, 0x2C, 0x3C));
    if (m && m->visual) m->visual(fb, 4, 38, 232, 127, playing ? step16 : 16u);
    else dv_text(fb, DV_FONT_SMALL, 120, 95, 1, "NO MACHINE YET", DV_C_FAINT);

    if (preset_open) {
        draw_presets(fb);
        return;
    }
    if (mixer_open) {
        draw_mixer(fb);
        return;
    }
    if (focus_left > 0.0f && load_cursor < 0) draw_focus(fb, t);

    /* floating telemetry split bar (y = 166..179) */
    unsigned pages = page_count(t);
    dv_fill(fb, 0, 166, (int)DV_LCD, 14, DV_RGB(0x0A, 0x0E, 0x15));
    dv_fill(fb, 0, 166, (int)DV_LCD, 1, DV_RGB(0x18, 0x22, 0x30));
    dv_fill(fb, 0, 179, (int)DV_LCD, 1, DV_RGB(0x12, 0x19, 0x23));
    dv_fill(fb, 4, 169, 2, 8, DV_C_LIME);
    dv_text(fb, DV_FONT_SMALL, 9, 166, 0, is_mix_page(t) ? "MIX" : is_filter_page(t) ? "FILTER" : m->page_names[t->page], DV_C_LIME);
    int pitch = pages > 9 ? 7 : pages > 5 ? 9 : 11;
    for (unsigned p = 0; p < pages; p++) {
        int px = 120 - ((int)pages * pitch) / 2 + (int)p * pitch;
        if (p == t->page) {
            dv_glow(fb, (float)px + 3.0f, 173.0f, 6.0f, DV_C_LIME, 0.55f);
            dv_fill(fb, px - 1, 172, 7, 2, DV_C_LIME);
        } else {
            dv_fill(fb, px + 1, 172, 3, 2, DV_C_LINE);
        }
    }
    if (selected < MASTER) {
        if (m) {
            const char *kmode = has_keys(t) ? (rec ? "REC" : "KEYS")
                : (m == &DV_SISMO_BOX || m == &DV_PERC_BOX || m == &DV_SWARM_ENGINE || m == &DV_STAB_BOX || m == &DV_BREAKS) ? "STEP"
                : (m == &DV_BLEEPS || m == &DV_ELASTICO || m == &DV_MINI_ATLANTIS) ? "SEQ"
                : (m == &DV_PHRASE_BOX) ? "SHOT" : m->key ? "ROOT" : 0;
            if (kmode) dv_text(fb, DV_FONT_SMALL, 180, 166, 2, kmode,
                               has_keys(t) ? (rec ? DV_C_K4 : DV_C_LIME) : DV_C_DIM);
        }
        int lv = t->mix[MIX_LEVEL], bw = (lv * 22 + 50) / 100;
        dv_text(fb, DV_FONT_SMALL, 236, 166, 2, number(lv, buf), tracks[selected].mute ? DV_C_LINE : DV_C_TEXT);
        dv_fill(fb, 184, 172, 22, 2, DV_C_PANEL);
        if (bw > 0) dv_fill(fb, 184, 172, bw, 2, tracks[selected].mute ? DV_C_K4 : DV_C_LIME);
    }

    /* four futuristic monolith parameter blades matching physical KNOB 1..4 */
    int lfo_page = selected == MASTER && dv_fx_lfo_of_page(t->page) >= 0;
    for (unsigned kn = 0; kn < 4u; kn++) {
        int16_t *value = 0;
        const dv_param_t *d = knob_param(t, kn, &value);
        param_cell(fb, (int)kn * 60, kn, d, value, anim_knob[kn], lfo_page && kn == 3u && d != 0);
    }
}

/* the MACHINE menu (REC): every machine of this OS in a column, the choice framed in lime; one that
   another track holds is greyed, with that track's number, and the cursor passes over it */
static void draw_menu(uint16_t *fb)
{
    char buf[4];
    int rows = (int)NMACHINE + 1, row = rows > 14 ? 12 : 14, h = rows * row + 26, y0 = 120 - h / 2;
    dv_fill(fb, 24, y0, 192, h, DV_C_BASE);
    brackets(fb, 24, y0, 192, h, 10, DV_C_LIME);
    dv_text(fb, DV_FONT_SMALL, 120, y0 + 6, 1, "MACHINE", DV_C_LIME);
    for (int n = 0; n < rows; n++) {
        int y = y0 + 22 + n * row, mine = n == load_cursor, free = machine_free((unsigned)n, &tracks[load_track]);
        if (mine) { dv_glow(fb, 120.0f, (float)y + 7.0f, 70.0f, DV_C_LIME, 0.25f); dv_rrect(fb, 32, y, 176, 15, 7, DV_C_LIME); }
        dv_text(fb, DV_FONT_SMALL, 40, y, 0, n ? MACHINES[n - 1]->name : "EMPTY",
                mine ? DV_C_BASE : free ? DV_C_TEXT : DV_C_FAINT);
        if (!free)
            for (unsigned k = 0; k < DV_LIVE; k++)
                if (tracks[k].machine == MACHINES[n - 1]) {
                    buf[0] = 'T'; buf[1] = (char)('1' + k); buf[2] = 0;
                    dv_text(fb, DV_FONT_SMALL, 200, y, 2, buf, DV_C_FAINT);
                }
    }
}

/* the LFO TARGET list, while TARGET turns: the targets around the chosen one, the chosen one framed */
static void draw_target_list(uint16_t *fb)
{
    char name[24], title[16] = "LFO 1 TARGET";
    int lfo = dv_fx_lfo_of_page(tracks[MASTER].page), cur = 0;
    int16_t *value = 0;
    if (lfo < 0 || !knob_param(&tracks[MASTER], 3u, &value)) return;
    cur = *value;
    title[4] = (char)('1' + lfo);
    dv_fill(fb, 24, 24, 192, 146, DV_C_BASE);
    brackets(fb, 24, 24, 192, 146, 10, DV_KNOB_C[3]);
    dv_text(fb, DV_FONT_SMALL, 120, 30, 1, title, DV_KNOB_C[3]);
    for (int d = -3; d <= 3; d++) {
        int y = 48 + (d + 3) * 17;
        if (cur + d < 0 || !dv_mod_target_name(cur + d, name)) continue;
        if (!d) dv_rrect(fb, 32, y, 176, 15, 7, DV_KNOB_C[3]);
        dv_text(fb, DV_FONT_SMALL, 40, y, 0, name, !d ? DV_C_BASE : d == -1 || d == 1 ? DV_C_TEXT : DV_C_DIM);
    }
}

void dv_draw(uint16_t *fb)
{
    draw_main(fb);
    if (menu_open) draw_menu(fb);
    else if (target_list_left > 0.0f && selected == MASTER && !preset_open && !mixer_open) draw_target_list(fb);
}

#include "dv_remote.inc"                  /* the Drelva app: remote control over SysEx */
