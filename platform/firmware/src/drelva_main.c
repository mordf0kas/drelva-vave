/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio
 * After Melodee's main.c (Kerem Kilic, Leo Kuroshita): boot, guards, TIMER5 and the update entries
 * are kept as Melodee has them; the main loop drives the Drelva core. */
extern uint32_t _data_start[], _data_end[], _data_load[], _bss_start[], _bss_end[];
extern uint32_t _dsp_start[], _dsp_end[], _dsp_load[], _dt_start[], _dt_end[], _dt_load[];
extern uint32_t _audio_start[], _audio_end[], _audio_load[];
extern uint8_t _cpu1_ustack_top[], _app_xip_end[];
#include "boot_lzma.h"
extern uint32_t _pool_start[], _pool_end[], _rt_start[], _rt_end[], _rt_load[];
extern uint32_t _ustack_top[];

/* ---- memory the core gets from the platform (in the SRAM pool, zeroed at boot) ---- */
/* The master effects' lines (dv_fx_mem_size(), about 196 KB) live in the resource arena at the top of
   the pool (app.ld), Melodee's engine working memory. Drelva has no other use for it once the boot
   images are unpacked (fm1_cstart borrows it for the decoder's tables, before fm1_main). */
static void drelva_fx_memory(void)
{
    uintptr_t at = ((uintptr_t)_resource_start + 3u) & ~(uintptr_t)3u;
    if ((uintptr_t)_resource_end > at && (uintptr_t)_resource_end - at >= dv_fx_mem_size())
        dv_fx_attach((void *)at);                /* else the master passes the dry mix */
    /* the roll (LFO held) records a slice of the mix into the low SRAM tail after the DSP tables (app.ld:
       _resource_low_start .. 0x01C07F00, about 29 KB): Melodee's resource banks, which Drelva does not use */
    /* MOD's two lines (16 KB) in the RAM tail after .bss (app.ld: _resource_data_start .. the end of RAM,
       about 28 KB, Melodee's resource bank too, unused here): the arena above has no room left for them */
    {
        extern uint8_t _resource_data_start[], _resource_data_end[];
        uintptr_t lo = ((uintptr_t)_resource_data_start + 3u) & ~(uintptr_t)3u, hi = (uintptr_t)_resource_data_end;
        if (hi > lo && hi - lo >= dv_fx_mod_mem_size()) dv_fx_attach_mod((void *)lo);
    }
    {
        extern uint8_t _resource_low_start[], _resource_low_end[];
        uintptr_t lo = ((uintptr_t)_resource_low_start + 3u) & ~(uintptr_t)3u, hi = (uintptr_t)_resource_low_end;
        if (hi > lo + 1024u) dv_roll_attach((void *)lo, (unsigned)(hi - lo));
    }
}
#define BAND_ROWS 40u
static uint16_t drelva_band[2][BAND_ROWS * 240u] __attribute__((section(".pool"), aligned(4)));

/* ---- preset storage: slots 0..7 the presets, 8 the system settings ---- */
/* each OS keeps its presets and settings apart: they never overwrite each other's */
static uint32_t drelva_obj(unsigned slot)
{
    static const uint8_t eco[9] = {OBJ_P5BANK0, OBJ_P5BANK0 + 1, OBJ_P5BANK0 + 2, OBJ_P5BANK0 + 3, OBJ_P5BANK0 + 4,
                                   OBJ_NATIVEFM0, OBJ_NATIVEFM0 + 1, OBJ_UPRESET_EXT0, OBJ_UPRESET_EXT0 + 1};
    if (dv_os() == 1u) return eco[slot < 9u ? slot : 8u];
    return slot < 8u ? OBJ_CZBANK0 + slot : OBJ_UPRESET0;
}
#define DRELVA_OS_OBJ OBJ_UPFM6_EXT               /* which OS starts: the one chosen last */
unsigned dv_store_read(unsigned slot, uint8_t *data, unsigned size)
{
    int n;
    if (!flash_ok || slot >= DV_STORE_SLOTS || !st_exists(drelva_obj(slot))) return 0;
    n = st_load(drelva_obj(slot), data, size);
    return n > 0 ? (unsigned)n : 0u;
}
int dv_store_write(unsigned slot, const uint8_t *data, unsigned size)
{
    if (!flash_ok || slot >= DV_STORE_SLOTS) return 0;
    return st_save(drelva_obj(slot), data, size) == 0;
}

/* ---- TIMER5, 10 kHz: input scan, milliseconds, USB and TRS service (as Melodee) ---- */
void fm1_timer5_irq(void)
{
    static uint32_t sub, owed;
    uint32_t t0 = fm1_ticks(), usb_due = sub % 5u == 0u;
    fm1_timer5_ack();
    fm1_input_tick();
    {
        static uint32_t last, acc;
        acc += t0 - last;
        last = t0;
        while (acc >= 1000u * FM1_TICKS_PER_US) {
            acc -= 1000u * FM1_TICKS_PER_US;
            fm1_ms++;
        }
    }
    if (usb_due)
        owed |= 1u;
#if MELODEE_UART
    if (sub % 5u == 2u)
        owed |= 2u;
#endif
    if (++sub == 10u)
        sub = 0;
#if MELODEE_USB_AUDIO
    {
        static uint32_t last_ua;
        uint32_t gap = t0 - last_ua;
        if (!last_ua || gap >= 250u * FM1_TICKS_PER_US) {
            last_ua = t0;
            ua_service();
        }
    }
#endif
#if MELODEE_UART
    if (owed & 2u) {
        uart_midi_poll();
        owed &= ~2u;
    }
#endif
#if MELODEE_BLE
    if (!drelva_in_audio) mel_ble_drain();       /* the BLE ring into the shared MIDI input (clock) */
#endif
    if (drelva_in_audio) {
        t5_nested_ticks += fm1_ticks() - t0;
        return;                                  /* usb_poll never runs nested in the render */
    }
    if (owed & 1u)
        usb_poll();
    owed = 0;
}
extern void isr_timer5(void);

#if MELODEE_BLE
/* ---- Bluetooth MIDI: one link, the FM-1 visible as "Drelva XXXX" (the OXI or a computer connects to it).
 * SYSTEM's BT MIDI switches the radio; it starts only while stopped with USB audio idle (its start holds
 * the interrupts), and its address, pairing and calibration live in their own storage object. ---- */
#define DRELVA_BLE_OBJ (OBJ_UPRESET0 + 1u)
static int mel_ble_flash_read(void *ctx, uint32_t off, uint8_t *dst, uint32_t n)
{
    (void)ctx;                                   /* read only: never writes a stock VM sector */
    if (off > 0x100000u || n > 0x100000u - off) return -1;
    return st_read(off, dst, n);
}
static void mel_ble_radio_start(const struct ble_rf_trims *t)
{
    uint32_t ie = fm1_icfg(); fm1_irq_off();
    audio_silence();
    ble_hw_wl82_start(t);
    fm1_icfg_set(ie);
}
static void drelva_ble_load(void)
{
    mel_ble_saved_t s;
    if (flash_ok && st_exists(DRELVA_BLE_OBJ) && st_load(DRELVA_BLE_OBJ, &s, sizeof s) == (int)sizeof s &&
        s.magic == MEL_BLE_MAGIC)
        mb_saved = s;
}
static void drelva_ble(void)
{
    static int8_t tried = -1;                    /* the setting last acted on */
    int want = dv_setting(DV_SET_BLUETOOTH) != 0;
    int quiet = !dv_is_playing()
#if MELODEE_USB_AUDIO
        && !ua.play_alt && !ua.cap_alt
#endif
        ;
    if (want != tried) {
        if (!want) { if (mb.on) (void)mel_ble_set(0); tried = 0; }
        else if (quiet) {
            mel_ble_visible(1);                  /* advertise: the other side connects */
            (void)mel_ble_set(1);
            tried = 1;
        }
    }
    mel_ble_poll();
    if (mb_revision != mb_committed && quiet && flash_ok) {
        uint32_t rev = mb_revision;
        mb_saved.magic = MEL_BLE_MAGIC;
        if (st_save(DRELVA_BLE_OBJ, &mb_saved, sizeof mb_saved) == 0) mb_committed = rev;
    }
    const char *status = !want ? 0 : !res_ok ? "NO RADIO DATA"
        : !mb.on && !quiet ? (dv_is_playing() ? "STOP TO START" : "USB AUDIO ON")
        : mel_ble_status();
    dv_set_bluetooth(status, mb.ready);
}
#endif

static void fm1_fault(const fm1_crash_t *c)
{
    char b[12];
    uint32_t t0, i;
    fm1_audio_stop();
    lcd_fill(0, 0, 240, 240, UI_CRASH_BG);
    draw_text_line(0, 10, 240, TY_TX, "Drelva Vave crash", UI_CRASH_INK, UI_CRASH_BG, 1);
    const uint32_t v[5] = {c->vec, c->pc, c->emu, c->dbg, c->rets};
    for (i = 0; i < 5u; i++) {
        uint32_t k;
        for (k = 0; k < 8u; k++) b[k] = "0123456789ABCDEF"[(v[i] >> (28u - 4u * k)) & 15u];
        b[8] = 0;
        draw_text_line(10, 48 + i * 30u, 220, TY_TX, b, UI_CRASH_INK, UI_CRASH_BG, 0);
    }
    t0 = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - t0) < 4000u * 1000u * FM1_TICKS_PER_US)
        ;
    fm1_reboot();
}

static void drelva_flash_boot(void)
{
#if MELODEE_FLASH
    uint32_t f = irq_save();
    uint32_t jid = FL_FAR(fl_jedec_ram)();
    flash_ok = (jid == 0x856014u || jid == 0xB36014u);   /* the 1 MiB parts Melodee knows, else RAM only */
    irq_restore(f);
    if (flash_ok)
        fl_plain_window_init();
#endif
}

#if MELODEE_OTA
/* the Drelva app (src/dv_remote.inc, docs/REMOTE.md): its SysEx frames come in through the same frame slot
 * as the updater's (usb.c); ours start 7D 44 56 and are taken here, the rest is left to ota_service. Over
 * Bluetooth they come from midi_ble.c's frame ring. The answers and the pushes while the app watches go back
 * on the link the app spoke on last: over USB at once, over Bluetooth a few packets per pass (the frame stays
 * in the core's buffer, and nothing new is taken, until all of it is queued). Over Bluetooth the core pushes
 * less often (dv_remote_slow), and the answers the app never waits for (a knob, a mute) are not sent at all.
 * Main loop only. */
static void drelva_remote(void)
{
    static uint32_t last_ms;
    static uint8_t via_ble;
    const uint8_t *p;
    uint32_t n;
#if MELODEE_BLE
    static uint32_t ble_at;                      /* how much of the frame in the core's buffer is queued */
    n = dv_remote_out(&p);
    if (n && via_ble) {
        if (!mel_ble_sx_send(p, n, &ble_at)) return;
        ble_at = 0;
        dv_remote_sent();
    }
#endif
    if (ota_frame_get(&p, &n)) {
        if (n >= 4u && p[0] == 0x7Du && p[1] == 0x44u && p[2] == 0x56u) {
            via_ble = 0;
            dv_remote_slow(0);
            dv_remote_in(p, n);
            ota_frame_done();
        }
    }
#if MELODEE_BLE
    else if (mel_ble_sx_get(&p, &n)) {
        via_ble = 1;
        dv_remote_slow(1);
        dv_remote_in(p, n);
        mel_ble_sx_done();
    }
#endif
    dv_remote_tick((float)(fm1_ms - last_ms) * 0.001f);
    last_ms = fm1_ms;
    n = dv_remote_out(&p);
    if (!n) return;
#if MELODEE_BLE
    if (via_ble) {
        uint32_t c = p[4];                       /* an "ok" to PARAM MIX SELECT MUTE PLAY TEMPO: not sent */
        if (n == 7u && (c == 16u || c == 17u || (c >= 19u && c <= 22u))) { dv_remote_sent(); return; }
        if (mel_ble_sx_send(p, n, &ble_at)) { ble_at = 0; dv_remote_sent(); }
        return;
    }
#endif
    if (usb.config && !usb.suspended) (void)ota_wire_send(p, n);
    dv_remote_sent();
}
#endif

static void drelva_uboot(const char *why)        /* the update mode, as Melodee enters it */
{
    fm1_audio_stop();
    lcd_fill(0, 0, 240, 240, T_BG);
    draw_text_box(0, 100, 240, TY_VL, why, T_THEME, 1);
    fm1_delay_ms(20);
    usb_detach();
    fm1_delay_ms(30);
    reset_intended();
    fm1_enter_uboot();
}

/* the screen: the core draws bands of BAND_ROWS rows; each goes out while the next is drawn */
static void drelva_input(void);

/* One frame in six bands of 40 rows. The panel's SPI (12 MHz) needs ~77 ms for a whole frame, so only the
 * strips of 8 rows that changed since the last frame are sent (a hash per strip; every 64th frame sends
 * everything, in case a transfer was ever lost). The input is read between bands: a knob reaches the sound
 * within a band's time, not a frame's. */
#define STRIP_ROWS 8u
static uint32_t strip_hash[240u / STRIP_ROWS];
static void drelva_screen(void)
{
    static uint32_t frame;
    static int dma_band = -1;                    /* the band buffer the running transfer reads */
    uint32_t top, k = 0, i, s;
    int all = (frame++ & 63u) == 0u;
    dv_ui_tick();
    for (top = 0; top < 240u; top += BAND_ROWS, k ^= 1u) {
        uint16_t *band = drelva_band[k];
        uint32_t first = 0xFFu;
        if (dma_band == (int)k) lcd_sync();     /* else the other buffer is sending: draw meanwhile */
        dv_draw_band(band, (int)top, (int)BAND_ROWS);
        for (s = 0; s <= BAND_ROWS / STRIP_ROWS; s++) {
            int dirty = 0;
            if (s < BAND_ROWS / STRIP_ROWS) {
                uint16_t *p = band + s * STRIP_ROWS * 240u;
                uint32_t h = 2166136261u;
                for (i = 0; i < STRIP_ROWS * 240u; i++) {
                    p[i] = (uint16_t)(p[i] << 8 | p[i] >> 8);   /* the panel's byte order */
                    h = (h ^ p[i]) * 16777619u;
                }
                uint32_t *seen = &strip_hash[(top + s * STRIP_ROWS) / STRIP_ROWS];
                dirty = all || h != *seen;
                *seen = h;
            }
            if (dirty && first == 0xFFu) first = s;
            if (!dirty && first != 0xFFu) {      /* send the run of changed strips that ends here */
                lcd_blit(0, top + first * STRIP_ROWS, 240, (s - first) * STRIP_ROWS, band + first * STRIP_ROWS * 240u);
                dma_band = (int)k;
                first = 0xFFu;
            }
        }
        dv_mod_tick();                           /* LFOs keep ticking between bands; UI input waits for frame end */
    }
    drelva_input();
}

static void drelva_input(void)
{
    static uint32_t buttons_seen = 0xFFFFFFFFu, notes_seen = 0xFFFFFFFFu;
    uint32_t e;
    dv_mod_tick();                               /* the LFOs (it acts at most every 5 ms of audio) */
    if (fm1_in.buttons != buttons_seen) { buttons_seen = fm1_in.buttons; dv_buttons(buttons_seen); }
    if (fm1_in.notes != notes_seen) { notes_seen = fm1_in.notes; dv_keys(notes_seen); }
    for (e = 0; e < FM1_NENC; e++) {
        int32_t steps = fm1_enc_take(e);
        if (steps > 12) steps = 12;
        if (steps < -12) steps = -12;
        if (steps) dv_encoder(e, (int)steps);
    }
}

static void drelva_leds(void)
{
    uint32_t b = dv_led_buttons(), k = dv_led_keys(), i;
    for (i = 0; i < 14u; i++) fm1_led_key(i, (b >> i) & 1u);
    for (i = 0; i < 27u; i++) fm1_led_key(14u + i, dv_setting(DV_SET_KEY_LEDS) && ((k >> i) & 1u));
}

/* ---- the boot menu: which OS starts. The one chosen last is marked; OCT- / OCT+ or SELECT move,
 * PLAY starts it at once, else it starts after 3 s untouched. IRQs are still off here: the input is
 * scanned by hand. ---- */
static uint32_t drelva_ticks(void) { return fm1_ticks(); }   /* for the core's per-track timing */

/* the menu as the core draws it (dv_boot_band, the house font and look), band by band as drelva_screen;
   left_ms < 0: chosen, starting */
static void drelva_os_screen(unsigned at, int32_t left_ms)
{
    uint32_t top, k = 0, i;
    for (top = 0; top < 240u; top += BAND_ROWS, k ^= 1u) {
        uint16_t *band = drelva_band[k];
        lcd_sync();                              /* the other buffer may still be going out */
        dv_boot_band(band, (int)top, (int)BAND_ROWS, at, left_ms < 0 ? -1.0f : (float)left_ms / 3000.0f);
        for (i = 0; i < BAND_ROWS * 240u; i++) band[i] = (uint16_t)(band[i] << 8 | band[i] >> 8);   /* the panel's byte order */
        lcd_blit(0, top, 240, BAND_ROWS, band);
    }
    lcd_sync();
}
static void drelva_choose_os(void)
{
    uint8_t saved = 0;
    unsigned at = 0, shown = 0xFFu;
    if (flash_ok && st_exists(DRELVA_OS_OBJ) && st_load(DRELVA_OS_OBJ, &saved, 1) == 1 && saved < dv_os_count()) at = saved;
    if (dv_os_count() > 1u) {
        uint32_t t0 = fm1_ticks(), last_input = t0, buttons = 0, idle_ms = 0, shown_s = 0xFFFFFFFFu;   /* shown_s: in 1/4 s */
        fm1_input_init();
        for (;;) {
            uint32_t now = fm1_ticks();
            fm1_wdt_feed();
            fm1_input_tick();
            uint32_t held = fm1_in.buttons, pressed = held & ~buttons;
            buttons = held;
            int32_t turn = fm1_enc_take(DV_ENC_SELECT);
            if (pressed & (1u << DV_BTN_OCT_UP)) turn++;
            if (pressed & (1u << DV_BTN_OCT_DN)) turn--;
            if (turn || pressed) last_input = now;
            if (turn > 0 && at + 1u < dv_os_count()) at++;
            if (turn < 0 && at > 0u) at--;
            if (pressed & (1u << DV_BTN_PLAY)) break;
            idle_ms = (now - last_input) / (1000u * FM1_TICKS_PER_US);
            if (idle_ms >= 3000u) break;
            uint32_t left_q = (3000u - idle_ms + 249u) / 250u;   /* the ring empties in quarter seconds */
            if (at != shown || left_q != shown_s) { drelva_os_screen(at, (int32_t)(3000u - idle_ms)); shown = at; shown_s = left_q; }
            while (fm1_ticks() - now < 100u * FM1_TICKS_PER_US) { }   /* the 10 kHz scan TIMER5 does later */
        }
    }
    dv_set_os(at);
    if (flash_ok && at != saved) { uint8_t b = (uint8_t)at; (void)st_save(DRELVA_OS_OBJ, &b, 1); }
    drelva_os_screen(at, -1);                    /* chosen: STARTING */
}

static uint32_t drelva_lock_ie, drelva_lock_depth;
static void drelva_lock(void)
{
    uint32_t ie = fm1_icfg();
    fm1_irq_off();
    if (!drelva_lock_depth++) drelva_lock_ie = ie;
}
static void drelva_unlock(void)
{
    if (drelva_lock_depth && --drelva_lock_depth == 0u) fm1_icfg_set(drelva_lock_ie);
}

static void fm1_main(void)
{
    int32_t knob = 512 * 16;
    fm1__pc_out(6, 0);                           /* codec quiet before flash and splash */
    ux.bg = 0x0041u;                             /* the house palette for Melodee's text: base, */
    ux.theme = 0xBEF0u;                          /* lime, */
    ux.mid = 0x94F5u;                            /* dim (the splash and the UBOOT screens) */
    lcd_init();
    lcd_fill(0, 0, 240, 240, T_BG);
    draw_text_box(0, 100, 240, TY_HR, "DRELVA", T_THEME, 1);
    draw_text_box(0, 150, 240, TY_LB, MELODEE_VERSION, T_MID, 1);
    lcd_sync();
    drelva_flash_boot();
    drelva_choose_os();
    (void)res_want[0];                           /* keeps the resource marker linked (build.py patches it) */
#if MELODEE_OTA
    if (flash_ok)
        ota_boot_cleanup();                      /* staging area left by an update */
#endif
    fm1_input_init();
    fm1_adc_init();
    drelva_fx_memory();
    res_check();
#if MELODEE_BLE
    drelva_ble_load();
    mel_ble_boot();                              /* IRQs still off; the radio starts later, from SYSTEM */
#endif
    dv_set_lock(drelva_lock, drelva_unlock);
    dv_init();                                   /* reads presets and settings through dv_store_read */
    dv_set_ticker(drelva_ticks, FM1_TICKS_PER_US * 1000000u);   /* SYSTEM shows each track's share */
    audio_init();
#if MELODEE_USB_AUDIO
    if (dv_setting(DV_SET_USB_AUDIO) && ua_tracks_memory_prepare(1))
        ua_tracks = ua_tracks_want = 1;          /* USB OUT TRACKS: tracks 1-4 as four mono inputs */
#endif
    usb_start();
#if MELODEE_UART
    uart_midi_init();
#endif
    fm1_timer5_start(isr_timer5, 4);             /* above ALNK0 (3): the scan nests into the render */
    fm1_guard_lock_top();
    fm1_irq_enable_all();
    fm1_delay_ms(400);
    drelva_edge_ok = 0;                          /* the half edges are measured afresh too */
    drelva_late = 0;                             /* the halves before this were silent (codec muted, the boot
                                                    still had IRQs off while USB came up): count from here */
    fm1_audio_unmute();

    for (;;) {
        uint32_t m = fm1_ms;
        fm1_wdt_feed();
        usb_retry(fm1_ms);
#if MELODEE_USB_AUDIO
        ua_tracks_set(dv_setting(DV_SET_USB_AUDIO), fm1_ms);   /* a change replugs USB after 0.6 s */
        (void)ua_off_apply(fm1_ms);
#endif
        if (fm1_ms > 30000u && bootguard.pending) {    /* survived 30 s: not a failed boot */
            bootguard.pending = 0;
            bootguard.failed = 0;
        }
        {
            int32_t a = fm1_adc_read(FM1_ADC_MASTER);
            if (a >= 0) {
                uint32_t k10;
                knob += (a * 16 - knob) / 8;
                k10 = (uint32_t)(knob / 16);
                drelva_master_q12 = (k10 * k10) >> 8;
            }
        }
        {   /* the battery for the header: Melodee's slow IIR and thresholds on ADC ch3; a USB host powers us */
            static int32_t batt;
            int32_t b = fm1_adc_read(FM1_ADC_BATT);
            if (b > 0) batt = batt ? batt + (b - batt) / 32 : b;
            dv_set_battery(!batt ? -1 : batt >= 591 ? 3 : batt >= 561 ? 2 : batt >= 531 ? 1 : 0,
                           usb.config && !usb.suspended);
        }
        {   /* OCT- + OCT+ held 5 s: UBOOT (update mode), as Melodee */
            static uint32_t t0;
            uint32_t both = (1u << DV_BTN_OCT_DN) | (1u << DV_BTN_OCT_UP);
            if ((fm1_in.buttons & both) != both) t0 = fm1_ms;
            else if (fm1_ms - t0 > 5000u) drelva_uboot("UBOOT");
        }
#if MELODEE_OTA
        drelva_remote();                         /* the Drelva app */
        ota_service();                           /* M-UPGRADE handshake */
        if (usb.ota_req) {                       /* M-UPGRADE upgrade command */
            usb.ota_req = 0;
            if (flash_ok)
                ota_session();                   /* returns only if nothing was committed */
        }
#endif
        if (usb.uboot_req)                       /* SysEx F0 22 24 35 7D F7 from the host */
            drelva_uboot("UBOOT (USB)");
        drelva_input();                          /* (the core writes SYSTEM's settings when SYSTEM is left) */
#if MELODEE_BLE
        drelva_ble();
#endif
        dv_set_load((int)(drelva_cpu_q8 * 100u / 256u), drelva_late);
        {   /* the worst block of the last two seconds, and where the clock comes from */
            static uint32_t peak_ms, peak_us;
            if (drelva_max_us > peak_us) peak_us = drelva_max_us;
            dv_set_load_peak((int)(peak_us * 100u / (HALF_FRAMES * 1000000u / FS)));
            if (fm1_ms - peak_ms > 2000u) { peak_ms = fm1_ms; peak_us = 0; drelva_max_us = 0; }
            static const char *const inputs[4] = {"EXT", "USB", "TRS", "BT"};
            dv_set_clock_input(inputs[drelva_clock_src & 3u]);
        }
        drelva_leds();
        drelva_screen();
        while (fm1_ms - m < 33u)                 /* ~30 frames a second at most */
            drelva_input();
    }
}

static __attribute__((noinline)) const uint32_t *boot_image(const uint32_t *rec, uint32_t *start, uint32_t *end)
{
    uint32_t bytes = (uint32_t)((uintptr_t)end - (uintptr_t)start), packed;
    if ((uintptr_t)(rec + 4) > (uintptr_t)_app_xip_end || rec[0] != BOOT_LZMA_MAGIC || rec[2] != bytes || rec[3] != 0)
        fm1_enter_uboot();
    packed = rec[1];
    if (packed > (uintptr_t)_app_xip_end - (uintptr_t)(rec + 4) ||
        !boot_lzma((uint8_t *)start, bytes, (const uint8_t *)(rec + 4), packed, (uint16_t *)_resource_start))
        fm1_enter_uboot();
    return rec + 4 + (packed + 3u) / 4u;
}

void fm1_cstart(void)                            /* as Melodee's: guards, RAM images, then fm1_main */
{
    uint32_t *s, *d, p3, src, wdt;
    fm1_time_init();
    fm1_reset_reason();
    p3 = fm1_boot.p3_rst;
    src = fm1_boot.rst_src;
    wdt = fm1_boot.wdt_con;
    fm1_wdt_arm(0x0D);
    fm1_core1_stop();
    if (bootguard.magic != BOOTGUARD_MAGIC) {
        bootguard.magic = BOOTGUARD_MAGIC;
        bootguard.failed = 0;
        bootguard.pending = 0;
    }
    if (bootguard.pending)
        bootguard.failed++;
    bootguard.pending = 1;
    if (bootguard.failed >= 2u) {                /* two boots in a row died early: update mode */
        bootguard.failed = 0;
        bootguard.pending = 0;
        fm1_enter_uboot();
    }
    fm1_irq_init();
    for (d = _bss_start; d < _bss_end; d++)
        *d = 0;
    for (d = _pool_start; d < _pool_end; d++)
        *d = 0;
    if (_rt_load[0] == BOOT_LZMA_MAGIC) {
        const uint32_t *at = _rt_load;
        at = boot_image(at, _rt_start, _rt_end);
        at = boot_image(at, _dsp_start, _dsp_end);
        at = boot_image(at, _dt_start, _dt_end);
        at = boot_image(at, _data_start, _data_end);
        (void)boot_image(at, _audio_start, _audio_end);
    } else {
        for (s = _data_load, d = _data_start; d < _data_end; s++, d++) *d = *s;
        for (s = _rt_load, d = _rt_start; d < _rt_end; s++, d++) *d = *s;
        for (s = _dsp_load, d = _dsp_start; d < _dsp_end; s++, d++) *d = *s;
        for (s = _dt_load, d = _dt_start; d < _dt_end; s++, d++) *d = *s;
        for (s = _audio_load, d = _audio_start; d < _audio_end; s++, d++) *d = *s;
    }
    fm1_code_sync();
    fm1_mailbox_clear();
    fm1_power_ready = (uint8_t)fm1_power_init();
#if MELODEE_CACHE_RAM
    {
        void (*volatile init)(uint32_t) = fm1_cache_init;
        init(bootguard.failed);
    }
#endif
    fm1_guard_enable(FM1_GUARD_STACK | FM1_GUARD_WRITE | FM1_GUARD_BUS | FM1_GUARD_PC);
    fm1_boot.p3_rst = (uint8_t)p3;
    fm1_boot.rst_src = src;
    fm1_boot.wdt_con = (uint8_t)wdt;
    fm1_main();
    for (;;)
        ;
}
