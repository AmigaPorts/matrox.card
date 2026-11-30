/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/execbase.h>
#include <devices/timer.h>
#include <libraries/openpci.h>
#include "g200er.h"

struct MatroxHardware {
    struct Library* pci;
    struct pci_dev* device;
    struct Node owner;
    UBYTE* registers;
    UBYTE* memory;
    ULONG aperture_size, memory_size;
    struct timerequest timer;
    struct ExecBase* exec;
    BOOL drawing_pending, drawing_failed;
    ULONG scanout_base, scanout_pitch;
};

BOOL readMatroxEdid(struct MatroxHardware* state, unsigned block, UBYTE* bytes);
BOOL acquireMatrox(struct MatroxHardware* state, struct ExecBase* exec, struct Library* pci, struct pci_dev* device);
BOOL releaseMatrox(struct MatroxHardware* state);
BOOL initializeMatroxMemory(struct MatroxHardware* state);
void programMatroxMode(struct MatroxHardware* state, const struct G200Mode* mode);
void programMatroxClock(struct MatroxHardware* state, const struct G200Clock* clock);
void formatMatrox(struct MatroxHardware* state, UBYTE format);
void panMatrox(struct MatroxHardware* state, ULONG offset, ULONG pitch);
void displayMatrox(struct MatroxHardware* state, BOOL enabled);
void switchMatroxOutput(struct MatroxHardware* state, BOOL enabled);
void paletteMatrox(struct MatroxHardware* state, UWORD first, UWORD count, const UBYTE* palette);
BOOL verticalMatrox(struct MatroxHardware* state);
void waitMatrox(struct MatroxHardware* state, BOOL end);

struct MatroxCard {
    struct Node node;
    struct MatroxHardware hardware;
    struct BoardInfo* board;
    BOOL initialized, enabled;
};

void installMatroxBlitter(struct BoardInfo* board);
