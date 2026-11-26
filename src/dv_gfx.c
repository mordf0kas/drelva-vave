/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
#include "dv_gfx.h"
#include "dv_font.h"
#include "dv_dsp.h"

const dv_font_t *const DV_FONT_SMALL = &DV_FONT_S;
const dv_font_t *const DV_FONT_MEDIUM = &DV_FONT_M;
const dv_font_t *const DV_FONT_LARGE = &DV_FONT_L;

/* The rows being drawn: fb holds screen rows band_top..band_end-1 (all of them unless the
 * platform draws in bands, dv_draw_band); everything outside is skipped. */
static int band_top = 0, band_end = (int)DV_LCD;

void dv_gfx_band(int top, int rows)
{
    band_top = top;
    band_end = top + rows > (int)DV_LCD ? (int)DV_LCD : top + rows;
}

void dv_fill(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < band_top) y = band_top;
    if (x1 > (int)DV_LCD) x1 = (int)DV_LCD;
    if (y1 > band_end) y1 = band_end;
    for (int j = y; j < y1; j++)
        for (int i = x; i < x1; i++)
            fb[(j - band_top) * (int)DV_LCD + i] = c;
}

void dv_frame(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    dv_fill(fb, x, y, w, 1, c);
    dv_fill(fb, x, y + h - 1, w, 1, c);
    dv_fill(fb, x, y, 1, h, c);
    dv_fill(fb, x + w - 1, y, 1, h, c);
}

static int glyph_index(char ch)
{
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
    return ch < 32 || ch > 95 ? 0 : ch - 32;
}

int dv_text_width(const dv_font_t *f, const char *s)
{
    int w = 0;
    for (; *s; s++) w += f->glyphs[glyph_index(*s)].advance;
    return w;
}

static uint16_t blend(uint16_t bg, uint16_t fg, unsigned a)   /* a: 0..15 */
{
    unsigned r = ((bg >> 11) * (15u - a) + (fg >> 11) * a) / 15u;
    unsigned g = (((bg >> 5) & 63u) * (15u - a) + ((fg >> 5) & 63u) * a) / 15u;
    unsigned b = ((bg & 31u) * (15u - a) + (fg & 31u) * a) / 15u;
    return (uint16_t)(r << 11 | g << 5 | b);
}

uint16_t dv_mix565(uint16_t a, uint16_t b, float t)
{
    return t <= 0.0f ? a : t >= 1.0f ? b : blend(a, b, (unsigned)(t * 15.0f + 0.5f));
}

static void plot(uint16_t *fb, int x, int y, uint16_t c, float cover)
{
    if (x < 0 || y < band_top || x >= (int)DV_LCD || y >= band_end || cover <= 0.03f) return;
    unsigned a = cover >= 1.0f ? 15u : (unsigned)(cover * 15.0f + 0.5f);
    uint16_t *p = &fb[(y - band_top) * (int)DV_LCD + x];
    *p = a == 15u ? c : blend(*p, c, a);
}

/* the rows of y0..y1 inside the band being drawn (shapes skip the rest: the device draws six bands) */
static int row_from(int y0) { return y0 < band_top ? band_top : y0; }
static int row_to(int y1) { return y1 >= band_end ? band_end - 1 : y1; }

void dv_disc(uint16_t *fb, float cx, float cy, float r, uint16_t c)
{
    for (int y = row_from((int)(cy - r - 1.0f)); y <= row_to((int)(cy + r + 1.0f)); y++)
        for (int x = (int)(cx - r - 1.0f); x <= (int)(cx + r + 1.0f); x++) {
            float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy;
            plot(fb, x, y, c, r + 0.5f - dv_sqrt(dx * dx + dy * dy));
        }
}

void dv_rrect(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t c)
{
    if (2 * r > w) r = w / 2;
    if (2 * r > h) r = h / 2;
    dv_fill(fb, x + r, y, w - 2 * r, h, c);
    dv_fill(fb, x, y + r, r, h - 2 * r, c);
    dv_fill(fb, x + w - r, y + r, r, h - 2 * r, c);
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            float dx = (float)(r - i) - 0.5f, dy = (float)(r - j) - 0.5f;
            float cover = (float)r + 0.5f - dv_sqrt(dx * dx + dy * dy);
            plot(fb, x + i, y + j, c, cover);
            plot(fb, x + w - 1 - i, y + j, c, cover);
            plot(fb, x + i, y + h - 1 - j, c, cover);
            plot(fb, x + w - 1 - i, y + h - 1 - j, c, cover);
        }
}

void dv_rframe(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t line, uint16_t inside)
{
    dv_rrect(fb, x, y, w, h, r, line);
    dv_rrect(fb, x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0, inside);
}

void dv_arc(uint16_t *fb, float cx, float cy, float r, float thick, float a0, float a1, uint16_t c)
{
    float half = thick * 0.5f, span = a1 - a0;
    if (span <= 0.0f) return;
    float in = r - half - 1.0f, out = r + half + 1.0f;
    in = in > 0.0f ? in * in : 0.0f;
    out *= out;
    for (int y = row_from((int)(cy - r - half - 1.0f)); y <= row_to((int)(cy + r + half + 1.0f)); y++)
        for (int x = (int)(cx - r - half - 1.0f); x <= (int)(cx + r + half + 1.0f); x++) {
            float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy, d2 = dx * dx + dy * dy;
            if (d2 < in || d2 > out) continue;            /* far from the ring: no square root */
            float d = dv_sqrt(d2) - r;
            float cover = half + 0.5f - (d < 0.0f ? -d : d);
            if (cover <= 0.0f) continue;
            float a = dv_angle(dx, dy) - a0;
            a -= (float)(int)a;
            if (a < 0.0f) a += 1.0f;
            if (a <= span) plot(fb, x, y, c, cover);
        }
    /* round ends */
    float e0x = cx + r * dv_sin(a0), e0y = cy - r * dv_sin(a0 + 0.25f);
    float e1x = cx + r * dv_sin(a1), e1y = cy - r * dv_sin(a1 + 0.25f);
    dv_disc(fb, e0x, e0y, half - 0.5f, c);
    dv_disc(fb, e1x, e1y, half - 0.5f, c);
}

/* a ring of n ticks from a0 over `sweep` turns, clockwise, each `duty` of its share: those from lo to hi
   (0..1 along the sweep) in `on`, the one holding tip_pos in `tip` (none if below 0), the rest in `off`.
   One pass over the ring. */
void dv_ticks(uint16_t *fb, float cx, float cy, float r, float thick, float a0, float sweep, int n, float duty,
              float lo, float hi, float tip_pos, uint16_t on, uint16_t tip, uint16_t off)
{
    float half = thick * 0.5f, in = r - half - 1.0f, out = r + half + 1.0f;
    float slot_px = 6.2831853f * r * sweep / (float)n;            /* the arc one tick and its gap take */
    int tip_at = tip_pos < 0.0f ? -1 : tip_pos >= 1.0f ? n - 1 : (int)(tip_pos * (float)n);
    in = in > 0.0f ? in * in : 0.0f;
    out *= out;
    for (int y = row_from((int)(cy - r - half - 1.0f)); y <= row_to((int)(cy + r + half + 1.0f)); y++) {
        for (int x = (int)(cx - r - half - 1.0f); x <= (int)(cx + r + half + 1.0f); x++) {
            float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy, d2 = dx * dx + dy * dy;
            if (d2 < in || d2 > out) continue;
            float d = dv_sqrt(d2) - r, cover = half + 0.5f - (d < 0.0f ? -d : d);
            if (cover <= 0.0f) continue;
            float a = dv_angle(dx, dy) - a0;
            a -= (float)(int)a;
            if (a < 0.0f) a += 1.0f;
            if (a > sweep) continue;
            float pos = a / sweep * (float)n;
            int i = (int)pos;
            if (i >= n) i = n - 1;
            float f = pos - (float)i, edge = (f < duty - f ? f : duty - f) * slot_px + 0.5f;
            if (edge <= 0.0f) continue;
            float mid = ((float)i + 0.5f) / (float)n;
            uint16_t c = i == tip_at ? tip : mid >= lo && mid <= hi ? on : off;
            plot(fb, x, y, c, cover < edge ? cover : edge);
        }
    }
}

int dv_text(uint16_t *fb, const dv_font_t *f, int x, int y, int align, const char *s, uint16_t c)
{
    int width = dv_text_width(f, s);
    if (align == 1) x -= width / 2;
    else if (align == 2) x -= width;
    for (; *s; s++) {
        const dv_glyph_t *g = &f->glyphs[glyph_index(*s)];
        const uint8_t *p = f->data + g->offset;
        unsigned stride = (g->width + 1u) / 2u;
        for (int j = 0; j < f->height; j++, p += stride) {
            int py = y + j;
            if (py < band_top || py >= band_end) continue;
            for (unsigned i = 0; i < g->width; i++) {
                unsigned a = (i & 1u) ? p[i / 2u] & 15u : p[i / 2u] >> 4;
                int px = x + (int)i;
                if (a && px >= 0 && px < (int)DV_LCD)
                    fb[(py - band_top) * (int)DV_LCD + px] = blend(fb[(py - band_top) * (int)DV_LCD + px], c, a);
            }
        }
        x += g->advance;
    }
    return width;
}
