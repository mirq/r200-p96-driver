/*
 * Accelerated Picasso96 drawing hooks on the Evergreen 3D engine
 * (src/hw/eg_draw.c, after the X driver's EXA code).
 *
 * Pattern as in GeForce7200.chip: validate the RenderInfo; if the engine can
 * do it, put the operation in the ring and kick (no wait); otherwise wait
 * for the engine and call rtg.library's software routine. WaitBlitter waits
 * for a fence. Pens are raw pixel values in the screen's format, written as
 * 68k-native words/longs, exactly like the CPU writes them
 * (docs/04-endianness.md). A dead ring switches the board to software.
 */
#include <proto/exec.h>

#include "chip.h"
#include "eg_layout.h"
#include "eg_post.h"
#include "eg_regs.h"

static BOOL Surface(struct BoardInfo *bi, struct RenderInfo *ri,
                    RGBFTYPE format, struct EgSurf *s)
{
    struct EgBoard *board = EgGetBoard(bi);
    ULONG addr, off, rows;
    UBYTE bpp;

    if (!ri || !ri->Memory || !EgFormatInfo(board, format, &bpp, NULL))
        return FALSE;
    addr = (ULONG)ri->Memory;
    if (addr < (ULONG)bi->MemoryBase ||
        addr >= (ULONG)bi->MemoryBase + bi->MemorySize)
        return FALSE;
    if (ri->BytesPerRow <= 0 || ((ULONG)ri->BytesPerRow % (8UL * bpp)) ||
        ri->BytesPerRow > 0x7f00)
        return FALSE;
    off = addr - (ULONG)bi->MemoryBase;
    if (off % bpp)
        return FALSE;
    rows = (bi->MemorySize - off) / (ULONG)ri->BytesPerRow;
    s->Offset = off;
    s->BytesPerRow = (ULONG)ri->BytesPerRow;
    s->Width = (UWORD)((ULONG)ri->BytesPerRow / bpp);
    s->Height = (UWORD)(rows > 16384 ? 16384 : rows);
    s->Bpp = bpp;
    return TRUE;
}

static BOOL Ready(struct EgBoard *board)
{
    if (!board || !board->AccelReady)
        return FALSE;
    if (board->Cp.Dead) {
        eg_log(&board->Hw, "evergreen: ring dead, acceleration off\n");
        board->AccelReady = 0;
        return FALSE;
    }
    return TRUE;
}

/* The engine is shared with a 3D client (eg3d.c): 2D hooks only use the
 * ring while they hold EngineLock (AttemptSemaphore: never block inside
 * rtg.library); without it they draw in software. */
static BOOL Take(struct BoardInfo *bi, struct EgBoard *board)
{
    struct ExecBase *SysBase = bi->ExecBase;
    return Ready(board) && AttemptSemaphore(&board->EngineLock);
}

static void Give(struct BoardInfo *bi, struct EgBoard *board)
{
    struct ExecBase *SysBase = bi->ExecBase;
    ReleaseSemaphore(&board->EngineLock);
}

/* the engine must be idle before the CPU touches VRAM */
void EgIdle(struct EgBoard *board)
{
    struct ExecBase *SysBase = *(struct ExecBase **)4UL;

    if (!board || !board->AccelPending)
        return;
    if (AttemptSemaphore(&board->EngineLock)) {
        if (!eg_cp_idle(&board->Cp)) {
            eg_log(&board->Hw, "evergreen: engine timeout, acceleration off\n");
            board->AccelReady = 0;
        }
        board->AccelPending = 0;
        ReleaseSemaphore(&board->EngineLock);
    } else {
        /* a 3D client owns the ring: poll for idle without touching it */
        ULONG i;
        for (i = 0; i < 20000UL; ++i) {
            if (eg_fast_rd32(&board->Hw, CP_RB_RPTR) ==
                    (board->Cp.Committed & (board->Cp.RingDw - 1)) &&
                !(eg_fast_rd32(&board->Hw, GRBM_STATUS) & GRBM_GUI_ACTIVE))
                break;
            eg_delay(&board->Hw, 100);
        }
        eg_hdp_flush(&board->Hw);
    }
}

static BOOL Small(struct EgBoard *board, WORD w, WORD h, UBYTE bpp)
{
    /* tiny areas are cheaper for the CPU than ~200 command dwords */
    return (ULONG)w * (ULONG)h * bpp < board->Opt.SmallFill;
}

static void ASM EgFillRect(__REGA0(struct BoardInfo *bi),
                           __REGA1(struct RenderInfo *ri), __REGD0(WORD x),
                           __REGD1(WORD y), __REGD2(WORD w), __REGD3(WORD h),
                           __REGD4(ULONG pen), __REGD5(UBYTE mask),
                           __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    struct EgSurf s;

    if (Take(bi, board)) {
        if (Surface(bi, ri, format, &s) && (mask == 0xff || s.Bpp != 1) &&
            !Small(board, w, h, s.Bpp) &&
            eg_draw_fill(&board->Draw, &s, x, y, w, h, pen, 0xCC)) {
            board->AccelPending = 1;
            board->HwFills++;
            if (board->InSoftware || board->Opt.Sync)
                EgIdle(board);
            Give(bi, board);
            return;
        }
        Give(bi, board);
    }
    EgIdle(board);
    if (board)
        board->SwFills++;
    bi->FillRectDefault(bi, ri, x, y, w, h, pen, mask, format);
}

static void ASM EgInvertRect(__REGA0(struct BoardInfo *bi),
                             __REGA1(struct RenderInfo *ri), __REGD0(WORD x),
                             __REGD1(WORD y), __REGD2(WORD w), __REGD3(WORD h),
                             __REGD4(UBYTE mask), __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    struct EgSurf s;

    if (Take(bi, board)) {
        if (Surface(bi, ri, format, &s) && (mask == 0xff || s.Bpp != 1) &&
            eg_draw_fill(&board->Draw, &s, x, y, w, h, 0, 0x55)) {
            board->AccelPending = 1;
            board->HwFills++;
            if (board->InSoftware || board->Opt.Sync)
                EgIdle(board);
            Give(bi, board);
            return;
        }
        Give(bi, board);
    }
    EgIdle(board);
    bi->InvertRectDefault(bi, ri, x, y, w, h, mask, format);
}

static void ASM EgBlitRect(__REGA0(struct BoardInfo *bi),
                           __REGA1(struct RenderInfo *ri), __REGD0(WORD sx),
                           __REGD1(WORD sy), __REGD2(WORD dx), __REGD3(WORD dy),
                           __REGD4(WORD w), __REGD5(WORD h), __REGD6(UBYTE mask),
                           __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    struct EgSurf s;

    if (Take(bi, board)) {
        if (Surface(bi, ri, format, &s) && (mask == 0xff || s.Bpp != 1) &&
            eg_draw_copy(&board->Draw, &s, sx, sy, &s, dx, dy, w, h, 0xCC)) {
            board->AccelPending = 1;
            board->HwBlits++;
            if (board->InSoftware || board->Opt.Sync)
                EgIdle(board);
            Give(bi, board);
            return;
        }
        Give(bi, board);
    }
    EgIdle(board);
    if (board)
        board->SwBlits++;
    bi->BlitRectDefault(bi, ri, sx, sy, dx, dy, w, h, mask, format);
}

static void ASM EgBlitRectNoMaskComplete(__REGA0(struct BoardInfo *bi),
                                         __REGA1(struct RenderInfo *sri),
                                         __REGA2(struct RenderInfo *dri),
                                         __REGD0(WORD sx), __REGD1(WORD sy),
                                         __REGD2(WORD dx), __REGD3(WORD dy),
                                         __REGD4(WORD w), __REGD5(WORD h),
                                         __REGD6(UBYTE opCode),
                                         __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    struct EgSurf src, dst;

    if (Take(bi, board)) {
        if (Surface(bi, sri, format, &src) && Surface(bi, dri, format, &dst) &&
            eg_draw_copy(&board->Draw, &src, sx, sy, &dst, dx, dy, w, h,
                         eg_minterm_rop3(opCode))) {
            board->AccelPending = 1;
            board->HwBlits++;
            if (board->InSoftware || board->Opt.Sync)
                EgIdle(board);
            Give(bi, board);
            return;
        }
        Give(bi, board);
    }
    EgIdle(board);
    if (board)
        board->SwBlits++;
    bi->BlitRectNoMaskCompleteDefault(bi, sri, dri, sx, sy, dx, dy, w, h,
                                      opCode, format);
}

/*
 * Software routines rtg.library runs itself (templates, patterns, lines,
 * planar conversion) may call FillRect and friends and then write pixels
 * with the CPU straight away. While one runs, every engine operation waits
 * for completion, so the CPU never races the engine (seen as a wiped JAM2
 * template background, 2026-11-21).
 */
#define SOFTWARE_ENTER(board) do { EgIdle(board); if (board) board->InSoftware = 1; } while (0)
#define SOFTWARE_LEAVE(board) do { if (board) board->InSoftware = 0; } while (0)

static void ASM EgBlitTemplate(__REGA0(struct BoardInfo *bi),
                               __REGA1(struct RenderInfo *ri),
                               __REGA2(struct Template *t), __REGD0(WORD x),
                               __REGD1(WORD y), __REGD2(WORD w), __REGD3(WORD h),
                               __REGD4(UBYTE mask), __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    SOFTWARE_ENTER(board);
    bi->BlitTemplateDefault(bi, ri, t, x, y, w, h, mask, format);
    SOFTWARE_LEAVE(board);
}

static void ASM EgBlitPattern(__REGA0(struct BoardInfo *bi),
                              __REGA1(struct RenderInfo *ri),
                              __REGA2(struct Pattern *p), __REGD0(WORD x),
                              __REGD1(WORD y), __REGD2(WORD w), __REGD3(WORD h),
                              __REGD4(UBYTE mask), __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    SOFTWARE_ENTER(board);
    bi->BlitPatternDefault(bi, ri, p, x, y, w, h, mask, format);
    SOFTWARE_LEAVE(board);
}

static void ASM EgDrawLine(__REGA0(struct BoardInfo *bi),
                           __REGA1(struct RenderInfo *ri), __REGA2(struct Line *l),
                           __REGD0(UBYTE mask), __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    SOFTWARE_ENTER(board);
    bi->DrawLineDefault(bi, ri, l, mask, format);
    SOFTWARE_LEAVE(board);
}

static void ASM EgBlitPlanar2Chunky(__REGA0(struct BoardInfo *bi),
                                    __REGA1(struct BitMap *bm),
                                    __REGA2(struct RenderInfo *ri),
                                    __REGD0(SHORT sx), __REGD1(SHORT sy),
                                    __REGD2(SHORT dx), __REGD3(SHORT dy),
                                    __REGD4(SHORT w), __REGD5(SHORT h),
                                    __REGD6(UBYTE minterm), __REGD7(UBYTE mask))
{
    struct EgBoard *board = EgGetBoard(bi);
    SOFTWARE_ENTER(board);
    bi->BlitPlanar2ChunkyDefault(bi, bm, ri, sx, sy, dx, dy, w, h, minterm, mask);
    SOFTWARE_LEAVE(board);
}

static void ASM EgBlitPlanar2Direct(__REGA0(struct BoardInfo *bi),
                                    __REGA1(struct BitMap *bm),
                                    __REGA2(struct RenderInfo *ri),
                                    __REGA3(struct ColorIndexMapping *cim),
                                    __REGD0(SHORT sx), __REGD1(SHORT sy),
                                    __REGD2(SHORT dx), __REGD3(SHORT dy),
                                    __REGD4(SHORT w), __REGD5(SHORT h),
                                    __REGD6(UBYTE minterm), __REGD7(UBYTE mask))
{
    struct EgBoard *board = EgGetBoard(bi);
    SOFTWARE_ENTER(board);
    bi->BlitPlanar2DirectDefault(bi, bm, ri, cim, sx, sy, dx, dy, w, h, minterm, mask);
    SOFTWARE_LEAVE(board);
}

static void ASM EgWaitBlitter(__REGA0(struct BoardInfo *bi))
{
    EgIdle(EgGetBoard(bi));
}

static BOOL ASM EgFreeCardMemHook(__REGA0(struct BoardInfo *bi), __REGA1(APTR mem))
{
    /* memory about to be reused: the engine may still be drawing into it */
    struct EgBoard *board = EgGetBoard(bi);
    EgIdle(board);
    return board && board->FreeCardMemDefault ? board->FreeCardMemDefault(bi, mem)
                                              : FALSE;
}

BOOL EgInitAcceleration(struct BoardInfo *bi)
{
    struct EgBoard *board = EgGetBoard(bi);
    struct EgHw *hw = &board->Hw;
    ULONG priv = board->PrivOffset;

    eg_gfx_reset(hw);
    eg_gpu_init(hw);
    if (!eg_cp_init(&board->Cp, hw, priv + EG_PRIV_RING, EG_RING_SIZE,
                    priv + EG_PRIV_FENCE) ||
        !eg_draw_init(&board->Draw, hw, &board->Cp, priv + EG_PRIV_SHADERS,
                      priv + EG_PRIV_STREAM, EG_STREAM_SIZE,
                      EG_GPU_TEMP(hw->ApertureSize), EG_GPU_TEMP_SIZE)) {
        eg_log(hw, "evergreen: command processor failed, no acceleration\n");
        return FALSE;
    }
    board->AccelReady = 1;
    board->AccelPending = 0;
    board->FreeCardMemDefault = bi->FreeCardMem;
    bi->FreeCardMem = EgFreeCardMemHook;
    bi->FillRect = EgFillRect;
    bi->InvertRect = EgInvertRect;
    bi->BlitRect = EgBlitRect;
    bi->BlitRectNoMaskComplete = EgBlitRectNoMaskComplete;
    bi->WaitBlitter = EgWaitBlitter;
    bi->BlitTemplate = EgBlitTemplate;
    bi->BlitPattern = EgBlitPattern;
    bi->DrawLine = EgDrawLine;
    bi->BlitPlanar2Chunky = EgBlitPlanar2Chunky;
    bi->BlitPlanar2Direct = EgBlitPlanar2Direct;
    bi->Flags |= BIF_BLITTER;
    eg_log(hw, "evergreen: acceleration on (3D engine, ring at %08lx)\n",
           (unsigned long)(priv + EG_PRIV_RING));
    return TRUE;
}
