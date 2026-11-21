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
#include <graphics/rastport.h>   /* JAM2, COMPLEMENT, INVERSVID */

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

/*
 * Text and other 1-bit templates through the same expansion as the planar
 * path: the template rows go up as a 1-bit texture (bit-reversed, 64-byte
 * pitch), the shader picks fg/bg or kills the pixel. JAM1 = transparent,
 * JAM2 = opaque, COMPLEMENT = transparent XOR with all ones (RGB only at
 * 32 bits, as rtg.library), INVERSVID inverts the bits on upload. A partial
 * plane mask at 8 bits stays in software (no per-bit write mask).
 */
static BOOL TemplateDraw(struct BoardInfo *bi, struct EgBoard *board,
                         const struct EgSurf *s, const struct Template *t,
                         WORD x, WORD y, WORD w, WORD h)
{
    ULONG lo = (ULONG)bi->MemoryBase, hi = lo + bi->MemorySize;
    ULONG mem = (ULONG)t->Memory, off = t->XOffset, nb, pitch, band, gpu;
    UBYTE mode = t->DrawMode, flip = (mode & INVERSVID) ? 0xff : 0;
    ULONG fg = t->FgPen, bg = t->BgPen, rop = 0xCC;
    BOOL transparent = !(mode & JAM2);
    WORD y0;

    if (!mem || (mem >= lo && mem < hi) || t->BytesPerRow <= 0 || w <= 0 || h <= 0)
        return FALSE;
    if (mode & COMPLEMENT) {
        transparent = TRUE;
        rop = 0x66;                                   /* S ^ D */
        fg = s->Bpp == 1 ? 0xff : s->Bpp == 2 ? 0xffff : 0x00ffffffUL;
        bg = 0;
    }
    mem += off >> 3;
    off &= 7;
    nb = (off + (UWORD)w + 7) >> 3;
    pitch = (nb + 63) & ~63UL;
    band = 65536UL / pitch;
    for (y0 = 0; y0 < h; y0 += (WORD)band) {
        WORD bh = (WORD)((ULONG)(h - y0) < band ? (ULONG)(h - y0) : band), r;
        volatile ULONG *m = (volatile ULONG *)eg_draw_upload(&board->Draw,
                                                             pitch * (ULONG)bh, &gpu);
        if (!m)
            return FALSE;
        for (r = 0; r < bh; ++r) {
            const UBYTE *src = (const UBYTE *)mem + (ULONG)(y0 + r) * (UWORD)t->BytesPerRow;
            volatile ULONG *d = m + (ULONG)r * (pitch >> 2);
            ULONG i;
            for (i = 0; i < nb; i += 4) {
                ULONG v = 0, b;
                for (b = 0; b < 4; ++b)
                    v = (v << 8) | (i + b < nb ? eg_bitrev[(UBYTE)(src[i + b] ^ flip)] : 0);
                d[i >> 2] = v;
            }
        }
        if (!eg_draw_expand(&board->Draw, s, x, (WORD)(y + y0), w, bh, gpu, pitch * 8,
                            off + (UWORD)w, (ULONG)bh, (WORD)off, 0, fg, bg,
                            transparent, (UBYTE)rop))
            return FALSE;
    }
    return TRUE;
}

static void ASM EgBlitTemplate(__REGA0(struct BoardInfo *bi),
                               __REGA1(struct RenderInfo *ri),
                               __REGA2(struct Template *t), __REGD0(WORD x),
                               __REGD1(WORD y), __REGD2(WORD w), __REGD3(WORD h),
                               __REGD4(UBYTE mask), __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    struct EgSurf s;

    /* measured 2026-11-21, ticks per 4096 calls, software -> engine:
     * 8x8 JAM2 14 -> 48, 64x8 JAM2 88 -> 54, "P96Speed" JAM1 50 -> 64.
     * An engine operation costs ~260 us fixed; rtg.library ~0.84 us/pixel
     * for JAM2, ~0.45 for JAM1: the engine from 384 / 1024 pixels */
    if (board && t && !board->Opt.NoTemplate &&
        (ULONG)w * (ULONG)h >= (((t->DrawMode & (JAM2 | COMPLEMENT)) == JAM2) ? 384UL : 1024UL) &&
        Take(bi, board)) {
        board->AccelPending = 1;
        if (Surface(bi, ri, format, &s) && (mask == 0xff || s.Bpp != 1) &&
            TemplateDraw(bi, board, &s, t, x, y, w, h)) {
            board->HwTemplates++;
            if (board->InSoftware || board->Opt.Sync)
                EgIdle(board);
            Give(bi, board);
            return;
        }
        Give(bi, board);
    }
    if (board)
        board->SwTemplates++;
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

/*
 * Planar bitmaps onto the RTG screen (HippoPlayer's scopes, planar windows):
 * the engine expands 1-bit data (FMT_1 texture, eg_draw_expand), so only the
 * bits cross the bus - a 330x64 plane is 64 rows of 64 bytes instead of
 * 21 KB (8-bit) or 84 KB (32-bit) of pixels. After Radeon9200.chip's planar
 * path; the 3D engine has no per-bit write mask, so at 8 bits a plane is
 * merged with ROPs: one AND fill clears the written bits, each data plane is
 * ORed in (fg = its bit, bg = 0), all-ones planes are ORed with one fill.
 * Direct targets: pixel = Colors[index]; one opaque pass for the first data
 * plane, then a transparent pass per further bit combination (at most 3 data
 * planes, as Radeon9200.chip). Only the copy minterm; planes in VRAM, 4+ data
 * planes on direct screens and anything the engine cannot place go to
 * rtg.library's routine.
 */
#define PLANAR_COPY 0x0c
#define PLANE_ZERO  0
#define PLANE_ONES  1
#define PLANE_DATA  2

struct Planar {
    const UBYTE *Row[8];       /* byte holding sx in row sy */
    UBYTE Class[8];
    ULONG Bpr;
    UWORD BitOff;
    UBYTE Depth, Pad;
};

static BOOL PlanarSource(struct BoardInfo *bi, struct BitMap *bm, WORD sx, WORD sy,
                         WORD w, WORD h, struct Planar *p)
{
    ULONG k, lo = (ULONG)bi->MemoryBase, hi = lo + bi->MemorySize;

    if (!bm || w <= 0 || h <= 0 || sx < 0 || sy < 0 || !bm->BytesPerRow ||
        bm->Depth > 8 || (ULONG)sx + (UWORD)w > (ULONG)bm->BytesPerRow * 8UL ||
        (ULONG)sy + (UWORD)h > bm->Rows)
        return FALSE;
    p->Bpr = bm->BytesPerRow;
    p->BitOff = (UWORD)(sx & 7);
    p->Depth = bm->Depth;
    for (k = 0; k < bm->Depth; ++k) {
        PLANEPTR d = bm->Planes[k];
        p->Row[k] = NULL;
        if (!d)
            p->Class[k] = PLANE_ZERO;
        else if (d == (PLANEPTR)~0UL)
            p->Class[k] = PLANE_ONES;
        else {
            /* rows in VRAM would be read back through the aperture */
            if ((ULONG)d >= lo && (ULONG)d < hi)
                return FALSE;
            p->Class[k] = PLANE_DATA;
            p->Row[k] = (const UBYTE *)d + (ULONG)sy * p->Bpr + ((ULONG)sx >> 3);
        }
    }
    return TRUE;
}

/* Upload the AND of the planes in `and` and the complements of those in
 * `andNot` (bit-reversed for the texture unit) and expand it; in row bands
 * that fit the stream area. */
static BOOL PlanarPass(struct EgBoard *board, const struct EgSurf *s,
                       const struct Planar *p, UBYTE and, UBYTE andNot,
                       WORD dx, WORD dy, WORD w, WORD h, ULONG fg, ULONG bg,
                       BOOL transparent, UBYTE rop3)
{
    const UBYTE *rows[8];
    UBYTE inv[8];
    ULONG n = 0, k, nb, pitch, band, gpu;
    WORD y0;

    for (k = 0; k < p->Depth; ++k)
        if ((and | andNot) & (1U << k)) {
            if (p->Class[k] != PLANE_DATA)
                return FALSE;
            rows[n] = p->Row[k];
            inv[n] = (UBYTE)((andNot >> k) & 1);
            ++n;
        }
    if (!n)
        return FALSE;
    nb = ((ULONG)p->BitOff + (UWORD)w + 7) >> 3;      /* bytes per row used */
    pitch = (nb + 63) & ~63UL;                          /* 512-bit pitch */
    band = 65536UL / pitch;
    if (band > 8192)
        band = 8192;
    for (y0 = 0; y0 < h; y0 += (WORD)band) {
        WORD bh = (WORD)((ULONG)(h - y0) < band ? (ULONG)(h - y0) : band);
        volatile ULONG *m = (volatile ULONG *)eg_draw_upload(&board->Draw,
                                                             pitch * (ULONG)bh, &gpu);
        WORD y;
        if (!m)
            return FALSE;
        for (y = 0; y < bh; ++y) {
            const UBYTE *src[8];
            volatile ULONG *d = m + (ULONG)y * (pitch >> 2);
            ULONG i;
            for (k = 0; k < n; ++k)
                src[k] = rows[k] + (ULONG)(y0 + y) * p->Bpr;
            for (i = 0; i < nb; i += 4) {
                ULONG v = 0, b;
                for (b = 0; b < 4; ++b) {
                    UBYTE c = 0xff;
                    if (i + b < nb)
                        for (k = 0; k < n; ++k)
                            c &= inv[k] ? (UBYTE)~src[k][i + b] : src[k][i + b];
                    else
                        c = 0;
                    v = (v << 8) | eg_bitrev[c];
                }
                d[i >> 2] = v;
            }
        }
        if (!eg_draw_expand(&board->Draw, s, dx, (WORD)(dy + y0), w, bh, gpu,
                            pitch * 8, p->BitOff + (UWORD)w, (ULONG)bh,
                            (WORD)p->BitOff, 0, fg, bg, transparent, rop3))
            return FALSE;
    }
    return TRUE;
}

static BOOL PlanarChunky(struct EgBoard *board, const struct EgSurf *s,
                         const struct Planar *p, WORD dx, WORD dy, WORD w, WORD h,
                         UBYTE mask)
{
    UBYTE write = (UBYTE)(mask & ((1U << p->Depth) - 1U)), data = 0, ones = 0;
    ULONG k;

    if (!write)
        return TRUE;
    for (k = 0; k < p->Depth; ++k) {
        UBYTE bit = (UBYTE)(1U << k);
        if (!(write & bit))
            continue;
        if (p->Class[k] == PLANE_ONES)
            ones |= bit;
        else if (p->Class[k] == PLANE_DATA)
            data |= bit;
    }
    /* clear every written bit (zero planes stay cleared), then OR in */
    if (!eg_draw_fill(&board->Draw, s, dx, dy, w, h, (UBYTE)~write, 0x88))
        return FALSE;
    for (k = 0; k < p->Depth; ++k) {
        UBYTE bit = (UBYTE)(1U << k);
        if ((data & bit) &&
            !PlanarPass(board, s, p, bit, 0, dx, dy, w, h, bit, 0, FALSE, 0xEE))
            return FALSE;
    }
    if (ones && !eg_draw_fill(&board->Draw, s, dx, dy, w, h, ones, 0xEE))
        return FALSE;
    return TRUE;
}

static BOOL PlanarDirect(struct EgBoard *board, const struct EgSurf *s,
                         const struct Planar *p, const struct ColorIndexMapping *cim,
                         WORD dx, WORD dy, WORD w, WORD h, UBYTE mask)
{
    UBYTE konst = 0, data = 0, first, sub;
    ULONG k, n = 0;

    for (k = 0; k < p->Depth; ++k) {
        UBYTE bit = (UBYTE)(1U << k);
        if (!(mask & bit))
            continue;
        if (p->Class[k] == PLANE_ONES)
            konst |= bit;
        else if (p->Class[k] == PLANE_DATA) {
            data |= bit;
            ++n;
        }
    }
    if (n > 3)
        return FALSE;
    if (!data)
        return eg_draw_fill(&board->Draw, s, dx, dy, w, h, cim->Colors[konst], 0xCC);
    first = (UBYTE)(data & (UBYTE)(0U - data));
    if (!PlanarPass(board, s, p, first, 0, dx, dy, w, h, cim->Colors[konst | first],
                    cim->Colors[konst], FALSE, 0xCC))
        return FALSE;
    for (sub = data; sub; sub = (UBYTE)((sub - 1U) & data)) {
        ULONG painted, color;
        if (!(sub & ~first))
            continue;                   /* {first} alone: drawn by the first pass */
        painted = (sub & first) ? cim->Colors[konst | first] : cim->Colors[konst];
        color = cim->Colors[konst | sub];
        if (color == painted)
            continue;
        if (!PlanarPass(board, s, p, sub, (UBYTE)(data & ~sub), dx, dy, w, h,
                        color, 0, TRUE, 0xCC))
            return FALSE;
    }
    return TRUE;
}

/* Copy the band's data-plane rows into Fast RAM once (long reads from chip
 * RAM through CopyMem), then run every pass of the band from there. */
static BOOL PlanarBands(struct BoardInfo *bi, struct EgBoard *board,
                        const struct EgSurf *s, const struct Planar *p,
                        const struct ColorIndexMapping *cim, WORD dx, WORD dy,
                        WORD w, WORD h, UBYTE mask)
{
    struct ExecBase *SysBase = bi->ExecBase;
    ULONG nb = ((ULONG)p->BitOff + (UWORD)w + 7) >> 3, nd = 0, k, band;
    WORD y0;

    for (k = 0; k < p->Depth; ++k)
        if (p->Class[k] == PLANE_DATA && (mask & (1U << k)))
            ++nd;
    /* measured 2026-11-21, 330x64 through a window (ms, software -> engine):
     * 8-bit 18.4 -> 3.7 (1 plane) ... 24.9 -> 15.3 (5), 17.8 -> 24.0 (8);
     * 16-bit 23.4 -> 3.1 (1), 25.3 -> 9.7 (2), 26.6 -> 26.4 (3: 7 passes) */
    if (!board->PlanarBuf || nd > (cim ? 2UL : 5UL))
        return FALSE;
    band = nd ? board->PlanarBufSize / (nd * nb) : (ULONG)h;
    if (band > 1024)
        band = 1024;                    /* keeps each upload small */
    if (!band)
        return FALSE;
    for (y0 = 0; y0 < h; y0 += (WORD)band) {
        WORD bh = (WORD)((ULONG)(h - y0) < band ? (ULONG)(h - y0) : band);
        struct Planar q = *p;
        UBYTE *buf = board->PlanarBuf;
        WORD y;
        q.Bpr = nb;
        for (k = 0; k < p->Depth; ++k) {
            if (p->Class[k] != PLANE_DATA)
                continue;
            if (!(mask & (1U << k))) {
                q.Class[k] = PLANE_ZERO;      /* not read by any pass */
                continue;
            }
            for (y = 0; y < bh; ++y)
                CopyMem((APTR)(p->Row[k] + (ULONG)(y0 + y) * p->Bpr),
                        buf + (ULONG)y * nb, nb);
            q.Row[k] = buf;
            buf += (ULONG)bh * nb;
        }
        if (cim ? !PlanarDirect(board, s, &q, cim, dx, (WORD)(dy + y0), w, bh, mask)
                : !PlanarChunky(board, s, &q, dx, (WORD)(dy + y0), w, bh, mask))
            return FALSE;
    }
    return TRUE;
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
    struct EgSurf s;
    struct Planar p;

    if (board && !board->Opt.NoPlanar && minterm == PLANAR_COPY &&
        PlanarSource(bi, bm, sx, sy, w, h, &p) && Take(bi, board)) {
        board->AccelPending = 1;    /* a partial attempt is waited for */
        if (Surface(bi, ri, RGBFB_CLUT, &s) && s.Bpp == 1 &&
            PlanarBands(bi, board, &s, &p, NULL, dx, dy, w, h, mask)) {
            board->AccelPending = 1;
            board->HwPlanar++;
            if (board->InSoftware || board->Opt.Sync)
                EgIdle(board);
            Give(bi, board);
            return;
        }
        Give(bi, board);
    }
    if (board)
        board->SwPlanar++;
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
    struct EgSurf s;
    struct Planar p;

    if (board && !board->Opt.NoPlanar && cim && minterm == PLANAR_COPY && ri &&
        PlanarSource(bi, bm, sx, sy, w, h, &p) && Take(bi, board)) {
        board->AccelPending = 1;    /* a partial attempt is waited for */
        if (Surface(bi, ri, ri->RGBFormat, &s) && s.Bpp != 1 &&
            PlanarBands(bi, board, &s, &p, cim, dx, dy, w, h, mask)) {
            board->AccelPending = 1;
            board->HwPlanar++;
            if (board->InSoftware || board->Opt.Sync)
                EgIdle(board);
            Give(bi, board);
            return;
        }
        Give(bi, board);
    }
    if (board)
        board->SwPlanar++;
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
    if (!board->PlanarBuf) {
        struct ExecBase *SysBase = bi->ExecBase;
        board->PlanarBufSize = 65536;
        board->PlanarBuf = AllocMem(board->PlanarBufSize, MEMF_FAST | MEMF_PUBLIC);
        if (!board->PlanarBuf)
            board->PlanarBuf = AllocMem(board->PlanarBufSize, MEMF_ANY | MEMF_PUBLIC);
    }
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
