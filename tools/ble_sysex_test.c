/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The Drelva app's SysEx over Bluetooth MIDI, through the firmware's own code: drelva_ble_sx.h (frames in,
 * packets out) and the stack's BLE-MIDI encoder and decoder (ble/ble_midi.c).
 *   device -> app: a 1.2 KB STATE frame cut into packets with clock (F8) between them, encoded into
 *                  BLE-MIDI packets of 20 and 244 octets (MTU 23 and 247) the way ble_att.c fills notifications, decoded again;
 *                  every byte and every clock must come back.
 *   app -> device: frames as a phone writes them, decoded and gathered by dvsx_in: ours are kept, the
 *                  updater's are not, a frame too long is dropped, a full ring drops the rest.
 * Build and run: tools/ble_sysex_test.sh */
#include <stdio.h>
#include <string.h>
#include "../platform/firmware/src/ble/ble_midi.c"
#include "../platform/firmware/src/drelva_ble_sx.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* ---- device -> app ---- */
static uint8_t got[4096];
static unsigned got_n, clocks;
static void to_app(void *ctx, uint32_t pkt, uint16_t ts)
{
    (void)ctx; (void)ts;
    uint32_t cin = pkt & 15u;
    if (cin == 0xFu && ((pkt >> 8) & 255u) == 0xF8u) { clocks++; return; }
    if (cin >= 4u && cin <= 7u) {
        uint32_t n = cin == 4u ? 3u : cin - 4u;
        for (uint32_t i = 0; i < n && got_n < sizeof got; i++) got[got_n++] = (uint8_t)(pkt >> (8u + 8u * i));
    }
}

static void device_to_app(unsigned cap)
{
    static uint8_t f[1205];
    unsigned n = sizeof f, i, at = 0, k, sent_clocks = 0, packets = 0;
    f[0] = 0xF0; f[1] = 0x7D; f[2] = 0x44; f[3] = 0x56; f[4] = 2;
    for (i = 5; i < n - 1u; i++) f[i] = (uint8_t)((i * 37u + 11u) & 0x7Fu);
    f[n - 1u] = 0xF7;

    /* the TX ring as the stack peeks it: clock first whenever one is waiting, then SysEx packets */
    uint32_t q[600], qn = 0, t = 1000;
    while (at < n) {
        if ((qn % 7u) == 3u) { q[qn++] = 0xFu | 0xF8u << 8; sent_clocks++; }
        q[qn++] = dvsx_pkt(f, n, at, &k);
        at += k;
    }
    struct ble_midi_enc e;
    struct ble_midi_dec d;
    uint8_t buf[244];
    ble_midi_enc_reset(&e);
    ble_midi_dec_reset(&d);
    got_n = clocks = 0;
    for (uint32_t r = 0; r < qn;) {
        ble_midi_enc_begin(&e, buf, (uint16_t)cap);
        while (r < qn) {
            int a = ble_midi_enc_add(&e, q[r], t);
            if (!a) break;
            CHECK(a == 1, "encoder refused packet %u (%08x)", r, q[r]);
            r++;
            t += (r % 5u) == 0u;                 /* time moves on, now and then over the 7-bit edge */
        }
        uint16_t len = ble_midi_enc_len(&e);
        CHECK(len > 0 && len <= cap, "packet length %u", len);
        if (!len) break;
        ble_midi_dec(&d, buf, len, to_app, 0);
        packets++;
    }
    CHECK(got_n == n && !memcmp(got, f, n), "STATE frame came back with %u of %u bytes", got_n, n);
    CHECK(clocks == sent_clocks, "clocks %u of %u", clocks, sent_clocks);
    printf("device -> app, MTU %u: %u bytes, %u clocks in %u BLE packets (%.1f bytes each)\n", cap + 3u, n, sent_clocks, packets,
           (double)n / packets);
}

/* ---- app -> device ---- */
static dvsx_ring_t ring;
static void to_device(void *ctx, uint32_t pkt, uint16_t ts)
{
    (void)ctx; (void)ts;
    if (dvsx_is_sysex(pkt)) dvsx_in(&ring, pkt);
}
static void phone_sends(const uint8_t *f, unsigned n)   /* one frame as a phone writes it: one BLE packet */
{
    uint8_t b[64];
    unsigned k = 0;
    b[k++] = 0x80; b[k++] = 0x80;                /* header, timestamp */
    for (unsigned i = 0; i < n; i++) {
        if (f[i] == 0xF7) b[k++] = 0x80;         /* the closing F7 has a timestamp octet */
        b[k++] = f[i];
    }
    static struct ble_midi_dec d;
    ble_midi_dec(&d, b, (uint16_t)k, to_device, 0);
}

static void app_to_device(void)
{
    const uint8_t param[] = {0xF0, 0x7D, 0x44, 0x56, 16, 2, 5, 0x10, 0x40, 0xF7};
    const uint8_t hello[] = {0xF0, 0x7D, 0x44, 0x56, 1, 0xF7};
    const uint8_t updater[] = {0xF0, 0x22, 0x24, 0x35, 0x7D, 0xF7};
    uint8_t longf[40] = {0xF0, 0x7D, 0x44, 0x56, 3};
    for (unsigned i = 5; i < 39; i++) longf[i] = 1;
    longf[39] = 0xF7;
    const uint8_t *p;
    uint32_t n;

    memset(&ring, 0, sizeof ring);
    phone_sends(hello, sizeof hello);
    phone_sends(updater, sizeof updater);
    phone_sends(longf, sizeof longf);
    phone_sends(param, sizeof param);
    CHECK(dvsx_get(&ring, &p, &n) && n == 4 && !memcmp(p, hello + 1, 4), "HELLO not gathered");
    dvsx_done(&ring);
    CHECK(dvsx_get(&ring, &p, &n) && n == 8 && !memcmp(p, param + 1, 8), "PARAM not gathered (updater or long frame kept?)");
    dvsx_done(&ring);
    CHECK(!dvsx_get(&ring, &p, &n), "a frame too many");

    for (unsigned i = 0; i < 20; i++) phone_sends(param, sizeof param);
    unsigned kept = 0;
    while (dvsx_get(&ring, &p, &n)) { kept++; dvsx_done(&ring); }
    CHECK(kept == DVSX_N, "full ring kept %u of %u", kept, DVSX_N);
    phone_sends(hello, sizeof hello);
    CHECK(dvsx_get(&ring, &p, &n) && n == 4, "ring not usable after it was full");
    printf("app -> device: frames gathered, updater and long frames refused, full ring drops\n");
}

int main(void)
{
    device_to_app(20);                           /* MTU 23 */
    device_to_app(244);                          /* MTU 247, as phones ask (L2CAP fragments it) */
    app_to_device();
    printf(fails ? "%d FAILED\n" : "ble_sysex_test: all passed\n", fails);
    return fails != 0;
}
