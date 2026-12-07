/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The Drelva app: remote control over MIDI SysEx (docs/REMOTE.md). Included at the end of dv_core.c,
 * whose state it reads and changes the way the panel does.
 *
 * Frames: F0 7D 44 56 cmd args.. F7 (7D: the non-commercial ID; "DV"), apart from the updater's
 * F0 22 24 35 and Melodee's editor F0 7D 46 4C. The platform hands complete frames to dv_remote_in from
 * its main loop and sends what dv_remote_out holds: nothing here runs in the audio path. Values are 14 bit,
 * two 7-bit bytes LSB first, offset by 8192. Binary blocks (the state) are packed 7 bytes into 8 (a byte of
 * high bits first). Every request gets one reply with its own cmd; while an app watches (WATCH, renewed at
 * least every 3 s), the state is pushed when it changes (at most 8 a second) and the meters 15 times a
 * second. */
#define RM_PROTO 1u
enum { RM_HELLO = 1, RM_STATE, RM_MACHINE, RM_WATCH, RM_METERS, RM_PARAMS,
       RM_PARAM = 16, RM_MIX, RM_LOAD, RM_SELECT, RM_MUTE, RM_PLAY, RM_TEMPO, RM_PRESET, RM_ACTION };
static uint8_t rm_out[1600];
static unsigned rm_n;                            /* bytes waiting in rm_out (one whole frame), 0: none */
static uint8_t rm_state[DV_PRESET_BYTES + 16u], rm_last[DV_PRESET_BYTES + 16u];
static unsigned rm_state_n, rm_last_n;
static float rm_watch_left, rm_push_wait, rm_meter_wait;
static int rm_slow;                              /* the app is on Bluetooth: state at most once a second, meters 5 */

static void rm_begin(unsigned cmd)
{
    rm_out[0] = 0xF0; rm_out[1] = 0x7D; rm_out[2] = 0x44; rm_out[3] = 0x56; rm_out[4] = (uint8_t)cmd;
    rm_n = 5;
}
static void rm_byte(unsigned b) { if (rm_n < sizeof rm_out - 1u) rm_out[rm_n++] = (uint8_t)(b & 0x7Fu); }
static void rm_val(int v)
{
    v += 8192;
    if (v < 0) v = 0;
    if (v > 16383) v = 16383;
    rm_byte((unsigned)v);
    rm_byte((unsigned)v >> 7);
}
static void rm_text(const char *s)
{
    while (s && *s) rm_byte((unsigned)*s++);
    rm_byte(0);
}
static void rm_end(void)
{
    if (rm_n < sizeof rm_out) rm_out[rm_n++] = 0xF7;
    else rm_n = 0;
}
static int rm_get(const uint8_t *p, unsigned at) { return (int)(p[at] | p[at + 1u] << 7) - 8192; }

/* the whole state: eight bytes a preset does not hold (playing, the selected track and its page, the tempo
   source, the MIXER, the OS, the live tracks), then what a preset holds (preset_pack) */
static unsigned rm_pack_state(uint8_t *p)
{
    unsigned n = preset_pack(p + 8u);
    if (!n) return 0;
    p[0] = (uint8_t)dv_is_playing(); p[1] = selected; p[2] = tracks[selected].page;
    p[3] = (uint8_t)dv_clock_is_external(); p[4] = mixer_open; p[5] = mixer_base; p[6] = (uint8_t)os; p[7] = DV_LIVE;
    return n + 8u;
}
static void rm_put_block(const uint8_t *p, unsigned n)
{
    rm_val((int)n - 8192);                       /* its length, 0 .. 16383 */
    for (unsigned at = 0; at < n; at += 7u) {
        unsigned hi = 0, k = n - at < 7u ? n - at : 7u;
        for (unsigned i = 0; i < k; i++) hi |= (unsigned)(p[at + i] >> 7) << i;
        rm_byte(hi);
        for (unsigned i = 0; i < k; i++) rm_byte(p[at + i]);
    }
}
static void rm_send_state(void)
{
    rm_begin(RM_STATE);
    rm_put_block(rm_state, rm_state_n);
    rm_end();
    for (unsigned i = 0; i < rm_state_n; i++) rm_last[i] = rm_state[i];
    rm_last_n = rm_state_n;
}

/* a parameter: name, min, max, default, then its choices (none for a number, or for a list too long for
   a frame, such as the LFOs' TARGET: the app shows the number) */
static unsigned rm_param_size(const dv_param_t *d)
{
    unsigned n = 8u, nc = d->choices ? (unsigned)(d->max - d->min + 1) : 0u;
    for (const char *c = d->name; *c; c++) n++;
    if (nc > 64u) return n;
    for (unsigned i = 0; i < nc; i++) { n++; for (const char *c = d->choices[i]; c && *c; c++) n++; }
    return n;
}
static void rm_param_desc(const dv_param_t *d)
{
    rm_text(d->name);
    rm_val(d->min);
    rm_val(d->max);
    rm_val(d->def);
    unsigned nc = d->choices ? (unsigned)(d->max - d->min + 1) : 0u;
    if (nc > 64u) nc = 0;
    rm_byte(nc);
    for (unsigned c = 0; c < nc; c++) rm_text(d->choices[c]);
}
static const dv_machine_t *rm_which(unsigned which)
{
    return which == 127u ? &DV_MASTER : which >= 1u && which <= NMACHINE ? MACHINES[which - 1u] : 0;
}
/* a machine as the app draws it: 0 the tracks' FILTER and MIX pages, 1.. the machines, 127 the Master.
   id, name, short name, number of params, pages; each page its name and four params (127: none). The
   params come with PARAMS, as many as fit in a frame. */
static void rm_machine(unsigned which)
{
    rm_begin(RM_MACHINE);
    rm_byte(which);
    if (which == 0u) {
        rm_byte(0); rm_text("TRACK"); rm_text("TRACK");
        rm_byte(NMIX); rm_byte(2);
        rm_text("FILTER"); rm_byte(F_TYPE); rm_byte(F_CUTOFF); rm_byte(F_RESO); rm_byte(127);
        rm_text("MIX"); rm_byte(MIX_LEVEL); rm_byte(MIX_DELAY); rm_byte(MIX_REVERB); rm_byte(MIX_MOD);
        rm_end();
        return;
    }
    const dv_machine_t *m = rm_which(which);
    if (!m) { rm_byte(127); rm_end(); return; }
    rm_byte(m->id); rm_text(m->name); rm_text(m->short_name);
    rm_byte(m->nparams); rm_byte(m->npages);
    for (unsigned g = 0; g < m->npages; g++) {
        rm_text(m->page_names[g]);
        for (unsigned k = 0; k < 4u; k++) rm_byte(m->layout[g][k] < 0 ? 127u : (unsigned)m->layout[g][k]);
    }
    rm_end();
}
/* PARAMS which first: from param `first`, as many as fit; the reply says which, first and how many */
static void rm_params(unsigned which, unsigned first)
{
    const dv_param_t *list = which == 0u ? MIX_PARAMS : rm_which(which) ? rm_which(which)->params : 0;
    unsigned n = which == 0u ? NMIX : rm_which(which) ? rm_which(which)->nparams : 0u, count = 0, size = 16u;
    while (first + count < n && size + rm_param_size(&list[first + count]) < sizeof rm_out - 8u)
        size += rm_param_size(&list[first + count++]);
    rm_begin(RM_PARAMS);
    rm_byte(which); rm_byte(first); rm_byte(count);
    for (unsigned i = 0; i < count; i++) rm_param_desc(&list[first + i]);
    rm_end();
}

void dv_remote_in(const uint8_t *p, unsigned n)
{
    if (n < 4u || p[0] != 0x7D || p[1] != 0x44 || p[2] != 0x56) return;   /* not ours */
    for (unsigned i = 0; i < n; i++)
        if (p[i] & 0x80u) return;
    unsigned cmd = p[3], na = n - 4u;
    const uint8_t *a = p + 4;
    if (rm_watch_left > 0.0f) rm_watch_left = 3.0f;                  /* any message keeps a watch alive */
    if (cmd == RM_HELLO) {
        rm_begin(RM_HELLO);
        rm_byte(RM_PROTO); rm_byte(os); rm_byte(DV_LIVE); rm_byte(NMACHINE); rm_byte(DV_PRESETS); rm_byte(MASTER);
        rm_text(dv_os_name(os));
        rm_end();
        return;
    }
    if (cmd == RM_STATE) {
        rm_state_n = rm_pack_state(rm_state);
        rm_send_state();
        return;
    }
    if (cmd == RM_MACHINE && na >= 1u) {
        rm_machine(a[0]);
        return;
    }
    if (cmd == RM_PARAMS && na >= 2u) {
        rm_params(a[0], a[1]);
        return;
    }
    if (cmd == RM_WATCH && na >= 1u) {
        if (a[0] && rm_watch_left <= 0.0f) rm_last_n = 0;   /* a new watcher gets the state at once (keepalives do not) */
        rm_watch_left = a[0] ? 3.0f : 0.0f;
        rm_begin(RM_WATCH); rm_byte(a[0] ? 1u : 0u); rm_end();
        return;
    }
    int ok = 0;
    if (cmd == RM_PARAM && na >= 4u && a[0] <= MASTER) {             /* track (or MASTER), param, value */
        const dv_machine_t *m = tracks[a[0]].machine;
        if (m && a[1] < m->nparams) {
            const dv_param_t *d = &m->params[a[1]];
            int16_t *value = dv_mod_value(m, a[1], &m->values[a[1]]);   /* an LFO's target: its own value */
            *value = (int16_t)clampi(rm_get(a, 2), d->min, d->max);
            if (m == &DV_MASTER) audio_lock();
            m->update();
            if (m == &DV_MASTER) audio_unlock();
            if (value != &m->values[a[1]]) dv_mod_force();
            ok = 1;
        }
    } else if (cmd == RM_MIX && na >= 4u && a[0] < DV_LIVE && a[1] < NMIX) {
        int16_t *value = dv_mod_value(0, 0, &tracks[a[0]].mix[a[1]]);
        *value = (int16_t)clampi(rm_get(a, 2), MIX_PARAMS[a[1]].min, MIX_PARAMS[a[1]].max);
        if (value != &tracks[a[0]].mix[a[1]]) dv_mod_force();
        ok = 1;
    } else if (cmd == RM_LOAD && na >= 2u && a[0] < DV_LIVE && a[1] <= NMACHINE) {   /* track, machine (0: empty) */
        track_t *t = &tracks[a[0]];
        const dv_machine_t *wanted = a[1] ? MACHINES[a[1] - 1u] : 0;
        if (machine_free(a[1], t)) {                                    /* never takes one from another track */
            if (wanted != t->machine) {
                audio_lock();
                if (a[0] == selected) live_release();
                t->machine = wanted;
                t->page = 0;
                if (wanted && wanted->reset) wanted->reset();
                dv_mod_refresh_bounds();
                audio_unlock();
            }
            ok = 1;
        }
    } else if (cmd == RM_SELECT && na >= 2u && a[0] <= SYSTEM) {      /* track (or MASTER, SYSTEM), page */
        load_list_apply();
        select(a[0]);
        tracks[selected].page = (uint8_t)clampi(a[1], 0, (int)page_count(&tracks[selected]) - 1);
        ok = 1;
    } else if (cmd == RM_MUTE && na >= 2u && a[0] < DV_LIVE) {
        tracks[a[0]].mute = (uint8_t)(a[1] != 0);
        ok = 1;
    } else if (cmd == RM_PLAY && na >= 1u) {
        if ((a[0] != 0) != (dv_is_playing() != 0)) { audio_lock(); dv_clock_toggle(); audio_unlock(); }
        ok = 1;
    } else if (cmd == RM_TEMPO && na >= 2u) {
        ok = !dv_clock_is_external();
        if (ok) bpm = (int16_t)clampi(rm_get(a, 0), 60, 200);
    } else if (cmd == RM_PRESET && na >= 2u && a[1] < DV_PRESETS) {   /* 0 load, 1 save; slot */
        preset_slot = a[1];
        if (a[0]) {
            unsigned size = preset_pack(preset_data);
            ok = size && dv_store_write(preset_slot, preset_data, size);
            if (ok) preset_used |= (uint8_t)(1u << preset_slot);
            say(ok ? "SAVED" : "NOT SAVED");
        } else if (!(preset_used & (1u << preset_slot))) {
            switch_on();
            ok = 1;
            say("SWITCH-ON");
        } else {
            unsigned size = dv_store_read(preset_slot, preset_data, DV_PRESET_BYTES);
            ok = size && preset_unpack(preset_data, size);
            say(ok ? "LOADED" : "EMPTY");
        }
    } else if (cmd == RM_ACTION && na >= 1u && a[0] <= MASTER) {
        const dv_machine_t *m = tracks[a[0]].machine;
        if (m && m->action) { m->action(); ok = 1; }
    } else {
        return;                                  /* unknown: no reply */
    }
    rm_begin(cmd);
    rm_byte(ok ? 1u : 0u);
    rm_end();
    /* the change goes out with the next tick; on Bluetooth only what the app did not do itself (a knob it
       turned needs no echo, and a state is a kilobyte there) */
    if (!rm_slow || cmd == RM_LOAD || cmd == RM_PRESET || cmd == RM_SELECT || cmd == RM_PLAY) rm_push_wait = 0.0f;
}

unsigned dv_remote_out(const uint8_t **frame)
{
    *frame = rm_out;
    return rm_n;
}
void dv_remote_sent(void) { rm_n = 0; }
void dv_remote_slow(int on) { rm_slow = on != 0; }

void dv_remote_tick(float dt)
{
    if (rm_watch_left <= 0.0f) return;
    rm_watch_left -= dt;                         /* (time runs on while a frame waits to go out) */
    rm_push_wait -= dt;
    rm_meter_wait -= dt;
    if (rm_n) return;
    if (rm_push_wait <= 0.0f) {
        rm_push_wait = rm_slow ? 1.0f : 0.125f;
        rm_state_n = rm_pack_state(rm_state);
        int same = rm_state_n == rm_last_n;
        for (unsigned i = 0; same && i < rm_state_n; i++) same = rm_state[i] == rm_last[i];
        if (!same) { rm_send_state(); return; }
    }
    if (rm_meter_wait <= 0.0f) {
        rm_meter_wait = rm_slow ? 0.2f : 1.0f / 15.0f;
        rm_begin(RM_METERS);
        rm_byte(dv_is_playing() ? step16 : 127u);
        for (unsigned t = 0; t < DV_LIVE; t++) rm_byte((unsigned)(dv_clampf(meter[t] * 1.4f, 0.0f, 1.0f) * 127.0f));
        for (unsigned c = 0; c < 2u; c++) rm_byte((unsigned)(dv_clampf(meter_out[c], 0.0f, 1.0f) * 127.0f));
        rm_end();
    }
}

#ifndef DRELVA_APP
/* ------------------------------------------------------------------ mirror --- */
/* The app's mirror (DRELVAAPP runs this core silently beside the device to draw the device's screens):
   dv_remote_mirror() takes a STATE body as the device sends it (the bytes after the command) and makes
   this core match, changing only what differs so the machines' running state (envelopes, voices, the
   visuals' motion) carries on; dv_remote_mirror_step() keeps its 1/16 near the device's (from METERS).
   The firmware never calls them. */
static uint8_t mirror_buf[DV_PRESET_BYTES + 8u];

int dv_remote_mirror(const uint8_t *body, unsigned n)
{
    if (n < 2u) return 0;
    unsigned size = (unsigned)(rm_get(body, 0) + 8192), at = 2u, got = 0;
    if (size > sizeof mirror_buf) return 0;
    while (got < size && at < n) {                       /* rm_put_block: a byte of high bits, then 7 */
        unsigned hi = body[at++], k = size - got < 7u ? size - got : 7u;
        for (unsigned i = 0; i < k && at < n; i++) mirror_buf[got++] = (uint8_t)(body[at++] | ((hi >> i) & 1u) << 7);
    }
    const uint8_t *p = mirror_buf;
    if (got < size || size < 14u || p[8] != 'D' || p[9] != 'V' || p[10] != PRESET_VERSION) return 0;
    if (p[6] < dv_os_count() && p[6] != os) {            /* switch OS if the device runs BREAKS / VAVE */
        dv_set_os(p[6]);
        switch_on();
    }
    if ((p[0] != 0) != (dv_is_playing() != 0)) dv_clock_toggle();
    selected = p[1] <= SYSTEM ? p[1] : 0;
    mixer_open = p[4];
    mixer_base = p[5] <= DV_LIVE - 4u ? p[5] : 0;
    unsigned q = 14u;                                   /* after the 8 bytes, DV, version, 0, the tempo */
    int v = get16(p + 8u, 4u);
    if (v >= 60 && v <= 200) bpm = (int16_t)v;
    for (unsigned t = 0; t <= DV_TRACKS && q + 3u + 2u * NMIX <= size; t++) {
        if (t == DV_TRACKS) dv_mod_refresh_bounds();
        unsigned id = p[q++], count = p[q++];
        if (t < DV_TRACKS) {
            const dv_machine_t *want = 0;
            for (unsigned i = 0; i < NMACHINE; i++)
                if (MACHINES[i]->id == id) want = MACHINES[i];
            if (want != tracks[t].machine) {
                for (unsigned o = 0; want && o < DV_TRACKS; o++)
                    if (o != t && tracks[o].machine == want) tracks[o].machine = 0;
                tracks[t].machine = want;
                if (want && want->reset) want->reset();
            }
        }
        const dv_machine_t *m = tracks[t].machine;
        tracks[t].mute = p[q++] & 1u;
        for (unsigned i = 0; i < NMIX; i++, q += 2u) {
            int mv = get16(p, q);
            int16_t *slot = dv_mod_value(0, 0, &tracks[t].mix[i]);
            *slot = (int16_t)clampi(mv, MIX_PARAMS[i].min, MIX_PARAMS[i].max);
        }
        if (q + 2u * count > size) return 0;
        int changed = 0;
        for (unsigned i = 0; m && i < count && i < m->nparams; i++) {
            int16_t *value = dv_mod_value(m, (int)i, &m->values[i]);
            int want = clampi(get16(p, q + 2u * i), m->params[i].min, m->params[i].max);
            if (*value != (int16_t)want) { *value = (int16_t)want; changed = 1; }
        }
        if (changed) m->update();
        q += 2u * count;
    }
    if (p[1] <= SYSTEM) {
        int pc = (int)page_count(&tracks[p[1]]);
        tracks[p[1]].page = pc > 0 ? (uint8_t)clampi(p[2], 0, pc - 1) : 0;
    }
    if (q + 2u + DV_LIVE * (1u + 2u * LANE) <= size && p[q] == 'K' && p[q + 1u] == LANE) {
        q += 2u;
        for (unsigned t = 0; t < DV_LIVE; t++) {
            tracks[t].keys = p[q++] & 1u;
            for (unsigned i = 0; i < LANE; i++, q++) {
                int ln = (int8_t)p[q];
                tracks[t].lane[i] = (int8_t)(ln < -KEY_G || ln > 26 - KEY_G ? NO_NOTE : ln);
            }
            for (unsigned i = 0; i < LANE; i++, q++)
                tracks[t].lane_gate[i] = (uint8_t)(p[q] < 1u ? 1u : p[q] > LANE ? LANE : p[q]);
        }
    }
    dv_mod_refresh_bounds();
    return 1;
}

void dv_remote_mirror_step(unsigned s)
{
    if (s > 15u || !dv_is_playing()) return;
    unsigned d = (s - step16) & 15u;
    if (d >= 2u && d <= 14u) step16 = (uint8_t)s;        /* one either way is only the link's lag */
}
#endif
