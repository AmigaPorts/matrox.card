/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

struct G200Clock {
    uint32_t hz;
    uint8_t m, n, p;
};

struct G200Timing {
    uint32_t clock;
    uint16_t width, height, htotal, hsync_start, hsync_end;
    uint16_t vtotal, vsync_start, vsync_end, pitch;
    uint8_t depth, negative_hsync, negative_vsync;
};

struct G200Mode {
    struct G200Clock clock;
    uint8_t crtc[25], extended[6], misc, pixel_format;
};

// G200ER (PCI 102b:0534), not the incompatible G200SE/EH/WB PLLs.
int resolveG200Clock(uint32_t hz, struct G200Clock* result);
int encodeG200Mode(const struct G200Timing* timing, struct G200Mode* result);

unsigned g200ClockCount(unsigned depth);
int g200ClockAt(unsigned index, unsigned depth, struct G200Clock* result);
int selectG200Clock(uint32_t hz, unsigned depth, struct G200Clock* result);
