/*
 * SPDX-License-Identifier: MIT
 * Copyright 1996 The XFree86 Project, Inc.
 * Register/PLL programming adapted from X.Org xf86-video-mga 2.1.0,
 * mga_dacG.c and mga_reg.h. Full upstream notices are in COPYING.Xorg.
 */
#include "g200er.h"

int resolveG200Clock(uint32_t hz, struct G200Clock* result)
{
    if (!result || hz < 25000000 || hz > 203400000) {
        return 0;
    }
    struct G200Clock best = {0};
    uint32_t error = UINT32_MAX;
    // The ER PLL has a 48 MHz reference and a 1056..1488 MHz VCO.
    // Restrict N and O to their encoded bit widths; do not wrap at 128/32.
    for (unsigned r = 0; r < 4; ++r) {
        for (unsigned n = 5; n < 128; ++n) {
            uint64_t numerator = UINT64_C(48000000) * (n + 1);
            uint64_t vco = numerator / (r + 1);

            if (vco < 1056000000 || vco > 1488000000) {
                continue;
            }
            for (int m = 3; m >= 0; --m) {
                for (unsigned o = 5; o < 32; ++o) {
                    uint32_t clock = numerator / ((r + 1) * (1U << m) * (o + 1));

                    if (clock < 25000000 || clock > 203400000) {
                        continue;
                    }
                    uint32_t delta = clock > hz ? clock - hz : hz - clock;

                    if (delta < error) {
                        error = delta;
                        best = (struct G200Clock){clock, m | (o << 3), n, r | (r << 3)};
                        if (!delta) {
                            *result = best;
                            return 1;
                        }
                    }
                }
            }
        }
    }
    if (!best.hz || error > hz / 200) {
        return 0;
    }
    *result = best;
    return 1;
}

int encodeG200Mode(const struct G200Timing* t, struct G200Mode* result)
{
    if (!t || !result || !t->width || !t->height || t->width > 2048 || t->height > 2048 || t->htotal > 4096 ||
        t->vtotal > 4096 || ((t->width | t->htotal | t->hsync_start | t->hsync_end) & 7) || t->hsync_start < t->width ||
        t->hsync_end <= t->hsync_start || t->htotal <= t->hsync_end || t->vsync_start < t->height ||
        t->vsync_end <= t->vsync_start || t->vtotal <= t->vsync_end || t->hsync_end - t->hsync_start > 248 ||
        t->vsync_end - t->vsync_start > 15 || (t->depth != 8 && t->depth != 15 && t->depth != 16 && t->depth != 32)) {
        return 0;
    }
    unsigned bytes = (t->depth + 7) / 8;

    if ((t->pitch & 15) || t->pitch < t->width * bytes || (t->pitch >> 4) > 1023) {
        return 0;
    }
    struct G200Clock clock;

    if (!resolveG200Clock(t->clock, &clock) || (uint64_t)clock.hz * bytes > 550000000) {
        return 0;
    }
    unsigned hd = (t->width >> 3) - 1, hs = (t->hsync_start >> 3) - 1;
    unsigned he = (t->hsync_end >> 3) - 1, ht = (t->htotal >> 3) - 1;
    unsigned vd = t->height - 1, vs = t->vsync_start - 1;
    unsigned ve = t->vsync_end - 1, vt = t->vtotal - 2, pitch = t->pitch >> 4;
    // These totals cause G200 stripes. Reject rather than silently changing
    // the timing P96 selected (and therefore its real refresh frequency).
    if (ht < 4 || (ht & 7) == 6 || (ht & 7) == 4) {
        return 0;
    }
    *result = (struct G200Mode){.clock = clock};
    result->extended[0] = (pitch & 0x300) >> 4;
    result->extended[1] = (((ht - 4) & 0x100) >> 8) | ((hd & 0x100) >> 7) | ((hs & 0x100) >> 6) | (ht & 0x40);
    result->extended[2] =
        ((vt & 0xc00) >> 10) | ((vd & 0x400) >> 8) | ((vd & 0xc00) >> 7) | ((vs & 0xc00) >> 5) | ((vd & 0x400) >> 3);
    result->extended[3] = 0x80 | (bytes - 1);
    result->crtc[0] = ht - 4;
    result->crtc[1] = hd;
    result->crtc[2] = hd;
    result->crtc[3] = (ht & 0x1f) | 0x80;
    result->crtc[4] = hs;
    result->crtc[5] = ((ht & 0x20) << 2) | (he & 0x1f);
    result->crtc[6] = vt;
    result->crtc[7] = ((vt & 0x100) >> 8) | ((vd & 0x100) >> 7) | ((vs & 0x100) >> 6) | ((vd & 0x100) >> 5) |
        ((vd & 0x100) >> 4) | ((vt & 0x200) >> 4) | ((vd & 0x200) >> 3) | ((vs & 0x200) >> 2);
    result->crtc[9] = ((vd & 0x200) >> 4) | ((vd & 0x200) >> 3);
    result->crtc[10] = 0x20; // Disable the VGA text cursor.
    result->crtc[16] = vs;
    result->crtc[17] = (ve & 15) | 0x20;
    result->crtc[18] = vd;
    result->crtc[19] = pitch;
    result->crtc[21] = vd;
    result->crtc[22] = vt + 1;
    result->crtc[23] = 0xc3;
    result->crtc[24] = vd;
    result->misc = 0x2d | (t->negative_hsync ? 0x40 : 0) | (t->negative_vsync ? 0x80 : 0);
    result->pixel_format = t->depth == 8 ? 0 : t->depth == 15 ? 1 : t->depth == 16 ? 2 : 7;
    return 1;
}

// P96 enumerates clocks before supplying a ModeInfo. Provide a deterministic,
// ascending clock index: quarter-MHz steps plus the two fractional VGA clocks.
// Every frequency is resolved to a real, legal G200ER PLL encoding.
unsigned g200ClockCount(unsigned depth)
{
    return depth == 32 ? 452 : depth == 8 || depth == 15 || depth == 16 ? 716 : 0;
}

int g200ClockAt(unsigned index, unsigned depth, struct G200Clock* result)
{
    if (index >= g200ClockCount(depth)) {
        return 0;
    }
    uint32_t hz;

    if (index == 1) {
        hz = 25175000;
    } else if (index == 15) {
        hz = 28322000;
    } else {
        unsigned step = index - (index > 1) - (index > 15);
        hz = 25000000 + step * 250000;
    }
    return resolveG200Clock(hz, result) && (uint64_t)result->hz * ((depth + 7) / 8) <= 550000000;
}

int selectG200Clock(uint32_t hz, unsigned depth, struct G200Clock* result)
{
    unsigned count = g200ClockCount(depth);

    if (!count || !result || hz < 25000000 || hz > 203400000) {
        return -1;
    }
    unsigned center = (hz - 25000000 + 125000) / 250000;
    center += center >= 1;
    center += center >= 15;
    if (center >= count) {
        center = count - 1;
    }
    uint32_t error = UINT32_MAX;
    int selected = -1;
    // Nearby quarter-MHz entries plus the fractional VGA clocks.
    for (int candidate = -2; candidate <= 4; ++candidate) {
        int index = candidate < 3 ? (int)center + candidate : candidate == 3 ? 1 : 15;
        struct G200Clock clock;

        if (index < 0 || !g200ClockAt(index, depth, &clock)) {
            continue;
        }
        uint32_t difference = clock.hz > hz ? clock.hz - hz : hz - clock.hz;

        if (difference < error) {
            error = difference;
            selected = index;
            *result = clock;
        }
    }
    return error <= hz / 200 ? selected : -1;
}
