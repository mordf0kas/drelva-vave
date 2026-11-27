/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The Drelva app's mirror: the core built as a native library (Windows, macOS, Android, iOS) that the app
 * runs silently beside a connected FM-1 to draw the device's own screens. The app hands it every STATE
 * the device pushes (dvm_state) and the device's 1/16 from METERS (dvm_step), advances it with the time
 * that passed (dvm_run) and reads the screen as RGBA (dvm_draw). Its audio is computed (the pictures
 * follow the envelopes) and thrown away. Presets are not kept: the device holds them. */
#include <stdint.h>
#include <string.h>
#include "../src/dv.h"

#if defined(_WIN32)
#define DVM_EXPORT __declspec(dllexport)
#else
#define DVM_EXPORT __attribute__((visibility("default"), used))
#endif

unsigned dv_store_read(unsigned slot, uint8_t *data, unsigned size) { (void)slot; (void)data; (void)size; return 0; }
int dv_store_write(unsigned slot, const uint8_t *data, unsigned size) { (void)slot; (void)data; (void)size; return 0; }

static uint16_t frame[DV_LCD * DV_LCD];
static uint32_t rgba[DV_LCD * DV_LCD];
static float stems[DV_TRACKS][DV_BLOCK], block_l[DV_BLOCK], block_r[DV_BLOCK];
static float fx_mem[200848u / sizeof(float)];
static float owed;                               /* samples of time not rendered yet */
static int booted;

DVM_EXPORT int dvm_boot(void)
{
    if (booted) return 1;
    if (dv_fx_mem_size() > sizeof fx_mem) return 0;
    dv_fx_attach(fx_mem);
    { static float mod_mem[2u * 2048u]; if (dv_fx_mod_mem_size() <= sizeof mod_mem) dv_fx_attach_mod(mod_mem); }
    dv_init();
    booted = 1;
    return 1;
}

/* where the app writes a STATE body before dvm_state */
static uint8_t inbox[4096];
DVM_EXPORT uint8_t *dvm_inbox(void) { return inbox; }

/* a STATE body (the bytes after F0 7D 44 56 02, before F7) */
DVM_EXPORT int dvm_state(const uint8_t *body, uint32_t n) { return booted ? dv_remote_mirror(body, n) : 0; }

/* the device's 1/16 from METERS (127: stopped) */
DVM_EXPORT void dvm_step(uint32_t s) { if (booted) dv_remote_mirror_step(s); }

/* ms of time passed: renders the core blocks it owes (never more than a quarter second at once) */
DVM_EXPORT void dvm_run(double ms)
{
    if (!booted) return;
    owed += (float)(ms * (double)DV_FS / 1000.0);
    if (owed > (float)DV_FS * 0.25f) owed = (float)DV_FS * 0.25f;
    while (owed >= (float)DV_BLOCK) {
        dv_render(stems, block_l, block_r);
        dv_mod_tick();
        owed -= (float)DV_BLOCK;
    }
}

/* the screen, 240 x 240, as RGBA bytes (R, G, B, 255 in memory order) */
DVM_EXPORT const uint32_t *dvm_draw(void)
{
    if (!booted) return rgba;
    dv_ui_tick();
    dv_draw(frame);
    for (uint32_t i = 0; i < DV_LCD * DV_LCD; i++) {
        uint32_t px = frame[i], r = (px >> 11) & 31u, g = (px >> 5) & 63u, b = px & 31u;
        r = r << 3 | r >> 2; g = g << 2 | g >> 4; b = b << 3 | b >> 2;
        rgba[i] = r | g << 8 | b << 16 | 0xFF000000u;
    }
    return rgba;
}

DVM_EXPORT uint32_t dvm_size(void) { return DV_LCD; }
