/*
 * SPDX-License-Identifier: MIT
 * Copyright 1996 The XFree86 Project, Inc.
 * G200ER register sequences adapted from X.Org xf86-video-mga 2.1.0.
 * Full upstream notices are retained in COPYING.Xorg.
 * PCI discovery, ownership and mapping use the public Amiga PCI library.
 */
#include "hardware.h"

#include <libraries/pcitags.h>

#define __NOLIBBASE__
#include <proto/exec.h>
#include <proto/pcie.h>
#include <proto/timer.h>

enum {
    SEQ = 0x1fc4,
    CRTC = 0x1fd4,
    EXT = 0x1fde,
    DAC = 0x3c00,
    DAC_DATA = 0x3c0a,
    STATUS = 0x1fda,
    MISC_READ = 0x1fcc,
    MISC_WRITE = 0x1fc2,
    MEMCTL = 0x2e08
};

static UBYTE readByte(struct MatroxHardware* state, ULONG offset)
{
    struct Library* PCIEBase = state->pci;

    return pci_inb(state->registers + offset);
}

static void writeByte(struct MatroxHardware* state, ULONG offset, UBYTE value)
{
    struct Library* PCIEBase = state->pci;

    pci_outb(value, state->registers + offset);
}

static UBYTE readIndex(struct MatroxHardware* state, ULONG address, UBYTE index)
{
    writeByte(state, address, index);
    return readByte(state, address + 1);
}

static void writeIndex(struct MatroxHardware* state, ULONG address, UBYTE index, UBYTE value)
{
    writeByte(state, address, index);
    writeByte(state, address + 1, value);
}

static void writeDac(struct MatroxHardware* state, UBYTE index, UBYTE value)
{
    writeByte(state, DAC, index);
    writeByte(state, DAC_DATA, value);
}

static UBYTE readDac(struct MatroxHardware* state, UBYTE index)
{
    writeByte(state, DAC, index);
    return readByte(state, DAC_DATA);
}

static uint64_t clockTicks(struct MatroxHardware* state, ULONG* frequency)
{
    struct Device* TimerBase = state->timer.tr_node.io_Device;
    struct EClockVal clock;
    *frequency = ReadEClock(&clock);
    return (uint64_t)clock.ev_hi << 32 | clock.ev_lo;
}

static void delayMicros(struct MatroxHardware* state, ULONG micros)
{
    ULONG frequency;
    uint64_t start = clockTicks(state, &frequency);
    uint64_t ticks = ((uint64_t)frequency * micros + 999999) / 1000000;

    while (clockTicks(state, &frequency) - start < ticks) {
    }
}

// G200ER VGA DDC uses DAC GPIO bit 0 for SCL and bit 1 for SDA.
static BOOL ddcLines(struct MatroxHardware* state, unsigned lines)
{
    UBYTE control = readDac(state, 0x2a);
    writeDac(state, 0x2a, (control & ~3u) | (3u ^ lines));
    delayMicros(state, 5);
    if (lines & 1) {
        ULONG frequency;
        uint64_t start = clockTicks(state, &frequency);
        while (!(readDac(state, 0x2b) & 1)) {
            if (clockTicks(state, &frequency) - start >= frequency / 100) {
                return FALSE;
            }
        }
    }
    return TRUE;
}

static BOOL ddcStart(struct MatroxHardware* state)
{
    ddcLines(state, 2);
    if (!ddcLines(state, 3) || !(readDac(state, 0x2b) & 2)) {
        return FALSE;
    }
    ddcLines(state, 1);
    return ddcLines(state, 0);
}

static int ddcByte(struct MatroxHardware* state, unsigned value, BOOL read, BOOL last)
{
    unsigned result = 0;
    for (unsigned bit = 0; bit < 9; ++bit) {
        unsigned line = (bit == 8 ? (!read || last) : (read || (value & 128))) ? 2 : 0;
        ddcLines(state, line);
        if (!ddcLines(state, line | 1)) {
            return -1;
        }
        unsigned data = (readDac(state, 0x2b) >> 1) & 1;
        ddcLines(state, line);
        if (bit < 8) {
            result = (result << 1) | data;
        } else if (!read && data) {
            return -1;
        }
        value <<= 1;
    }
    return result;
}

BOOL readMatroxEdid(struct MatroxHardware* state, unsigned block, UBYTE* bytes)
{
    if (block > 255) {
        return FALSE;
    }
    // Set only the output latches for the DDC pins low. Direction controls
    // the open-drain lines; all other DAC GPIO pins retain their function.
    UBYTE control = readDac(state, 0x2a);
    writeDac(state, 0x2a, control & ~3u);
    writeDac(state, 0x2b, readDac(state, 0x2b) & ~3u);
    BOOL ok = ddcLines(state, 3) && (readDac(state, 0x2b) & 2);
    if (ok && block >= 2) {
        ok = ddcStart(state) && ddcByte(state, 0x60, FALSE, FALSE) >= 0 &&
            ddcByte(state, block / 2, FALSE, FALSE) >= 0;
    }
    ok = ok && ddcStart(state) && ddcByte(state, 0xa0, FALSE, FALSE) >= 0 &&
        ddcByte(state, (block & 1) * 128, FALSE, FALSE) >= 0 && ddcStart(state) &&
        ddcByte(state, 0xa1, FALSE, FALSE) >= 0;
    UBYTE sum = 0;
    for (unsigned i = 0; ok && i < 128; ++i) {
        int value = ddcByte(state, 255, TRUE, i == 127);
        ok = value >= 0;
        bytes[i] = value;
        sum += bytes[i];
    }
    ddcLines(state, 0);
    ddcLines(state, 1);
    ddcLines(state, 3);
    return ok && !sum;
}

BOOL acquireMatrox(
    struct MatroxHardware* state, struct ExecBase* SysBase, struct Library* PCIEBase, struct pci_dev* device)
{
    if (!state || state->device || !device || device->vendor != 0x102b || device->device != 0x0534 ||
        device->devclass != 0x030000 || !(pci_read_config_word(4, device) & 2)) {
        return FALSE;
    }
    ULONG address[2] = {0}, size[2] = {0}, flags[2] = {0};
    struct TagItem attributes[] = {{PRM_MemoryAddr0, (ULONG)&address[0]}, {PRM_MemorySize0, (ULONG)&size[0]},
        {PRM_MemoryFlags0, (ULONG)&flags[0]}, {PRM_MemoryAddr1, (ULONG)&address[1]}, {PRM_MemorySize1, (ULONG)&size[1]},
        {PRM_MemoryFlags1, (ULONG)&flags[1]}, {TAG_DONE, 0}};
    if (GetBoardAttrsA(device, attributes) != 6 || size[0] < 1048576 || size[1] < 0x4000) {
        return FALSE;
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (!address[i] || (flags[i] & 1) || size[i] - 1 > ~address[i]) {
            return FALSE;
        }
    }
    state->exec = SysBase;
    state->pci = PCIEBase;
    state->owner.ln_Name = "matrox.card";
    struct TagItem claim[] = {{PRM_BoardOwner, (ULONG)&state->owner}, {TAG_DONE, 0}};

    if (!SetBoardAttrsA(device, claim)) {
        return FALSE;
    }
    state->device = device;
    APTR bus = pci_logic_to_physic_addr((APTR)address[0], device);

    if (bus) {
        state->memory = ObtainPCIRegion(device, (ULONG)bus, size[0]);
    }
    bus = pci_logic_to_physic_addr((APTR)address[1], device);
    if (bus) {
        state->registers = ObtainPCIRegion(device, (ULONG)bus, size[1]);
    }
    if (state->memory != (APTR)address[0] || state->registers != (APTR)address[1]) {
        goto fail;
    }
    state->aperture_size = size[0];
    state->timer.tr_node.io_Message.mn_Length = sizeof(state->timer);
    if (OpenDevice(TIMERNAME, UNIT_MICROHZ, &state->timer.tr_node, 0)) {
        state->timer.tr_node.io_Device = NULL;
        goto fail;
    }
    ULONG frequency;

    clockTicks(state, &frequency);
    if (!frequency) {
        goto fail;
    }
    return TRUE;
fail:
    releaseMatrox(state);
    return FALSE;
}

BOOL releaseMatrox(struct MatroxHardware* state)
{
    if (!state->device) {
        return TRUE;
    }
    struct Library* PCIEBase = state->pci;
    struct ExecBase* SysBase = state->exec;
    ULONG owner = 0;
    struct TagItem tags[] = {{PRM_BoardOwner, (ULONG)&owner}, {TAG_DONE, 0}};

    if (GetBoardAttrsA(state->device, tags) != 1 || owner != (ULONG)&state->owner) {
        return FALSE;
    }
    if (state->timer.tr_node.io_Device) {
        CloseDevice(&state->timer.tr_node);
        state->timer.tr_node.io_Device = NULL;
    }
    if (state->registers) {
        ReleasePCIRegion(state->device, state->registers);
        state->registers = NULL;
    }
    if (state->memory) {
        ReleasePCIRegion(state->device, state->memory);
        state->memory = NULL;
    }
    tags[0].ti_Data = 0;
    if (!SetBoardAttrsA(state->device, tags)) {
        return FALSE;
    }
    state->device = NULL;
    return TRUE;
}

BOOL initializeMatroxMemory(struct MatroxHardware* state)
{
    struct Library* PCIEBase = state->pci;
    UBYTE sequencer = readIndex(state, SEQ, 1), extension = readIndex(state, EXT, 3);

    writeIndex(state, SEQ, 1, sequencer | 0x20);
    writeIndex(state, EXT, 3, extension | 0x80);
    // The PCI aperture is an upper bound, not the amount of installed VRAM.
    // Probe aliasing with byte accesses, restoring every touched byte even
    // when a candidate address aliases the first location.
    ULONG limit = state->aperture_size < 16 * 1048576 ? state->aperture_size : 16 * 1048576;
    ULONG size;
    UBYTE saved_zero = pci_inb(state->memory);

    pci_outb(0x3c, state->memory);
    BOOL valid = pci_inb(state->memory) == 0x3c;

    for (size = 1048576; valid && size < limit; size <<= 1) {
        UBYTE saved = pci_inb(state->memory + size);

        pci_outb(0xa5, state->memory + size);
        delayMicros(state, 8);
        BOOL distinct = pci_inb(state->memory) == 0x3c && pci_inb(state->memory + size) == 0xa5;

        pci_outb(saved, state->memory + size);
        if (!distinct) {
            break;
        }
    }
    pci_outb(saved_zero, state->memory);
    writeIndex(state, EXT, 3, extension);
    writeIndex(state, SEQ, 1, sequencer);
    if (!valid || size > limit) {
        return FALSE;
    }
    state->memory_size = size;
    return TRUE;
}

void displayMatrox(struct MatroxHardware* state, BOOL enabled)
{
    UBYTE value = readIndex(state, SEQ, 1);

    writeIndex(state, SEQ, 1, enabled ? value & ~0x20 : value | 0x20);
}

void switchMatroxOutput(struct MatroxHardware* state, BOOL enabled)
{
    // G200 CRTCEXT1 controls horizontal and vertical sync independently of screen blanking.
    UBYTE value = readIndex(state, EXT, 1);
    writeIndex(state, EXT, 1, enabled ? value & ~0x30 : value | 0x30);
}

void programMatroxMode(struct MatroxHardware* state, const struct G200Mode* mode)
{
    struct Library* PCIEBase = state->pci;

    state->scanout_pitch = 0;
    displayMatrox(state, FALSE);
    writeIndex(state, SEQ, 0, 1);
    writeIndex(state, SEQ, 1, 0x21);
    writeIndex(state, SEQ, 2, 0x0f);
    writeIndex(state, SEQ, 3, 0);
    writeIndex(state, SEQ, 4, 0x0e);
    writeIndex(state, SEQ, 0, 3);
    writeByte(state, MISC_WRITE, mode->misc);
    // SetGC preserves the framebuffer origin installed by SetPanning.
    writeIndex(state, EXT, 0, mode->extended[0] | (readIndex(state, EXT, 0) & 0x4f));
    writeIndex(state, EXT, 1, (mode->extended[1] & ~0x30) | (readIndex(state, EXT, 1) & 0x30));
    for (unsigned i = 2; i < 6; ++i) {
        writeIndex(state, EXT, i, mode->extended[i]);
    }
    writeIndex(state, EXT, 0x24, 5);
    writeIndex(state, CRTC, 17, readIndex(state, CRTC, 17) & 0x7f);
    for (unsigned i = 0; i < 25; ++i) {
        if (i != 12 && i != 13) {
            writeIndex(state, CRTC, i, mode->crtc[i]);
        }
    }
    static const UBYTE graphics[] = {0, 0, 0, 0, 0, 0x40, 5, 15, 0xff};

    for (unsigned i = 0; i < sizeof(graphics); ++i) {
        writeIndex(state, 0x1fce, i, graphics[i]);
    }
    for (unsigned i = 0; i < 21; ++i) {
        readByte(state, STATUS);
        writeByte(state, 0x1fc0, i);
        writeByte(state, 0x1fc0, i < 16 ? i : i == 16 ? 0x41 : i == 18 ? 15 : 0);
    }
    readByte(state, STATUS);
    writeByte(state, 0x1fc0, 0x20);
    writeByte(state, DAC + 2, 0xff);
    // G200ER mode switches require a tag FIFO reset, preserving other MEMCTL bits.
    ULONG control = pci_inl(state->registers + MEMCTL);

    pci_outl(control | 0x02000000, state->registers + MEMCTL);
    delayMicros(state, 1000);
    pci_outl(control & ~0x02000000, state->registers + MEMCTL);
    // Leave display enable to the P96 SetDisplay/SetSwitch lifecycle.
}

void programMatroxClock(struct MatroxHardware* state, const struct G200Clock* pll)
{
    UBYTE clock = readDac(state, 0x1a);

    writeDac(state, 0x1a, clock | 4);
    writeDac(state, 0x30, readDac(state, 0x30) | 1);
    writeByte(state, MISC_WRITE, readByte(state, MISC_READ) | 0x0c);
    writeDac(state, 0x1a, (clock & ~4) | 8);
    delayMicros(state, 500);
    writeDac(state, 0xb6, pll->n);
    writeDac(state, 0xb7, pll->m);
    writeDac(state, 0xb8, pll->p);
    delayMicros(state, 50);
}

void formatMatrox(struct MatroxHardware* state, UBYTE format)
{
    writeDac(state, 6, 0);
    writeDac(state, 0x19, format);
    writeDac(state, 0x1d, 0x20);
    writeDac(state, 0x1e, 0x1f);
    writeDac(state, 0x90, 0);
    if (format) {
        writeByte(state, DAC, 0);
        for (unsigned i = 0; i < 256; ++i) {
            for (unsigned channel = 0; channel < 3; ++channel) {
                writeByte(state, DAC + 1, i);
            }
        }
    }
}

void panMatrox(struct MatroxHardware* state, ULONG offset, ULONG pitch)
{
    ULONG base = offset >> 3;

    if (state->scanout_base == base && state->scanout_pitch == pitch) {
        return;
    }

    waitMatrox(state, FALSE);
    writeIndex(state, CRTC, 12, base >> 8);
    writeIndex(state, CRTC, 13, base);
    writeIndex(state, CRTC, 19, pitch >> 4);
    UBYTE extended = readIndex(state, EXT, 0);

    writeIndex(state, EXT, 0, (extended & 0x80) | ((pitch >> 8) & 0x30) | ((base >> 16) & 15) | ((base >> 14) & 0x40));
    state->scanout_base = base;
    state->scanout_pitch = pitch;
}

void paletteMatrox(struct MatroxHardware* state, UWORD first, UWORD count, const UBYTE* palette)
{
    if (first > 255 || count > 256 - first) {
        return;
    }
    writeByte(state, DAC, first);
    for (ULONG i = 0; i < (ULONG)count * 3; ++i) {
        writeByte(state, DAC + 1, palette[first * 3 + i]);
    }
}

BOOL verticalMatrox(struct MatroxHardware* state)
{
    return !!(readByte(state, STATUS) & 8);
}

void waitMatrox(struct MatroxHardware* state, BOOL end)
{
    ULONG frequency;
    uint64_t start = clockTicks(state, &frequency), limit = frequency / 10;

    while (verticalMatrox(state)) {
        if (clockTicks(state, &frequency) - start >= limit) {
            return;
        }
    }
    if (!end) {
        while (!verticalMatrox(state)) {
            if (clockTicks(state, &frequency) - start >= limit) {
                return;
            }
        }
    }
}
