/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio
 * After Melodee's audio.c (Kerem Kilic, Leo Kuroshita). */
/* I2S output and the audio ISR for the Drelva core. Per half buffer (HALF_FRAMES = 128
 * frames): two dv_render() blocks of DV_BLOCK = 64. Each block: MIDI real-time bytes that
 * arrived first go to the core (so the clock follower sees them within ~1.5 ms), the core
 * renders six dry stems and the stereo mix, the mix (or stems 1-4 in Melodee's four-track USB
 * mode) goes to USB capture, then the master pot's gain and the codec's 24-bit format. */
#define OUT_SHIFT 7                  /* Q15 -> 24 bit, -6 dBFS ceiling, as Melodee */
#define CPU_AVG 32u
#if DV_BLOCK % CTL
#error "the core's block must be a multiple of CTL (USB capture works in CTL blocks)"
#endif

static volatile uint32_t drelva_master_q12 = 2048u;   /* the MASTER pot, main loop */
static uint32_t prev_master_q12 = 2048u;
static volatile uint32_t drelva_cpu_q8, drelva_halves, drelva_late, drelva_max_us;
static uint32_t drelva_cpu_rem;
static volatile uint32_t t5_nested_ticks;              /* TIMER5 time nested in this ISR (drelva_main.c) */
volatile uint32_t fm1_audio_irq_start_ticks, fm1_audio_irq_elapsed_ticks;   /* written by fm1_isr.S */
static volatile uint8_t drelva_in_audio;

static float dv_stems[DV_TRACKS][DV_BLOCK], dv_left[DV_BLOCK], dv_right[DV_BLOCK];
static int32_t dv_mix_q15[2u * DV_BLOCK], dv_cap_q15[4u * DV_BLOCK];

static inline int32_t q15(float x)
{
    if (x > 0.99997f) x = 0.99997f;
    if (x < -0.99997f) x = -0.99997f;
    return (int32_t)(x * 32767.0f);
}

/* MIDI clock, start, continue, stop from USB and TRS (usb.c's input ring); notes are not used yet */
/* Clock and transport from one input at a time: the first that sends clock owns it until it has been
 * quiet for half a second. Two masters at once (the OXI on TRS and Bluetooth together, or a DAW's sync
 * on USB) would otherwise interleave their ticks and the tempo would make no sense. */
/* The wall time of the audio being rendered. The core counts time in rendered samples, so a MIDI
 * tick is placed by how long before the block it arrived. That has to be measured from a fixed point:
 * the estimated edge of the half buffer (ISR entry, corrected for being delayed), plus 64 samples for
 * the second block. Measured from "now" instead, the time spent rendering the first block (more with
 * more tracks, more while a knob turns) leaked into every stamp and the follower drifted with the CPU.
 * An overrun long enough to swallow a whole half (the pending flag merges two halves into one ISR) is
 * passed to the core as lost time (dv_clock_skip), so the step grid stays on the master's. */
#define DAC_TICKS 544u                           /* TIMER4 ticks per I2S frame (24 MHz / 44,117.6 Hz) */
#define TPS_Q8 (DAC_TICKS * 256u)                /* timer ticks per sample, Q8 */
#define HALF_TICKS (HALF_FRAMES * DAC_TICKS)
#define BLOCK_TICKS (DV_BLOCK * DAC_TICKS)
static uint32_t drelva_edge, drelva_lost;
static uint8_t drelva_edge_ok;
static uint32_t drelva_half_edge(uint32_t t0)   /* the estimated edge of this half; lost halves to dv_clock_skip */
{
    uint32_t lost = 0;
    if (!drelva_edge_ok) {
        drelva_edge_ok = 1;
        drelva_edge = t0;
        return 0;
    }
    uint32_t predicted = drelva_edge + HALF_TICKS;
    int32_t late = (int32_t)(t0 - predicted);
    if (late < -(int32_t)(HALF_TICKS / 2u)) {
        drelva_edge = t0;                        /* clock jumped backwards or reset */
    } else if (late >= (int32_t)(HALF_TICKS * 3u / 4u)) {
        lost = (uint32_t)(late + (int32_t)(HALF_TICKS / 2u)) / HALF_TICKS;   /* whole halves went by unrendered */
        drelva_edge = predicted + lost * HALF_TICKS;
    } else if (late > -(int32_t)(HALF_TICKS / 8u) && late < (int32_t)(HALF_TICKS / 8u)) {
        drelva_edge = (uint32_t)((int32_t)predicted + late / 32);   /* follow the codec's crystal smoothly */
    } else {
        drelva_edge = predicted;                 /* only delayed (the last half overran, or TIMER5) */
    }
    if (lost > 64u) lost = 0;                    /* a long stall (BLE start, flash): not musical time */
    drelva_lost += lost;
    return lost;
}

static uint8_t drelva_clock_src;
static uint32_t drelva_clock_ms;
static void drelva_midi_in(uint32_t ref)       /* ref: the timer time of the block's first sample */
{
    while (mi_r != mi_w) {
        RING_PUBLISH();
        uint32_t at = mi_r % MQ, pkt = midi_in_q[at], st = (pkt >> 8) & 0xFFu;
        uint8_t src = midi_in_source[at];
        int32_t early = (int32_t)(midi_in_time[at] - ref);
        if (early > 0 && early < (int32_t)(4u * HALF_TICKS)) break;   /* came after this block's start: the next block */
        mi_r++;
        if (st == 0xF8u || st == 0xFAu || st == 0xFBu || st == 0xFCu) {
            if (drelva_clock_src && src != drelva_clock_src && fm1_ms - drelva_clock_ms < 500u)
                continue;                        /* another master: ignored while this one runs */
            if (st == 0xF8u || (st == 0xFAu && (!drelva_clock_src || fm1_ms - drelva_clock_ms >= 500u))) {
                drelva_clock_src = src;
                drelva_clock_ms = fm1_ms;
            }
            /* how long ago it was sent (Bluetooth: from the packet's timestamps; USB, TRS: on arrival) */
            uint32_t ago = early >= 0 ? 0u : (uint32_t)(-early) / DAC_TICKS;
            if (ago >= (uint32_t)FS / 4u) continue;   /* stale >250 ms tick: discard instead of stamping 0 */
            dv_midi_realtime_late((uint8_t)st, ago);
        }
    }
}

static void drelva_block(int32_t *out, uint32_t ref)   /* DV_BLOCK frames, interleaved stereo */
{
    uint32_t i, b;
    uint8_t sync[4];
    drelva_midi_in(ref);
    dv_render(dv_stems, dv_left, dv_right);
    {
        unsigned ns = dv_clock_out(sync, 4u);
        for (i = 0; i < ns; i++) midi_sync_emit(sync[i]);
    }
    for (i = 0; i < DV_BLOCK; i++) {
        dv_mix_q15[2u * i] = q15(dv_left[i]);
        dv_mix_q15[2u * i + 1u] = q15(dv_right[i]);
        for (b = 0; b < 4u; b++)
            dv_cap_q15[4u * i + b] = q15(dv_stems[b][i]);
    }
#if MELODEE_USB_AUDIO
    for (b = 0; b < DV_BLOCK; b += CTL) {
        fm1_irq_off();
        if (usb.up && usb.config && !usb.suspended)
            ua_audio(&dv_mix_q15[2u * b], ua_cap_channels == 2u ? 0 : &dv_cap_q15[4u * b], CTL,
                     (settings_usb_volume > 100u ? 100u : settings_usb_volume) * 4096u / 100u);
        fm1_irq_on();
    }
#endif
    uint32_t g0 = prev_master_q12, g1 = drelva_master_q12;
    int32_t dg = (int32_t)g1 - (int32_t)g0;
    for (i = 0; i < DV_BLOCK; i++) {
        int32_t g = (int32_t)g0 + (dg * (int32_t)i) / (int32_t)DV_BLOCK;
        out[2u * i] = ((dv_mix_q15[2u * i] * g) >> 12) * (1 << OUT_SHIFT);
        out[2u * i + 1u] = ((dv_mix_q15[2u * i + 1u] * g) >> 12) * (1 << OUT_SHIFT);
    }
    prev_master_q12 = g1;
}

void fm1_alnk0_irq(void)                         /* via isr_alnk0 (hal/fm1_isr.S) */
{
    uint8_t p;
    uint32_t t0;
    drelva_in_audio = 1;                         /* TIMER5 nests from here on */
    p = fm1_audio_pending();
    t0 = fm1_ticks();
    t5_nested_ticks = 0;
    fm1_audio_ack_aux(p);
    if (p & FM1_AUDIO_HALF) {
        uint32_t half = fm1_audio_free_half(), b, us, load, edge, lost = drelva_half_edge(t0);
        int32_t *o = &abuf[half * HALF_WORDS];
        if (lost) dv_clock_skip(lost * HALF_FRAMES);
        edge = drelva_edge;
        for (b = 0; b < HALF_FRAMES; b += DV_BLOCK)
            drelva_block(o + 2u * b, edge + (b / DV_BLOCK) * BLOCK_TICKS);
        fm1_audio_ack_half();
        drelva_halves++;
        us = (fm1_ticks() - t0 - t5_nested_ticks) / FM1_TICKS_PER_US;
        if (us > drelva_max_us) drelva_max_us = us;
        load = drelva_cpu_q8 * (CPU_AVG - 1u) + (us * 256u) / (HALF_FRAMES * 1000000u / FS) + drelva_cpu_rem;
        drelva_cpu_q8 = load / CPU_AVG;
        drelva_cpu_rem = load % CPU_AVG;
        if (fm1_audio_free_half() != half)
            drelva_late++;                       /* the DMA moved on while we rendered */
    }
    drelva_in_audio = 0;
}

extern void isr_alnk0(void);
static void audio_init(void)
{
    uint32_t i;
    for (i = 0; i < 2u * HALF_WORDS; i++)
        abuf[i] = 0;
    fm1_audio_init(abuf, HALF_WORDS, isr_alnk0, 3);
}
