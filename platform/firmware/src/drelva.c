/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio
 * Platform parts Copyright (C) 2026 Kerem Kilic (Ellic Studio), Leo Kuroshita (@kurogedelic),
 * Hügelton Instruments (Melodee, from which this file and everything it includes is taken). */
/* DRELVA VAVE: the platform's compilation unit, in place of melodee.c. It keeps Melodee's
 * HAL, USB (MIDI and audio), TRS MIDI, flash storage, the update entry (OTA) and the boot
 * path exactly as they are, and replaces its UI, engines and sequencer with the Drelva core
 * (../../../src, compiled as separate files and linked in). The order matters, as in
 * melodee.c: each file uses what the files above it define. */

/* ---------------------------------------------------- build options --- */
#include "build_options.h"
#define DRELVA_APP 1
#ifndef MELODEE_CORE1_TEST
#define MELODEE_CORE1_TEST 0
#endif
#ifndef MELODEE_FLASH
#define MELODEE_FLASH 1
#endif
#ifndef MELODEE_OTA
#define MELODEE_OTA 1              /* the update entry: the way back without UBOOT recovery */
#endif
#ifndef MELODEE_OTA_DRYRUN
#define MELODEE_OTA_DRYRUN 0
#endif
#ifndef MELODEE_USB_AUDIO
#define MELODEE_USB_AUDIO 1        /* Melodee's descriptor, unchanged: stereo, or four mono stems */
#endif
#undef MELODEE_USB_HOST
#define MELODEE_USB_HOST 0
#undef MELODEE_CDC
#define MELODEE_CDC 0
#ifndef MELODEE_UART
#define MELODEE_UART 1             /* TRS MIDI IN: clock */
#endif
#undef MELODEE_BLE
#define MELODEE_BLE 1              /* Bluetooth MIDI (Melodee's port of Optimist's stack), peripheral: VISIBLE */
#define BLE_DEVICE_NAME "Drelva"   /* advertised as "Drelva XXXX" */
#ifndef MELODEE_ID
#define MELODEE_ID "FM-1_900"
#endif
#ifndef MELODEE_VERSION
#define MELODEE_VERSION "drelva-0.1"
#endif

#define MELODEE_RES __attribute__((section(".mres"), aligned(4)))
#define RES_OK() (res_ok != 0u)

/* ------------------------------------------------------------- HAL --- */
#include <stdint.h>
static uint8_t res_ok;
#include "fm1_time.h"
#include "fm1_sys.h"
#include "fm1_power.h"
#include "fm1_clock.h"
#include "fm1_irq.h"
#include "fm1_guard.h"
#include "fm1_cache.h"
#include "audio_profile.h"
#define FM1_INPUT_PROFILE_START(name) AP_START(name)
#define FM1_INPUT_PROFILE_END(id,name) AP_END(id,name)
#include "fm1_input.h"
#include "fm1_timer.h"
#include "fm1_audio.h"
#include "fm1_adc.h"
#include "fm1_lcd_hw.h"
#include "melodee_tables.h"

/* ----------------------------------------------------- base, display --- */
#include "libc.c"
#include "lcd.c"
#include "gfx.c"                   /* (only its text, for the boot and crash screens) */
static uint32_t ty_pixel(void) { return 0; }   /* Melodee's pixel-font setting: the smooth faces here */
#include "core.h"                  /* (Melodee's shared definitions: fm1_ms, bootguard, CTL, FS ...) */

/* ------------------------------------------------- MIDI, USB --- */
/* The extra USB stems' ring: a fixed buffer here, in place of Melodee's resource arena. */
static int16_t drelva_ua_extra[2048] __attribute__((section(".pool"), aligned(4)));
#define UA_TRACKS_MEMORY(bytes) ((bytes) ? drelva_ua_extra : (int16_t *)0)
#define MIDI_TIME_NOW() fm1_ticks()
#define MIDI_TICKS_PER_MS (1000u * FM1_TICKS_PER_US)
#if MELODEE_BLE
#include "midi_ble.h"
#endif
#include "usb.c"
#if MELODEE_BLE
#include "midi_ble.c"
#endif
#if MELODEE_UART
#include "midi_uart.c"
#endif

/* the I2S double buffer (drelva_audio.c); storage silences it while the flash is busy */
#define HALF_WORDS (HALF_FRAMES * 2u)
static int32_t abuf[2u * HALF_WORDS] __attribute__((aligned(32)));
extern uint8_t _resource_start[], _resource_end[];   /* (app.ld) the boot decoder's tables borrow it */

/* --------------------------------------------- storage, update --- */
#include "fm1_flash.h"
#include "storage_hw.c"
#include "storage.c"
/* The resource region (Melodee's res.c): the package carries one, Drelva has nothing in it.
 * build.py patches this marker with the payload's length and CRC, as for Melodee. */
__attribute__((used)) static const volatile uint32_t res_want[3] = {0x544E5752u, 0u, 0u};   /* RWNT */
/* res.c's check, alone: the region the update loader wrote holds this build's payload (with BLE on, the radio
 * program, which mel_ble_set refuses to start without). res_ok 0: no Bluetooth, everything else works. */
#define RES_BASE 0xCB000u
#define RES_MAGIC 0x3153524Du                    /* MRS1 */
typedef struct { uint32_t magic, len, crc, rsv[4], hcrc; } res_hdr_t;
extern const uint8_t _mres_start[], _mres_end[];
static void res_check(void)
{
    res_hdr_t h;
    uint32_t len = res_want[1];
    res_ok = 0;
    if (!flash_ok || res_want[0] != 0x544E5752u || !len || len != (uint32_t)(_mres_end - _mres_start)) return;
    if (st_read(RES_BASE, &h, sizeof h) || h.magic != RES_MAGIC || h.hcrc != st_crc32(&h, sizeof h - 4u) ||
        h.len != len || h.crc != res_want[2])
        return;
    res_ok = (uint8_t)(st_crc32(_mres_start, len) == h.crc);
}
#if MELODEE_OTA
static uint8_t drelva_ota_scratch[4096] __attribute__((aligned(4)));
#define OTA_SCRATCH drelva_ota_scratch
#include "ota.c"
#include "ota_hw.c"
#endif

/* ------------------------------------------------- the Drelva glue --- */
#include "../../../src/dv.h"
#include "../../../src/dv_clock.h"           /* dv_clock_skip: lost audio halves */
#include "drelva_audio.c"
#include "drelva_main.c"
