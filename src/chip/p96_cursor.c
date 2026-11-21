/*
 * Picasso96 hardware sprite on the DCE4 64x64 ARGB cursor (Linux
 * radeon_cursor.c, DCE4 paths, MIT). The P96 sprite (two bitplanes, 16 or
 * 32 pixels wide, optional 2x zoom) is converted to ARGB like in
 * GeForce7200.chip. The cursor image is fetched little-endian (the X driver
 * writes cpu_to_le32 pixels): one swap per pixel when the image changes.
 */
#include <proto/exec.h>

#include "chip.h"
#include "eg_regs.h"
#include "eg_post.h"

#define NORMAL_SOURCE_WIDTH 16U
#define HIRES_SOURCE_WIDTH  32U

static void Lock(struct EgHw *hw, BOOL lock)
{
    ULONG v = eg_rd32(hw, EVERGREEN_CUR_UPDATE);
    eg_wr32(hw, EVERGREEN_CUR_UPDATE,
            lock ? (v | EG_CURSOR_UPDATE_LOCK) : (v & ~EG_CURSOR_UPDATE_LOCK));
}

static void Show(struct EgBoard *board, BOOL on)
{
    struct EgHw *hw = &board->Hw;

    Lock(hw, TRUE);
    if (on) {
        eg_wr32(hw, EVERGREEN_CUR_SURFACE_ADDRESS_HIGH, 0);
        eg_wr32(hw, EVERGREEN_CUR_SURFACE_ADDRESS,
                hw->VramGpuBase + board->CursorOffset);
        eg_wr32(hw, EVERGREEN_CUR_CONTROL,
                EG_CURSOR_EN | EG_CURSOR_MODE(EG_CURSOR_24_8_PRE_MULT) |
                (4UL << 24) /* urgent 1/2 */);
    } else
        eg_wr32(hw, EVERGREEN_CUR_CONTROL, 0);
    Lock(hw, FALSE);
}

static void Upload(struct BoardInfo *bi)
{
    struct EgBoard *board = EgGetBoard(bi);
    const UWORD *source = (const UWORD *)bi->MouseImage;
    volatile ULONG *dst;
    UWORD displayHeight = bi->MouseHeight, displayWidth = bi->MouseWidth;
    UWORD sourceHeight, sourceWidth, headerWords, rowWords, y, x;
    BOOL hires, zoom;

    if (!board || !board->CursorReady)
        return;
    dst = (volatile ULONG *)(board->Hw.Vram + board->CursorOffset);
    if (displayHeight > 64) displayHeight = 64;
    if (displayWidth > 64) displayWidth = 64;
    hires = (bi->Flags & BIF_HIRESSPRITE) != 0;
    zoom = !hires && (bi->Flags & BIF_BIGSPRITE) != 0;
    sourceHeight = zoom ? (UWORD)((displayHeight + 1) / 2) : displayHeight;
    sourceWidth = zoom ? (UWORD)((displayWidth + 1) / 2) : displayWidth;
    if (sourceWidth > (hires ? HIRES_SOURCE_WIDTH : NORMAL_SOURCE_WIDTH))
        sourceWidth = hires ? HIRES_SOURCE_WIDTH : NORMAL_SOURCE_WIDTH;
    headerWords = hires ? 4 : 2;
    rowWords = hires ? 4 : 2;

    for (y = 0; y < 64; ++y) {
        ULONG plane0 = 0, plane1 = 0;
        UWORD sourceY = zoom ? (UWORD)(y / 2) : y;

        if (source && y < displayHeight && sourceY < sourceHeight) {
            const UWORD *row = source + headerWords + sourceY * rowWords;
            plane0 = (ULONG)row[0] << 16;
            plane1 = (ULONG)row[hires ? 2 : 1] << 16;
            if (hires) {
                plane0 |= row[1];
                plane1 |= row[3];
            }
        }
        for (x = 0; x < 64; ++x) {
            ULONG pixel = 0;
            if (x < displayWidth) {
                UWORD sourceX = zoom ? (UWORD)(x / 2) : x;
                ULONG bit = sourceX < sourceWidth ? (0x80000000UL >> sourceX) : 0;
                UWORD value = (UWORD)((plane0 & bit ? 1 : 0) | (plane1 & bit ? 2 : 0));
                if (value)
                    pixel = board->CursorColors[value - 1];
            }
            dst[y * 64 + x] = eg_swap32(pixel);
        }
    }
    (void)dst[64 * 64 - 1];
    eg_hdp_flush(&board->Hw);
}

static void Position(struct BoardInfo *bi)
{
    struct EgBoard *board = EgGetBoard(bi);
    LONG x, y, xo = 0, yo = 0;

    if (!board || !board->CursorReady)
        return;
    x = (LONG)bi->MouseX - bi->XOffset;
    y = (LONG)bi->MouseY - bi->YOffset;
    if (x < 0) { xo = -x > 63 ? 63 : -x; x = 0; }
    if (y < 0) { yo = -y > 63 ? 63 : -y; y = 0; }
    Lock(&board->Hw, TRUE);
    eg_wr32(&board->Hw, EVERGREEN_CUR_POSITION, ((ULONG)x << 16) | (ULONG)y);
    eg_wr32(&board->Hw, EVERGREEN_CUR_HOT_SPOT, ((ULONG)xo << 16) | (ULONG)yo);
    eg_wr32(&board->Hw, EVERGREEN_CUR_SIZE, (63UL << 16) | 63UL);
    Lock(&board->Hw, FALSE);
}

static BOOL ASM EgSetSprite(__REGA0(struct BoardInfo *bi), __REGD0(BOOL active),
                            __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);

    (void)format;
    if (!board || !board->CursorReady)
        return FALSE;
    board->CursorVisible = active ? 1 : 0;
    if (active)
        Position(bi);
    Show(board, active);
    return TRUE;
}

static void ASM EgSetSpritePosition(__REGA0(struct BoardInfo *bi),
                                    __REGD0(WORD x), __REGD1(WORD y),
                                    __REGD7(RGBFTYPE format))
{
    (void)x;
    (void)y;
    (void)format;
    Position(bi);
}

static void ASM EgSetSpriteImage(__REGA0(struct BoardInfo *bi),
                                 __REGD7(RGBFTYPE format))
{
    (void)format;
    Upload(bi);
    Position(bi);
}

static void ASM EgSetSpriteColor(__REGA0(struct BoardInfo *bi),
                                 __REGD0(UBYTE index), __REGD1(UBYTE red),
                                 __REGD2(UBYTE green), __REGD3(UBYTE blue),
                                 __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);

    (void)format;
    if (!board || index >= 3)
        return;
    board->CursorColors[index] = 0xff000000UL | ((ULONG)red << 16) |
                                 ((ULONG)green << 8) | blue;
    Upload(bi);
}

static BOOL ASM EgEnableSoftSprite(__REGA0(struct BoardInfo *bi),
                                   __REGD0(ULONG formatFlags),
                                   __REGA1(struct ModeInfo *mi))
{
    struct EgBoard *board = EgGetBoard(bi);

    (void)mi;
    return !board || !board->CursorReady ||
           (formatFlags & bi->SoftSpriteFlags) != 0;
}

void EgCursorRestore(struct BoardInfo *bi)
{
    struct EgBoard *board = EgGetBoard(bi);

    if (!board || !board->CursorReady)
        return;
    Position(bi);
    Show(board, board->CursorVisible);
}

BOOL EgInitCursor(struct BoardInfo *bi, ULONG cursorOffset)
{
    struct EgBoard *board = EgGetBoard(bi);

    if (!board || (cursorOffset & 0xfff))
        return FALSE;
    board->CursorOffset = cursorOffset;
    board->CursorColors[0] = 0xff000000UL;
    board->CursorColors[1] = 0xffffffffUL;
    board->CursorColors[2] = 0xff808080UL;
    board->CursorVisible = 0;
    board->CursorReady = 1;
    Upload(bi);
    Show(board, FALSE);

    bi->SetSprite = EgSetSprite;
    bi->SetSpritePosition = EgSetSpritePosition;
    bi->SetSpriteImage = EgSetSpriteImage;
    bi->SetSpriteColor = EgSetSpriteColor;
    bi->EnableSoftSprite = EgEnableSoftSprite;
    bi->SoftSpriteFlags = 0;
    bi->Flags |= BIF_HARDWARESPRITE;
    eg_log(&board->Hw, "evergreen: hardware cursor at %08lx\n",
           (unsigned long)cursorOffset);
    return TRUE;
}
