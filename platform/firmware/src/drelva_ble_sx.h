/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The Drelva app's SysEx frames over Bluetooth MIDI, the parts with no hardware in them (midi_ble.c uses
 * them; tools/ble_sysex_test.c tests them against the stack's own BLE-MIDI encoder and decoder).
 *
 * In: USB-MIDI SysEx event packets (CIN 4 start/continue, 5/6/7 end with 1/2/3 octets), as the stack's
 * decoder hands them over, are gathered into a ring of whole frames; only F0 7D 44 56 .. F7 is kept, with
 * the bytes between F0 and F7 stored, as usb.c's frame slot holds them.
 * Out: an F0..F7 frame cut into the same packets. */
#pragma once
#include <stdint.h>

#define DVSX_N 16u                              /* frames waiting (the app's are 6 to 10 bytes) */
#define DVSX_MAX 24u                            /* bytes between F0 and F7 */
typedef struct {
    uint8_t f[DVSX_N][DVSX_MAX], n[DVSX_N];
    volatile uint32_t w, r;
    uint8_t cur[DVSX_MAX + 2u], cn, open;       /* the frame being gathered, with F0 and F7 */
} dvsx_ring_t;

#ifndef DVSX_PUBLISH
#define DVSX_PUBLISH() ((void)0)
#endif

/* one SysEx event packet (CIN 4..7); a frame is published once its F7 arrives (producer side) */
static void dvsx_in(dvsx_ring_t *s, uint32_t pkt)
{
    uint32_t cin = pkt & 15u, n = cin == 4u ? 3u : cin - 4u, i;
    for (i = 0; i < n; i++) {
        uint8_t b = (uint8_t)(pkt >> (8u + 8u * i));
        if (b == 0xF0u) { s->cn = 0; s->open = 1; }
        if (!s->open) continue;
        if (s->cn >= sizeof s->cur) { s->open = 0; continue; }       /* too long for the app's: dropped */
        s->cur[s->cn++] = b;
        if (b != 0xF7u) continue;
        s->open = 0;
        if (s->cn < 6u || s->cur[1] != 0x7Du || s->cur[2] != 0x44u || s->cur[3] != 0x56u) continue;
        if (s->w - s->r >= DVSX_N) continue;     /* full: dropped (the app sends knob values again) */
        uint32_t at = s->w % DVSX_N, k;
        for (k = 0; k + 2u < s->cn; k++) s->f[at][k] = s->cur[k + 1u];
        s->n[at] = (uint8_t)(s->cn - 2u);
        DVSX_PUBLISH(); s->w++;
    }
}

/* consumer side: the next frame (bytes between F0 and F7), 0 if none; dvsx_done releases it */
static int dvsx_get(dvsx_ring_t *s, const uint8_t **p, uint32_t *n)
{
    if (s->r == s->w) return 0;
    DVSX_PUBLISH();
    *p = s->f[s->r % DVSX_N]; *n = s->n[s->r % DVSX_N];
    return 1;
}
static void dvsx_done(dvsx_ring_t *s) { DVSX_PUBLISH(); s->r++; }

/* the event packet for frame p[0..n) from byte i on; *k: how many bytes it carries */
static uint32_t dvsx_pkt(const uint8_t *p, uint32_t n, uint32_t i, uint32_t *k)
{
    uint32_t m = n - i >= 3u ? 3u : n - i, cin = i + m < n || p[n - 1u] != 0xF7u ? 4u : 4u + m;
    *k = m;
    return cin | (uint32_t)p[i] << 8 | (m > 1u ? (uint32_t)p[i + 1u] << 16 : 0u) |
           (m > 2u ? (uint32_t)p[i + 2u] << 24 : 0u);
}

/* is this event packet SysEx (CIN 4..7, but not CIN 5 carrying a one-byte system common such as F6)? */
static int dvsx_is_sysex(uint32_t pkt)
{
    uint32_t cin = pkt & 15u, b = (pkt >> 8) & 255u;
    return cin >= 4u && cin <= 7u && !(cin == 5u && b >= 0x80u && b != 0xF7u);
}
