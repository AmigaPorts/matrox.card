/* SPDX-License-Identifier: MPL-2.0 */
#include "g200er.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void checkClock(uint32_t requested)
{
    struct G200Clock pll;

    assert(resolveG200Clock(requested, &pll));
    unsigned r = pll.p & 3, o = pll.m >> 3, m = pll.m & 3;

    assert((pll.p >> 3) == r && !(pll.m & 4) && pll.n < 128 && o >= 5);
    uint64_t oscillator = UINT64_C(48000000) * (pll.n + 1) / (r + 1);

    assert(oscillator >= 1056000000 && oscillator <= 1488000000);
    uint32_t decoded = oscillator / ((1U << m) * (o + 1));

    assert(decoded == pll.hz);
    assert((decoded > requested ? decoded - requested : requested - decoded) <= requested / 200);
    struct G200Clock again;

    assert(resolveG200Clock(pll.hz, &again) && again.hz == pll.hz);
}

static void checkMode(struct G200Timing timing)
{
    struct G200Mode mode;

    assert(encodeG200Mode(&timing, &mode));
    // Decode register values using the hardware counter field layout. This
    // catches unit, high-bit and off-by-one errors at counter boundaries.
    unsigned ht = mode.crtc[0] | ((mode.extended[1] & 1) << 8);
    unsigned hd = mode.crtc[1] | ((mode.extended[1] & 2) << 7);
    unsigned hs = mode.crtc[4] | ((mode.extended[1] & 4) << 6);
    unsigned vt =
        mode.crtc[6] | ((mode.crtc[7] & 1) << 8) | ((mode.crtc[7] & 0x20) << 4) | ((mode.extended[2] & 3) << 10);
    unsigned vd =
        mode.crtc[18] | ((mode.crtc[7] & 2) << 7) | ((mode.crtc[7] & 0x40) << 3) | ((mode.extended[2] & 0x18) << 7);
    unsigned vs =
        mode.crtc[16] | ((mode.crtc[7] & 4) << 6) | ((mode.crtc[7] & 0x80) << 2) | ((mode.extended[2] & 0x60) << 5);
    assert((ht + 5) * 8 == timing.htotal && (hd + 1) * 8 == timing.width);
    assert((hs + 1) * 8 == timing.hsync_start);
    assert(vt + 2 == timing.vtotal && vd + 1 == timing.height && vs + 1 == timing.vsync_start);
    assert(((mode.crtc[19] | ((mode.extended[0] & 0x30) << 4)) * 16) == timing.pitch);
    assert(!!(mode.misc & 0x40) == !!timing.negative_hsync);
    assert(!!(mode.misc & 0x80) == !!timing.negative_vsync);
    assert((mode.crtc[5] & 31) == ((timing.hsync_end / 8 - 1) & 31));
    assert((mode.crtc[17] & 15) == ((timing.vsync_end - 1) & 15));
}

int main(void)
{
    const uint32_t clocks[] = {25175000, 40000000, 65000000, 108000000, 148500000, 203400000};

    for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); ++i) {
        checkClock(clocks[i]);
    }
    for (uint32_t hz = 25000000; hz < 203400000; hz += 791919) {
        checkClock(hz);
    }
    for (unsigned depth = 8; depth <= 32; depth += 8) {
        uint32_t previous = 0;

        for (unsigned i = 0; i < g200ClockCount(depth); ++i) {
            struct G200Clock current, selected, roundtrip;

            assert(g200ClockAt(i, depth, &current) && current.hz >= previous);
            int index = selectG200Clock(current.hz, depth, &selected);

            assert(index >= 0 && g200ClockAt(index, depth, &roundtrip));
            assert(selected.hz == roundtrip.hz && selected.hz == current.hz);
            previous = current.hz;
        }
    }
    struct G200Timing vga = {25175000, 640, 480, 800, 656, 752, 525, 490, 492, 640, 8, 1, 1};

    checkMode(vga);
    checkMode((struct G200Timing){40000000, 800, 600, 1056, 840, 968, 628, 601, 605, 1600, 16, 0, 0});
    checkMode((struct G200Timing){65000000, 1024, 768, 1344, 1048, 1184, 806, 771, 777, 4096, 32, 1, 1});
    checkMode((struct G200Timing){108000000, 1280, 1024, 1688, 1328, 1440, 1066, 1025, 1028, 2560, 15, 0, 0});
    checkMode((struct G200Timing){148500000, 1920, 1080, 2200, 2008, 2056, 1125, 1084, 1089, 3840, 16, 0, 0});
    struct G200Mode mode, saved;

    memset(&saved, 0xa7, sizeof(saved));
    struct G200Timing bad[] = {vga, vga, vga, vga, vga, vga, vga, vga, vga};
    bad[0].clock = 1;
    bad[1].depth = 24;
    bad[2].pitch = 639;
    bad[3].hsync_end = 808;
    bad[4].vsync_end = 600;
    bad[5].width = 641;
    bad[6].htotal = 824; // G200 stripe-producing counter value.
    bad[7].height = 0;
    bad[8].vsync_start = 479;
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        mode = saved;
        assert(!encodeG200Mode(&bad[i], &mode) && !memcmp(&mode, &saved, sizeof(mode)));
    }
    struct G200Clock pll;

    assert(!resolveG200Clock(24999999, &pll) && !resolveG200Clock(203400001, &pll));
    puts("PASS: G200ER PLL decode, register timing round trips and invalid-mode rejection");
}
