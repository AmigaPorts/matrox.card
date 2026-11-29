/* SPDX-License-Identifier: MPL-2.0 */
/* Matrox MGA-G200 Specification 10582-MS-0301, sections 4.5.4 through 4.5.7. */
#include "hardware.h"

#include <boardinfo.h>

#define __NOLIBBASE__
#include <proto/exec.h>
#include <proto/pcie.h>
#include <proto/timer.h>

enum {
    DMAWIN = 0,
    DWGCTL = 0x1c00,
    MACCESS = 0x1c04,
    PLNWT = 0x1c1c,
    BCOL = 0x1c20,
    FCOL = 0x1c24,
    SGN = 0x1c58,
    AR0 = 0x1c60,
    AR3 = 0x1c6c,
    AR5 = 0x1c74,
    CXBNDRY = 0x1c80,
    FXBNDRY = 0x1c84,
    YDSTLEN_EXEC = 0x1d88,
    PITCH = 0x1c8c,
    YDSTORG = 0x1c94,
    YTOP = 0x1c98,
    YBOT = 0x1c9c,
    FIFOSTATUS = 0x1e10,
    STATUS = 0x1e14,
    RST = 0x1e40,
    OPMODE = 0x1e54,
    SRCORG = 0x2cb4,
    DSTORG = 0x2cb8
};

enum {
    TRAP = 4,
    BITBLT = 8,
    ILOAD = 9,
    RASTER = 0x10,
    SOLID = 1 << 11,
    ARZERO = 1 << 12,
    SGNZERO = 1 << 13,
    SHIFTZERO = 1 << 14,
    COPY = 12 << 16,
    COLOR = 2 << 25,
    MONO_WINDOWS = 4 << 25,
    TRANSPARENT = 1UL << 30
};

struct Area {
    ULONG start, end, origin, x, pitch, pixel_width;
};

static BOOL area(struct MatroxHardware* hw, const struct RenderInfo* ri, WORD x, WORD y, WORD width, WORD height,
    RGBFTYPE format, struct Area* out)
{
    unsigned bytes;

    switch (format) {
        case RGBFB_CLUT:
            bytes = 1;
            break;
        case RGBFB_R5G5B5PC:
        case RGBFB_R5G6B5PC:
            bytes = 2;
            break;
        case RGBFB_B8G8R8A8:
            bytes = 4;
            break;
        default:
            return FALSE;
    }
    if (!ri || width <= 0 || height <= 0 || x < 0 || y < 0 || ri->BytesPerRow <= 0) {
        return FALSE;
    }

    ULONG stride = ri->BytesPerRow;
    ULONG start = (ULONG)ri->Memory - (ULONG)hw->memory;

    if (start >= hw->memory_size || (start & (bytes - 1)) || stride % (32 * bytes) || stride / bytes > 4096 ||
        ((ULONG)x + width) * bytes > stride) {
        return FALSE;
    }

    ULONG last = ((ULONG)y + height - 1) * stride + ((ULONG)x + width) * bytes;

    if (last > hw->memory_size - start) {
        return FALSE;
    }

    out->end = start + last;
    out->start = start + (ULONG)y * stride + x * bytes;
    out->origin = out->start & ~255UL;
    out->x = (out->start - out->origin) / bytes;
    out->pitch = stride / bytes;
    out->pixel_width = bytes == 4 ? 2 : bytes - 1;
    return out->x + width < 4096 && (out->end - out->origin - 1) / bytes <= 0x7fffff;
}

static ULONG color(ULONG pen, RGBFTYPE format)
{
    if (format == RGBFB_B8G8R8A8) {
        return __builtin_bswap32(pen);
    }
    if (format == RGBFB_CLUT) {
        return (pen & 255) * 0x01010101UL;
    }
    return (ULONG)__builtin_bswap16((UWORD)pen) * 0x00010001UL;
}

static inline void reg(struct MatroxHardware* hw, ULONG offset, ULONG value)
{
    struct Library* PCIEBase = hw->pci;

    pci_outl(value, hw->registers + offset);
}

static BOOL busy(struct MatroxHardware* hw)
{
    struct Library* PCIEBase = hw->pci;

    return !(pci_inl(hw->registers + FIFOSTATUS) & (1 << 9)) || (pci_inl(hw->registers + STATUS) & (1UL << 16));
}

static BOOL finish(struct MatroxHardware* hw)
{
    if (busy(hw)) {
        struct Device* TimerBase = hw->timer.tr_node.io_Device;
        struct EClockVal start, now;
        ULONG frequency = ReadEClock(&start);

        while (busy(hw)) {
            ReadEClock(&now);
            if (now.ev_lo - start.ev_lo >= frequency) {
                if (!hw->drawing_pending) {
                    return FALSE;
                }
                /* Abort the drawing FIFO before allowing direct VRAM access again. */
                reg(hw, RST, 1);
                ReadEClock(&start);
                do {
                    ReadEClock(&now);
                } while (now.ev_lo - start.ev_lo <= frequency / 10000);
                reg(hw, RST, 0);
                hw->drawing_failed = TRUE;
                break;
            }
        }
    }
    hw->drawing_pending = FALSE;
    return !hw->drawing_failed;
}

static void waitBlitter(struct BoardInfo* board asm("a0"))
{
    struct MatroxCard* card = (APTR)board->CardData[0];
    struct ExecBase* SysBase = card->hardware.exec;

    Forbid();
    if (card->hardware.drawing_pending) {
        finish(&card->hardware);
    }
    Permit();
}

static void destination(struct MatroxHardware* hw, const struct Area* dst)
{
    reg(hw, MACCESS, dst->pixel_width);
    reg(hw, DSTORG, dst->origin);
    reg(hw, PITCH, dst->pitch);
}

static BOOL beginDrawing(struct MatroxHardware* hw)
{
    struct ExecBase* SysBase = hw->exec;

    Forbid();
    if (hw->drawing_failed) {
        Permit();
        return FALSE;
    }
    return TRUE;
}

static void fillRect(struct BoardInfo* board asm("a0"), struct RenderInfo* ri asm("a1"), WORD x asm("d0"),
    WORD y asm("d1"), WORD width asm("d2"), WORD height asm("d3"), ULONG pen asm("d4"), UBYTE mask asm("d5"),
    RGBFTYPE format asm("d7"))
{
    struct MatroxHardware* hw = &((struct MatroxCard*)board->CardData[0])->hardware;
    struct Area dst;

    if ((format == RGBFB_CLUT && mask != 255) || !area(hw, ri, x, y, width, height, format, &dst) ||
        !beginDrawing(hw)) {
        waitBlitter(board);
        board->FillRectDefault(board, ri, x, y, width, height, pen, mask, format);
        return;
    }

    struct ExecBase* SysBase = hw->exec;

    destination(hw, &dst);
    reg(hw, FCOL, color(pen, format));
    reg(hw, DWGCTL, TRAP | SOLID | ARZERO | SGNZERO | SHIFTZERO | COPY);
    reg(hw, FXBNDRY, ((dst.x + width) << 16) | dst.x);
    reg(hw, YDSTLEN_EXEC, height);
    hw->drawing_pending = TRUE;
    Permit();
}

static BOOL copyRect(struct MatroxHardware* hw, struct RenderInfo* from, struct RenderInfo* to, WORD sx, WORD sy,
    WORD dx, WORD dy, WORD width, WORD height, RGBFTYPE format)
{
    struct Area src, dst;

    if (!area(hw, from, sx, sy, width, height, format, &src) || !area(hw, to, dx, dy, width, height, format, &dst)) {
        return FALSE;
    }
    BOOL overlap = src.start < dst.end && dst.start < src.end;

    if ((overlap && src.pitch != dst.pitch) || !beginDrawing(hw)) {
        return FALSE;
    }
    BOOL reverse = overlap && dst.start > src.start;
    ULONG row = reverse ? height - 1 : 0;
    ULONG first = src.x + row * src.pitch;
    ULONG last = first + width - 1;

    struct ExecBase* SysBase = hw->exec;

    destination(hw, &dst);
    reg(hw, SRCORG, src.origin);
    reg(hw, DWGCTL, BITBLT | COLOR | SHIFTZERO | COPY);
    reg(hw, SGN, reverse ? 5 : 0);
    reg(hw, AR5, reverse ? -src.pitch : src.pitch);
    reg(hw, AR3, reverse ? last : first);
    reg(hw, AR0, reverse ? first : last);
    reg(hw, FXBNDRY, ((dst.x + width - 1) << 16) | dst.x);
    reg(hw, YDSTLEN_EXEC, (row << 16) | height);
    hw->drawing_pending = TRUE;
    Permit();
    return TRUE;
}

static void blitRect(struct BoardInfo* board asm("a0"), struct RenderInfo* ri asm("a1"), WORD sx asm("d0"),
    WORD sy asm("d1"), WORD dx asm("d2"), WORD dy asm("d3"), WORD width asm("d4"), WORD height asm("d5"),
    UBYTE mask asm("d6"), RGBFTYPE format asm("d7"))
{
    struct MatroxCard* card = (APTR)board->CardData[0];

    if ((format == RGBFB_CLUT && mask != 255) ||
        !copyRect(&card->hardware, ri, ri, sx, sy, dx, dy, width, height, format)) {
        waitBlitter(board);
        board->BlitRectDefault(board, ri, sx, sy, dx, dy, width, height, mask, format);
    }
}

static void blitComplete(struct BoardInfo* board asm("a0"), struct RenderInfo* from asm("a1"),
    struct RenderInfo* to asm("a2"), WORD sx asm("d0"), WORD sy asm("d1"), WORD dx asm("d2"), WORD dy asm("d3"),
    WORD width asm("d4"), WORD height asm("d5"), UBYTE op asm("d6"), RGBFTYPE format asm("d7"))
{
    struct MatroxCard* card = (APTR)board->CardData[0];

    if (op != 12 || !copyRect(&card->hardware, from, to, sx, sy, dx, dy, width, height, format)) {
        waitBlitter(board);
        board->BlitRectNoMaskCompleteDefault(board, from, to, sx, sy, dx, dy, width, height, op, format);
    }
}

/* BMONOWF consumes MSB-first template bytes, low byte first on the PCI bus.
 * Each scanline is separately padded to one DWORD. Read only meaningful bytes. */
static void blitTemplate(struct BoardInfo* board asm("a0"), struct RenderInfo* ri asm("a1"),
    struct Template* tm asm("a2"), WORD x asm("d0"), WORD y asm("d1"), WORD width asm("d2"), WORD height asm("d3"),
    UBYTE mask asm("d4"), RGBFTYPE format asm("d7"))
{
    struct MatroxHardware* hw = &((struct MatroxCard*)board->CardData[0])->hardware;
    struct Area dst;

    if (!tm || !tm->Memory || (ULONG)tm->Memory - (ULONG)hw->memory < hw->memory_size || tm->DrawMode > 1 ||
        tm->XOffset > 15 || (format == RGBFB_CLUT && mask != 255) || !area(hw, ri, x, y, width, height, format, &dst) ||
        !beginDrawing(hw)) {
        waitBlitter(board);
        board->BlitTemplateDefault(board, ri, tm, x, y, width, height, mask, format);
        return;
    }

    const UBYTE* line = (const UBYTE*)tm->Memory + tm->XOffset / 8;
    unsigned shift = tm->XOffset & 7;
    struct ExecBase* SysBase = hw->exec;

    destination(hw, &dst);
    reg(hw, FCOL, color(tm->FgPen, format));
    reg(hw, BCOL, color(tm->BgPen, format));
    reg(hw, DWGCTL, ILOAD | RASTER | MONO_WINDOWS | COPY | SGNZERO | SHIFTZERO | (tm->DrawMode == 0 ? TRANSPARENT : 0));
    reg(hw, AR0, width - 1);
    reg(hw, AR3, 0);
    reg(hw, AR5, 0);
    reg(hw, FXBNDRY, ((dst.x + width - 1) << 16) | dst.x);
    reg(hw, YDSTLEN_EXEC, height);
    for (int row = 0; row < height; ++row, line += tm->BytesPerRow) {
        for (int bit = 0; bit < width; bit += 32) {
            ULONG word = 0;

            for (int i = 0; i < 4 && bit + 8 * i < width; ++i) {
                int pos = bit + 8 * i;
                const UBYTE* byte = line + pos / 8;
                UBYTE bits = byte[0] << shift;

                if (shift && width - pos > 8 - (int)shift) {
                    bits |= byte[1] >> (8 - shift);
                }
                word |= (ULONG)bits << (8 * i);
            }
            reg(hw, DMAWIN, word);
        }
    }
    hw->drawing_pending = TRUE;
    Permit();
}

void installMatroxBlitter(struct BoardInfo* board)
{
    struct MatroxHardware* hw = &((struct MatroxCard*)board->CardData[0])->hardware;

    if (!finish(hw)) {
        return;
    }
    reg(hw, OPMODE, 4); /* DMAWIN interprets DWORD writes as image data. */
    reg(hw, YDSTORG, 0);
    reg(hw, CXBNDRY, 0xffff0000);
    reg(hw, YTOP, 0);
    reg(hw, YBOT, 0x007fffff);
    reg(hw, PLNWT, 0xffffffff);

    board->WaitBlitter = waitBlitter;
    board->FillRect = fillRect;
    board->BlitRect = blitRect;
    board->BlitRectNoMaskComplete = blitComplete;
    board->BlitTemplate = blitTemplate;
    board->Flags |= BIF_BLITTER;
}
