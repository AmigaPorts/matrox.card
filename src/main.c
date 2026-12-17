/* SPDX-License-Identifier: MPL-2.0 */
// Native G200ER Picasso96 driver. Library organization follows VideoCore.card
// by Michal Schulz (MPL-2.0); all hardware access is through public pcie.library.
#include "hardware.h"

#include <exec/memory.h>
#include <exec/resident.h>
#include <boardinfo.h>

#define __NOLIBBASE__
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/var.h>
#include <proto/pcie.h>

LONG __attribute__((used, section(".text.entry"))) doNotExecute(void)
{
    return -1;
}

extern const char rom_end;
static const char device_name[] = LIBRARY_NAME;
static const char device_id[] = VERSION_STRING;
#define BOARD_NAME "G200ER"
static const char board_name[] = BOARD_NAME;

// rtg.library 40 appends the decimal board number and "-P96Mode" to this name.
_Static_assert(sizeof(board_name) + sizeof("65535-P96Mode") - 1 <= sizeof(((struct LibResolution*)0)->Name),
    "Picasso96 preview name must fit the resolution record");
static const ULONG init_table[];

struct MatroxBase {
    struct CardBase card;
    struct List boards;
};

const struct Resident cardResident __attribute__((used, aligned(2))) = {RTC_MATCHWORD, (struct Resident*)&cardResident,
    (APTR)&rom_end, RTF_AUTOINIT, LIBRARY_VERSION, NT_LIBRARY, 0, (APTR)device_name, (APTR)device_id, (APTR)init_table};

static struct MatroxCard* findInstance(struct MatroxBase* base, struct BoardInfo* board)
{
    for (struct Node* node = base->boards.lh_Head; node->ln_Succ; node = node->ln_Succ) {
        struct MatroxCard* card = (APTR)node;

        if (card->board == board) {
            return card;
        }
    }
    return NULL;
}

static BOOL findCard(struct BoardInfo* board asm("a0"), struct MatroxBase* base asm("a6"))
{
    struct ExecBase* SysBase = base->card.ExecBase;

    if (!board || findInstance(base, board)) {
        return FALSE;
    }
    struct Library* PCIEBase = OpenLibrary("pcie.library", 2);
    if (!PCIEBase) {
        PCIEBase = OpenLibrary("bcmpcie.library", 2);
    }

    if (!PCIEBase) {
        return FALSE;
    }
    struct MatroxCard* instance = AllocMem(sizeof(*instance), MEMF_PUBLIC | MEMF_CLEAR);

    if (!instance) {
        CloseLibrary(PCIEBase);
        return FALSE;
    }
    struct pci_dev* device = NULL;

    while ((device = pci_find_device(0x102b, 0x0534, device))) {
        if (acquireMatrox(&instance->hardware, SysBase, PCIEBase, device)) {
            if (initializeMatroxMemory(&instance->hardware)) {
                instance->board = board;
                board->MemoryBase = instance->hardware.memory;
                board->MemorySize = instance->hardware.memory_size;
                board->RegisterBase = instance->hardware.registers;
                board->MemoryIOBase = instance->hardware.registers;
                board->MemorySpaceBase = board->MemoryBase;
                board->MemorySpaceSize = board->MemorySize;
                AddTail(&base->boards, &instance->node);
                return TRUE;
            }
        }
        if (!releaseMatrox(&instance->hardware)) {
            // Keep the owner node and library alive if release cannot complete.
            AddTail(&base->boards, &instance->node);
            return FALSE;
        }
    }
    FreeMem(instance, sizeof(*instance));
    CloseLibrary(PCIEBase);
    return FALSE;
}

static unsigned formatDepth(RGBFTYPE format)
{
    switch (format) {
        case RGBFB_CLUT:
            return 8;
        case RGBFB_R5G5B5PC:
            return 15;
        case RGBFB_R5G6B5PC:
            return 16;
        case RGBFB_B8G8R8A8:
            return 32;
        default:
            return 0;
    }
}

static UWORD calculatePitch(struct BoardInfo* board asm("a0"), UWORD width asm("d0"), UWORD height asm("d1"),
    struct ModeInfo* mode asm("a1"), RGBFTYPE format asm("d7"))
{
    (void)board;
    (void)height;
    (void)mode;
    unsigned depth = formatDepth(format);
    ULONG pitch = ((ULONG)width * ((depth + 7) / 8) + 15) & ~15UL;

    return depth && pitch <= 16368 ? pitch : 0;
}

static APTR calculateMemory(struct BoardInfo* board asm("a0"), APTR memory asm("a1"),
    struct RenderInfo* render asm("d0"), RGBFTYPE format asm("d7"))
{
    (void)board;
    (void)render;
    return formatDepth(format) ? memory : NULL;
}

static ULONG compatibleFormats(struct BoardInfo* board asm("a0"), RGBFTYPE format asm("d7"))
{
    return formatDepth(format) ? board->RGBFormats : 0;
}

static void setDAC(struct BoardInfo* board asm("a0"), UWORD region asm("d0"), RGBFTYPE format asm("d7"))
{
    (void)region;
    unsigned depth = formatDepth(format);

    if (!depth) {
        return;
    }
    struct MatroxCard* card = (APTR)board->CardData[0];

    board->RGBFormat = format;
    formatMatrox(&card->hardware, depth == 8 ? 0 : depth == 15 ? 1 : depth == 16 ? 2 : 7);
    if (depth == 8) {
        paletteMatrox(&card->hardware, 0, 256, (const UBYTE*)board->CLUT);
    }
}

static void setGeometry(struct BoardInfo* board asm("a0"), struct ModeInfo* mode asm("a1"), BOOL border asm("d0"))
{
    // Picasso96Mode sets ALWAYSBORDER when previewing the user's timings.
    if (!mode || (mode->Flags & ~(GMF_HPOLARITY | GMF_VPOLARITY | GMF_ALWAYSBORDER))) {
        return;
    }
    unsigned bytes = (mode->Depth + 7) / 8;
    ULONG pitch = ((ULONG)mode->Width * bytes + 15) & ~15UL;
    // P96 sync positions are offsets from the visible width/height.
    ULONG hsync = (ULONG)mode->Width + mode->HorSyncStart;
    ULONG vsync = (ULONG)mode->Height + mode->VerSyncStart;

    if (pitch > 16368 || (ULONG)mode->Height * pitch > board->MemorySize || hsync + mode->HorSyncSize > 65535 ||
        vsync + mode->VerSyncSize > 65535) {
        return;
    }
    struct G200Timing timing = {mode->PixelClock, mode->Width, mode->Height, mode->HorTotal, hsync,
        hsync + mode->HorSyncSize, mode->VerTotal, vsync, vsync + mode->VerSyncSize, pitch, mode->Depth,
        !!(mode->Flags & GMF_HPOLARITY), !!(mode->Flags & GMF_VPOLARITY)};
    struct G200Mode registers;

    if (!encodeG200Mode(&timing, &registers)) {
        return;
    }
    struct MatroxCard* card = (APTR)board->CardData[0];

    programMatroxMode(&card->hardware, &registers);
    board->ModeInfo = mode;
    board->Border = border;
    board->Depth = mode->Depth;
    displayMatrox(&card->hardware, card->enabled);
}

static void setPanning(struct BoardInfo* board asm("a0"), UBYTE* memory asm("a1"), UWORD width asm("d0"),
    UWORD height asm("d3"), WORD x asm("d1"), WORD y asm("d2"), RGBFTYPE format asm("d7"))
{
    (void)height; // Undefined before rtg.library 44; bound by the VRAM allocation.
    struct ModeInfo* mode = board->ModeInfo;
    unsigned bytes = (formatDepth(format) + 7) / 8;
    ULONG pitch = calculatePitch(board, width, 0, NULL, format);

    if (!mode || !mode->Height || !pitch || !bytes || x < 0 || y < 0 || (ULONG)memory < (ULONG)board->MemoryBase ||
        (ULONG)x + mode->Width > width) {
        return;
    }
    uint64_t offset = (ULONG)memory - (ULONG)board->MemoryBase + (uint64_t)(UWORD)y * pitch + (ULONG)x * bytes;
    uint64_t end = offset + (uint64_t)(mode->Height - 1) * pitch + (ULONG)mode->Width * bytes;

    if (end > board->MemorySize) {
        return;
    }
    struct MatroxCard* card = (APTR)board->CardData[0];

    panMatrox(&card->hardware, offset, pitch);
    board->XOffset = x;
    board->YOffset = y;
}

static BOOL setDisplay(struct BoardInfo* board asm("a0"), BOOL enabled asm("d0"))
{
    struct MatroxCard* card = (APTR)board->CardData[0];

    card->enabled = enabled;
    displayMatrox(&card->hardware, enabled);
    return TRUE;
}

static BOOL setSwitch(struct BoardInfo* board asm("a0"), BOOL enabled asm("d0"))
{
    BOOL previous = board->MoniSwitch;
    struct MatroxCard* card = (APTR)board->CardData[0];

    if (board->Flags & BIF_INDISPLAYCHAIN) {
        switchMatroxOutput(&card->hardware, enabled);
    }
    board->MoniSwitch = !!enabled;
    return previous;
}

static void setColors(struct BoardInfo* board asm("a0"), UWORD first asm("d0"), UWORD count asm("d1"))
{
    struct MatroxCard* card = (APTR)board->CardData[0];

    if (board->RGBFormat == RGBFB_CLUT) {
        paletteMatrox(&card->hardware, first, count, (const UBYTE*)board->CLUT);
    }
}

static LONG resolveClock(struct BoardInfo* board asm("a0"), struct ModeInfo* mode asm("a1"), ULONG requested asm("d0"),
    RGBFTYPE format asm("d7"))
{
    (void)board;
    struct G200Clock clock;

    if (!mode) {
        return -1;
    }
    int index = selectG200Clock(requested, formatDepth(format), &clock);

    if (index < 0) {
        return -1;
    }
    mode->PixelClock = clock.hz;
    mode->pll1.Numerator = clock.n;
    mode->pll2.Denominator = clock.m;
    mode->Flags &= ~(GMF_INTERLACE | GMF_DOUBLECLOCK | GMF_DOUBLESCAN);
    return index;
}

static ULONG getClock(struct BoardInfo* board asm("a0"), struct ModeInfo* mode asm("a1"), ULONG index asm("d0"),
    RGBFTYPE format asm("d7"))
{
    (void)board;
    struct G200Clock clock;
    (void)mode;
    return g200ClockAt(index, formatDepth(format), &clock) ? clock.hz : 0;
}

static void setClock(struct BoardInfo* board asm("a0"))
{
    struct MatroxCard* card = (APTR)board->CardData[0];
    struct G200Clock clock;

    if (board->ModeInfo && resolveG200Clock(board->ModeInfo->PixelClock, &clock)) {
        programMatroxClock(&card->hardware, &clock);
    }
}

static void setMemoryMode(struct BoardInfo* board asm("a0"), RGBFTYPE format asm("d7"))
{
    // All advertised formats use the same linear, byte-addressed aperture.
    // No register changes are required; preserve every caller register.
    (void)board;
    (void)format;
}

static void waitSync(struct BoardInfo* board asm("a0"), BOOL end asm("d0"))
{
    struct MatroxCard* card = (APTR)board->CardData[0];

    waitMatrox(&card->hardware, end);
}

static BOOL syncState(struct BoardInfo* board asm("a0"), BOOL expected asm("d0"))
{
    (void)expected;
    struct MatroxCard* card = (APTR)board->CardData[0];

    return verticalMatrox(&card->hardware);
}

// Publish the raw E-EDID for preferences tools in volatile ENV: only.
static void publishEdid(struct MatroxCard* card, struct ExecBase* SysBase, unsigned unit)
{
    struct DosLibrary* DOSBase = (APTR)OpenLibrary("dos.library", 37);
    if (!DOSBase) {
        return;
    }
    static const char hex[] = "0123456789abcdef";
    char name[] = "P96-" BOARD_NAME "-0000.edid";
    for (unsigned i = 0; i < 4; ++i) {
        name[sizeof(name) - 7 - i] = hex[(unit >> (4 * i)) & 15];
    }

    UBYTE first[128];
    UBYTE* data = NULL;
    BOOL ok = readMatroxEdid(&card->hardware, 0, first) && !first[0] && !first[7] && first[18] == 1;
    for (unsigned i = 1; ok && i < 7; ++i) {
        ok = first[i] == 255;
    }
    if (ok) {
        unsigned blocks = (unsigned)first[126] + 1;
        data = AllocVec(blocks * 128, MEMF_PUBLIC);
        ok = data != NULL;
        if (ok) {
            CopyMem(first, data, 128);
            for (unsigned i = 1; ok && i < blocks; ++i) {
                ok = readMatroxEdid(&card->hardware, i, data + 128 * i);
            }
            if (ok) {
                ok = SetVar(name, (CONST_STRPTR)data, blocks * 128, GVF_GLOBAL_ONLY | GVF_BINARY_VAR);
            }
        }
    }
    if (!ok) {
        DeleteVar(name, GVF_GLOBAL_ONLY);
    }
    if (data) {
        FreeVec(data);
    }
    CloseLibrary((APTR)DOSBase);
}

static BOOL initCard(
    struct BoardInfo* board asm("a0"), const char** tool_types asm("a1"), struct MatroxBase* base asm("a6"))
{
    (void)tool_types;
    struct MatroxCard* card = findInstance(base, board);

    if (!card || card->initialized || board->CardData[0]) {
        return FALSE;
    }
    board->CardBase = &base->card;
    board->ExecBase = base->card.ExecBase;
    board->BoardName = (APTR)board_name;
    board->BoardType = BT_Matrox;
    board->GraphicsControllerType = GCT_Matrox;
    board->PaletteChipType = PCT_Matrox;
    board->BitsPerCannon = 8;
    board->Flags &= ~(0xffffUL | BIF_HIRESSPRITE | BIF_SYSTEM2SCREENBLITS | BIF_PALETTESWITCH | BIF_DACSWITCH);
    board->Flags |= BIF_GRANTDIRECTACCESS;
    board->RGBFormats = RGBFF_CLUT | RGBFF_R5G5B5PC | RGBFF_R5G6B5PC | RGBFF_B8G8R8A8;
    board->SoftSpriteFlags = board->RGBFormats;
    for (unsigned i = 0; i < MAXMODES; ++i) {
        BOOL supported = i == CHUNKY || i == HICOLOR || i == TRUEALPHA;

        board->MaxHorValue[i] = board->MaxVerValue[i] = supported ? 4095 : 0;
        board->MaxHorResolution[i] = board->MaxVerResolution[i] = supported ? 2048 : 0;
        board->PixelClockCount[i] = g200ClockCount(i == CHUNKY ? 8 : i == HICOLOR ? 16 : i == TRUEALPHA ? 32 : 0);
    }
    board->CardData[0] = (ULONG)card;
    board->SetSwitch = setSwitch;
    board->SetColorArray = setColors;
    board->SetDAC = setDAC;
    board->SetGC = setGeometry;
    board->SetPanning = setPanning;
    board->CalculateBytesPerRow = calculatePitch;
    board->CalculateMemory = calculateMemory;
    board->GetCompatibleFormats = compatibleFormats;
    board->SetDisplay = setDisplay;
    board->ResolvePixelClock = resolveClock;
    board->GetPixelClock = getClock;
    board->SetClock = setClock;
    board->SetMemoryMode = setMemoryMode;
    board->WaitVerticalSync = waitSync;
    board->GetVSyncState = syncState;
    if (!(board->Flags & BIF_NOBLITTER)) {
        installMatroxBlitter(board);
    }
    publishEdid(card, base->card.ExecBase, board->BoardNum);
    if (board->Flags & BIF_INDISPLAYCHAIN) {
        setSwitch(board, FALSE);
    }
    card->initialized = TRUE;
    return TRUE;
}

static APTR openLib(ULONG version asm("d0"), struct MatroxBase* base asm("a6"))
{
    (void)version;
    ++base->card.LibBase.lib_OpenCnt;
    base->card.LibBase.lib_Flags &= ~LIBF_DELEXP;
    return base;
}

static BPTR expungeLib(struct MatroxBase* base asm("a6"))
{
    struct ExecBase* SysBase = base->card.ExecBase;

    base->card.LibBase.lib_Flags |= LIBF_DELEXP;
    if (base->card.LibBase.lib_OpenCnt) {
        return 0;
    }
    while (base->boards.lh_Head->ln_Succ) {
        struct MatroxCard* card = (APTR)base->boards.lh_Head;
        // P96 retains initialized callbacks and video-memory allocations.
        if (card->initialized || !releaseMatrox(&card->hardware)) {
            return 0;
        }
        CloseLibrary(card->hardware.pci);
        Remove(&card->node);
        FreeMem(card, sizeof(*card));
    }
    BPTR seglist = (ULONG)base->card.SegList;

    Remove(&base->card.LibBase.lib_Node);
    ULONG negative = base->card.LibBase.lib_NegSize;

    FreeMem((UBYTE*)base - negative, negative + base->card.LibBase.lib_PosSize);
    return seglist;
}

static BPTR closeLib(struct MatroxBase* base asm("a6"))
{
    if (base->card.LibBase.lib_OpenCnt) {
        --base->card.LibBase.lib_OpenCnt;
    }
    return base->card.LibBase.lib_Flags & LIBF_DELEXP ? expungeLib(base) : 0;
}

static ULONG reserved(void)
{
    return 0;
}

static APTR initLib(struct MatroxBase* base asm("d0"), BPTR seglist asm("a0"), struct ExecBase* SysBase asm("a6"))
{
    base->card.LibBase.lib_Revision = LIBRARY_REVISION;
    base->card.ExecBase = SysBase;
    base->card.SegList = (APTR)seglist;
    base->card.Name = (APTR)board_name;
    base->boards.lh_Head = (APTR)&base->boards.lh_Tail;
    base->boards.lh_TailPred = (APTR)&base->boards.lh_Head;
    return base;
}

static const APTR functions[] = {openLib, closeLib, expungeLib, reserved, findCard, initCard, (APTR)-1};
static const ULONG init_table[] = {sizeof(struct MatroxBase), (ULONG)functions, 0, (ULONG)initLib};
