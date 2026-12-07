/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* SYSTEM: the settings of the instrument itself, selected after MASTER (ARP twice). They are
 * not part of a preset; they are kept in their own storage slot and written when SYSTEM is
 * left. The clock settings act in the core. Bluetooth, the USB audio layout, MIDI clock out
 * and the panel lights are read by the platform through dv_setting(). */
#include "dv.h"
#include "dv_dsp.h"
#include "dv_gfx.h"
#include "dv_clock.h"

static const char *const SOURCES[2] = {"AUTO", "INT"};
static const char *const ON_OFF[2] = {"OFF", "ON"};
static const char *const USB_MODES[2] = {"STEREO", "TRACKS"};
static const char *const BITS[2] = {"16", "24"};
static const dv_param_t PARAMS[DV_SET_COUNT] = {
    {"SOURCE", 0, 1, 0, SOURCES}, {"OFFSET", -40, 40, 0, 0}, {"SEND", 0, 1, 0, ON_OFF},
    {"BT MIDI", 0, 1, 0, ON_OFF}, {"USB OUT", 0, 1, 1, USB_MODES}, {"BITS", 0, 1, 1, BITS},
    {"BRIGHT", 10, 100, 100, 0},  {"KEY LED", 0, 1, 1, ON_OFF},
};
static const int8_t LAYOUT[3][4] = {
    {DV_SET_CLOCK_SOURCE, DV_SET_CLOCK_OFFSET, DV_SET_CLOCK_SEND, -1},
    {DV_SET_BLUETOOTH, DV_SET_USB_AUDIO, -1, -1},
    {DV_SET_KEY_LEDS, -1, -1, -1}};
static const char *const PAGES[3] = {"CLOCK", "LINK", "PANEL"};
static int16_t values[DV_SET_COUNT];
static uint8_t changed;

int dv_setting(unsigned which) { return which < DV_SET_COUNT ? values[which] : 0; }

static void update(void) { changed = 1; }

/* ALGORITHM while an outside clock is followed: the clock OFFSET a millisecond a detent (stored with the
   settings when the transport stops: a flash write never lands while playing) */
int dv_clock_nudge(int delta)
{
    int v = values[DV_SET_CLOCK_OFFSET] + delta;
    v = v < PARAMS[DV_SET_CLOCK_OFFSET].min ? PARAMS[DV_SET_CLOCK_OFFSET].min
      : v > PARAMS[DV_SET_CLOCK_OFFSET].max ? PARAMS[DV_SET_CLOCK_OFFSET].max : v;
    if (v != values[DV_SET_CLOCK_OFFSET]) { values[DV_SET_CLOCK_OFFSET] = (int16_t)v; changed = 1; }
    return v;
}

void dv_system_save(void)
{
    uint8_t data[4 + 2 * DV_SET_COUNT] = {'D', 'S', 1, DV_SET_COUNT};
    if (!changed) return;
    for (unsigned i = 0; i < DV_SET_COUNT; i++) {
        data[4 + 2 * i] = (uint8_t)(values[i] & 0xFF);
        data[5 + 2 * i] = (uint8_t)((values[i] >> 8) & 0xFF);
    }
    if (dv_store_write(DV_PRESETS, data, sizeof data)) changed = 0;
}

static void init(void)
{
    uint8_t data[4 + 2 * DV_SET_COUNT];
    for (unsigned i = 0; i < DV_SET_COUNT; i++) values[i] = PARAMS[i].def;
    if (dv_store_read(DV_PRESETS, data, sizeof data) == sizeof data && data[0] == 'D' && data[1] == 'S' && data[2] == 1)
        for (unsigned i = 0; i < DV_SET_COUNT; i++) {
            int value = (int16_t)(data[4 + 2 * i] | data[5 + 2 * i] << 8);
            values[i] = (int16_t)(value < PARAMS[i].min ? PARAMS[i].min : value > PARAMS[i].max ? PARAMS[i].max : value);
        }
    changed = 0;
}

static int load_cpu = -1;
static unsigned load_late;
void dv_set_load(int cpu_percent, unsigned late) { load_cpu = cpu_percent; load_late = late; }
static int load_peak = -1;
void dv_set_load_peak(int cpu_percent) { load_peak = cpu_percent; }
static const char *clock_input;
void dv_set_clock_input(const char *name) { clock_input = name; }
static const char *bt_status;
static int bt_connected;
void dv_set_bluetooth(const char *status, int connected) { bt_status = status; bt_connected = connected; }

static char *put(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *put_number(char *p, unsigned n)
{
    char t[10];
    int k = 0;
    do { t[k++] = (char)('0' + n % 10u); n /= 10u; } while (n && k < 10);
    while (k) *p++ = t[--k];
    return p;
}

/* the picture: the four states, a lamp each (lit: on, following, measured clean), and under them the
   clock's pulse, a line that beats with the tempo it runs at (or follows) */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    static const char *const names[4] = {"CLOCK", "USB", "BLUETOOTH", "AUDIO"};
    const char *state[4];
    char load[40], *p = load;
    if (load_cpu < 0) p = put(p, "NOT MEASURED");
    else {
        p = put_number(p, (unsigned)load_cpu);
        if (load_peak >= 0) { p = put(p, "/"); p = put_number(p, (unsigned)load_peak); }
        p = put(p, "%  LATE "); p = put_number(p, load_late > 9999u ? 9999u : load_late);
    }
    /* every other 2 s: where the time goes, the live tracks and the master (FX), in percent */
    if (dv_part_load(0) >= 0 && ((int)(dv_ui_time() * 0.5f) & 1)) {
        p = load;
        for (unsigned i = 0; i <= DV_LIVE; i++) {      /* the live tracks, then FX */
            unsigned part = i < DV_LIVE ? i : DV_TRACKS;
            p = put(p, i < DV_LIVE ? "" : "FX"); p = put_number(p, (unsigned)dv_part_load(part));
            if (i < DV_LIVE) p = put(p, " ");
        }
    }
    *p = 0;
    state[3] = load;
    /* following: where from, the tempo to a tenth and how unevenly the ticks come ("BT 134.0 +-3MS") */
    char clock[40], *q = clock;
    if (dv_clock_is_external()) {
        int t = dv_clock_ext_tenths();
        unsigned jit = (unsigned)(dv_clock_jitter_ms() + 0.5f), gaps = dv_clock_gaps();
        q = put(q, clock_input ? clock_input : "EXT"); q = put(q, " ");
        q = put_number(q, (unsigned)(t / 10)); q = put(q, "."); q = put_number(q, (unsigned)(t % 10));
        q = put(q, " +-"); q = put_number(q, jit > 99u ? 99u : jit);
        q = put(q, "M G"); q = put_number(q, gaps > 999u ? 999u : gaps);
    }
    *q = 0;
    state[0] = values[DV_SET_CLOCK_SOURCE] ? "INTERNAL" : dv_clock_is_external() ? clock : "INT, LISTENING";
    state[1] = !values[DV_SET_USB_AUDIO] ? "STEREO MIX" : "TRACKS 1-4";   /* Melodee's descriptor: 2 or 4 inputs */
    state[2] = bt_status ? bt_status : values[DV_SET_BLUETOOTH] ? "MIDI ON" : "OFF";
    for (int i = 0; i < 4; i++) {
        int lit = i == 0 ? dv_clock_is_external() : i == 1 ? values[DV_SET_USB_AUDIO] : i == 2 ? (bt_status ? bt_connected : values[DV_SET_BLUETOOTH])
                : load_cpu >= 0 && load_late == 0u;
        uint16_t ink = i == 3 && load_cpu >= 80 ? DV_C_LIME : DV_C_TEXT;
        float ly = (float)(y + 9 + i * 20);
        if (lit) dv_glow(fb, (float)x + 5.0f, ly, 8.0f, DV_C_LIME, i == 0 ? 0.45f + 0.55f * dv_clock_ext_pulse() : 0.8f);
        dv_disc(fb, (float)x + 5.0f, ly, 3.0f, lit ? (i == 0 ? dv_mix565(DV_C_DEEP, DV_C_TEXT, dv_clock_ext_pulse()) : DV_C_LIME) : DV_C_LINE);
        dv_text(fb, DV_FONT_SMALL, x + 16, y + 2 + i * 20, 0, names[i], DV_C_DIM);
        dv_text(fb, DV_FONT_SMALL, x + w, y + 2 + i * 20, 2, state[i], ink);
    }
    /* the pulse: a line across with a heartbeat on each beat of the bar; the part of the bar played lit */
    float pos = s16 < 16u ? ((float)s16 + dv_step_phase()) / 16.0f : -1.0f, base = (float)(y + h - 22), lx = (float)x, ly = base;
    float ext_p = dv_clock_ext_pulse();
    for (int i = 1; i <= 64; i++) {
        float u = (float)i / 64.0f, b = u * 4.0f - (float)(int)(u * 4.0f);
        float py = base - (b < 0.1f ? dv_sin(b * 5.0f) * 16.0f : 0.0f);
        float px = (float)x + u * (float)w;
        int on = pos >= 0.0f && u <= pos;
        uint16_t lc = on ? DV_C_LIME : ext_p > 0.05f ? dv_mix565(DV_C_LINE, DV_C_DEEP, ext_p) : DV_C_LINE;
        dv_line_glow(fb, lx, ly, px, py, 1.5f, lc, on ? 0.9f : 0.5f + 0.3f * ext_p);
        lx = px; ly = py;
    }
    if (pos >= 0.0f) dv_glow(fb, (float)x + pos * (float)w, base, 10.0f, DV_C_TEXT, 0.8f);
}

const dv_machine_t DV_SYSTEM = {
    "SYSTEM", "SYSTEM", 101, DV_SET_COUNT, 3, PARAMS, PAGES, LAYOUT, values, init, update, 0, 0, 0, 0, 0, visual, 0, 0,
};
