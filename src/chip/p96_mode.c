/*
 * Picasso96 display hooks for Evergreen.chip, on top of src/hw/eg_mode.c.
 * Structure follows GeForce7200.chip (clock ladder, display state gating,
 * format kept in step from SetGC/SetPanning/SetDAC, startup screen).
 *
 * Pixel formats: by default the big-endian ones (CLUT, R5G6B5, R5G5B5,
 * A8R8G8B8): the 68k and rtg.library write native words/longs and the CRTC
 * swaps while fetching (docs/04-endianness.md). PCFORMATS=YES offers the
 * little-endian ones instead.
 */
#include <exec/memory.h>
#include <proto/exec.h>

#include "chip.h"
#include "eg_post.h"

#define CLOCK_MIN_KHZ  12000UL
#define CLOCK_STEP_KHZ 250UL

#define FORMATS_BE (RGBFF_CLUT | RGBFF_R5G6B5 | RGBFF_R5G5B5 | RGBFF_A8R8G8B8)
#define FORMATS_PC (RGBFF_CLUT | RGBFF_R5G6B5PC | RGBFF_R5G5B5PC | RGBFF_B8G8R8A8)

ULONG EgFormats(const struct EgBoard *board)
{
    return board && board->Opt.PcFormats ? FORMATS_PC : FORMATS_BE;
}

BOOL EgFormatInfo(const struct EgBoard *board, RGBFTYPE format, UBYTE *bpp,
                  ULONG *egfmt)
{
    UBYTE b;
    ULONG f;

    switch (format) {
    case RGBFB_CLUT: b = 1; f = EG_FMT_CLUT8; break;
    case RGBFB_R5G6B5: b = 2; f = EG_FMT_RGB565_BE; break;
    case RGBFB_R5G5B5: b = 2; f = EG_FMT_RGB555_BE; break;
    case RGBFB_A8R8G8B8: b = 4; f = EG_FMT_ARGB8888_BE; break;
    case RGBFB_R5G6B5PC: b = 2; f = EG_FMT_RGB565_LE; break;
    case RGBFB_R5G5B5PC: b = 2; f = EG_FMT_RGB555_LE; break;
    case RGBFB_B8G8R8A8: b = 4; f = EG_FMT_BGRA8888_LE; break;
    default: return FALSE;
    }
    if (!(EgFormats(board) & (1UL << format)))
        return FALSE;
    if (bpp) *bpp = b;
    if (egfmt) *egfmt = f;
    return TRUE;
}

static ULONG Pitch(UWORD width, UBYTE bpp)
{
    /* 256-byte rows: render target, texture and scanout bases stay aligned */
    return ((ULONG)width * bpp + 255UL) & ~255UL;
}

static void LoadPalette(struct BoardInfo *bi, UWORD start, UWORD count)
{
    struct EgBoard *board = EgGetBoard(bi);
    UBYTE rgb[3 * 16];
    UWORD i, n;

    while (count) {
        n = count > 16 ? 16 : count;
        for (i = 0; i < n; ++i) {
            rgb[i * 3 + 0] = bi->CLUT[start + i].Red;
            rgb[i * 3 + 1] = bi->CLUT[start + i].Green;
            rgb[i * 3 + 2] = bi->CLUT[start + i].Blue;
        }
        eg_lut_set(&board->Hw, 0, start, n, rgb);
        start += n;
        count -= n;
    }
}

/* Scanout surface and palette for the screen being shown. rtg.library does
 * not always call SetDAC (GeForce7200.chip lesson), so this also runs from
 * SetGC and SetPanning; registers change only when something differs. */
static void Scanout(struct BoardInfo *bi, RGBFTYPE format, ULONG base,
                    ULONG pitch, BOOL force)
{
    struct EgBoard *board = EgGetBoard(bi);
    UBYTE bpp;
    ULONG fmt;
    UWORD h = board->Timing.VDisp ? board->Timing.VDisp : 480;

    if (!EgFormatInfo(board, format, &bpp, &fmt))
        return;
    if (!force && fmt == board->Format && base == board->ScanBase &&
        pitch == board->Pitch)
        return;
    eg_scanout(&board->Hw, 0, base, pitch / bpp, fmt,
               board->Timing.HDisp ? board->Timing.HDisp : 640, h);
    if (fmt != board->Format) {
        if (fmt == EG_FMT_CLUT8)
            LoadPalette(bi, 0, 256);
        else
            eg_lut_linear(&board->Hw, 0);
    }
    board->Format = fmt;
    board->Bpp = bpp;
    board->ScanBase = base;
    board->Pitch = pitch;
}

static BOOL TimingFromMode(const struct ModeInfo *mi, struct EgTiming *t)
{
    if (!mi || (mi->Flags & (GMF_INTERLACE | GMF_DOUBLECLOCK)))
        return FALSE;
    t->ClockKHz = (mi->PixelClock + 500UL) / 1000UL;
    t->HDisp = mi->Width;
    t->HSyncStart = (UWORD)(mi->Width + mi->HorSyncStart);
    t->HSyncEnd = (UWORD)(t->HSyncStart + mi->HorSyncSize);
    t->HTotal = mi->HorTotal;
    t->VDisp = mi->Height;
    t->VSyncStart = (UWORD)(mi->Height + mi->VerSyncStart);
    t->VSyncEnd = (UWORD)(t->VSyncStart + mi->VerSyncSize);
    t->VTotal = mi->VerTotal;
    t->Flags = 0;
    if (mi->Flags & GMF_HPOLARITY)
        t->Flags |= EG_SYNC_NH;
    if (mi->Flags & GMF_VPOLARITY)
        t->Flags |= EG_SYNC_NV;
    if (mi->Flags & GMF_DOUBLESCAN)
        t->Flags |= EG_DBLSCAN;
    return t->HDisp >= 64 && t->VDisp >= 64 && t->HTotal > t->HSyncEnd &&
           t->VTotal > t->VSyncEnd && t->HTotal <= 8192 && t->VTotal <= 8192 &&
           t->ClockKHz >= 10000;
}

void EgApplyDisplayState(struct BoardInfo *bi)
{
    struct EgBoard *board = EgGetBoard(bi);
    BOOL on;

    if (!board || !board->ModeSet)
        return;
    on = board->TimingValid && board->DisplayOn && board->SwitchOn &&
         board->Dpms == DPMS_ON;
    eg_dpms(&board->Hw, &board->Disp, on);
}

/* ---- hooks ------------------------------------------------------------- */

static void ASM EgSetGC(__REGA0(struct BoardInfo *bi),
                        __REGA1(struct ModeInfo *mi), __REGD0(BOOL border))
{
    struct EgBoard *board = EgGetBoard(bi);
    struct EgTiming t;
    UBYTE bpp = 1;
    ULONG fmt = EG_FMT_CLUT8;

    (void)border;
    if (!board)
        return;
    board->TimingValid = 0;
    if (!TimingFromMode(mi, &t) || t.ClockKHz > board->Opt.MaxClockKHz) {
        EgApplyDisplayState(bi);
        return;
    }
    if (board->AccelReady)
        EgIdle(board);
    (void)EgFormatInfo(board, bi->RGBFormat, &bpp, &fmt);
    if (board->Format != ~0UL)
        fmt = board->Format;
    board->Timing = t;
    if (eg_mode_set(&board->Hw, &board->Disp, 0, board->Conn, &t,
                    board->ScanBase, board->Pitch ? board->Pitch / eg_fmt_bpp(fmt)
                                                  : Pitch(t.HDisp, (UBYTE)eg_fmt_bpp(fmt)) / eg_fmt_bpp(fmt),
                    fmt, FALSE)) {
        board->TimingValid = 1;
        board->ModeSet = 1;
        board->VisibleHeight = t.VDisp;
    }
    bi->ModeInfo = mi;
    board->Format = ~0UL;   /* the mode set rewrote the surface: re-apply */
    Scanout(bi, bi->RGBFormat, board->ScanBase,
            board->Pitch ? board->Pitch : Pitch(t.HDisp, bpp), TRUE);
    EgCursorRestore(bi);
    EgApplyDisplayState(bi);
}

static void ASM EgSetClock(__REGA0(struct BoardInfo *bi))
{
    /* the clock is part of SetGC's mode set */
    (void)bi;
}

static LONG ASM EgResolvePixelClock(__REGA0(struct BoardInfo *bi),
                                    __REGA1(struct ModeInfo *mi),
                                    __REGD0(ULONG clock),
                                    __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    ULONG kHz = (clock + 500UL) / 1000UL, index;

    if (!board || !board->ClockCount || !EgFormatInfo(board, format, NULL, NULL) || !mi)
        return -1;
    index = kHz <= board->MinClockKHz ? 0 :
            (kHz - board->MinClockKHz + board->ClockStepKHz / 2) /
                board->ClockStepKHz;
    if (index >= board->ClockCount)
        index = board->ClockCount - 1;
    mi->PixelClock = (board->MinClockKHz + index * board->ClockStepKHz) * 1000UL;
    return (LONG)index;
}

static ULONG ASM EgGetPixelClock(__REGA0(struct BoardInfo *bi),
                                 __REGA1(struct ModeInfo *mi),
                                 __REGD0(ULONG index),
                                 __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);

    (void)mi;
    if (!board || index >= board->ClockCount ||
        !EgFormatInfo(board, format, NULL, NULL))
        return 0;
    return (board->MinClockKHz + index * board->ClockStepKHz) * 1000UL;
}

static void ASM EgSetColorArray(__REGA0(struct BoardInfo *bi),
                                __REGD0(UWORD start), __REGD1(UWORD count))
{
    struct EgBoard *board = EgGetBoard(bi);

    if (!board || start > 255)
        return;
    if (count > 256 - start)
        count = (UWORD)(256 - start);
    if (board->Format == EG_FMT_CLUT8)
        LoadPalette(bi, start, count);
}

static void ASM EgSetDAC(__REGA0(struct BoardInfo *bi), __REGD0(UWORD mode),
                         __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    UBYTE bpp;

    (void)mode;
    if (!board || !EgFormatInfo(board, format, &bpp, NULL))
        return;
    Scanout(bi, format, board->ScanBase,
            board->Format != ~0UL && board->Bpp == bpp && board->Pitch ? board->Pitch
                : Pitch(board->Timing.HDisp ? board->Timing.HDisp : 640, bpp),
            FALSE);
    EgApplyDisplayState(bi);
}

static void ASM EgSetPanning(__REGA0(struct BoardInfo *bi),
                             __REGA1(UBYTE *memory), __REGD0(UWORD width),
                             __REGD3(UWORD height), __REGD1(WORD xOffset),
                             __REGD2(WORD yOffset), __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    ULONG pitch, offset;
    UBYTE bpp;

    (void)height;
    if (!board || !memory || !EgFormatInfo(board, format, &bpp, NULL))
        return;
    pitch = Pitch(width, bpp);
    offset = (ULONG)(memory - bi->MemoryBase) + (ULONG)yOffset * pitch +
             (ULONG)xOffset * bpp;
    if (offset >= bi->MemorySpaceSize)
        return;
    Scanout(bi, format, offset, pitch, FALSE);
    bi->XOffset = xOffset;
    bi->YOffset = yOffset;
}

static UWORD ASM EgCalculateBytesPerRow(__REGA0(struct BoardInfo *bi),
                                        __REGD0(UWORD width),
                                        __REGD1(UWORD height),
                                        __REGA1(struct ModeInfo *mi),
                                        __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    UBYTE bpp;
    ULONG pitch;

    (void)height;
    (void)mi;
    if (!EgFormatInfo(board, format, &bpp, NULL))
        return 0;
    pitch = Pitch(width, bpp);
    return pitch > 0x7f00UL ? 0 : (UWORD)pitch;
}

static APTR ASM EgCalculateMemory(__REGA0(struct BoardInfo *bi),
                                  __REGA1(APTR memory),
                                  __REGD0(struct RenderInfo *ri),
                                  __REGD7(RGBFTYPE format))
{
    (void)bi;
    (void)ri;
    (void)format;
    return memory;
}

static ULONG ASM EgGetCompatibleFormats(__REGA0(struct BoardInfo *bi),
                                        __REGD7(RGBFTYPE format))
{
    struct EgBoard *board = EgGetBoard(bi);
    return EgFormatInfo(board, format, NULL, NULL) ? EgFormats(board) : 0;
}

static BOOL ASM EgSetDisplay(__REGA0(struct BoardInfo *bi), __REGD0(BOOL state))
{
    struct EgBoard *board = EgGetBoard(bi);

    if (!board)
        return FALSE;
    board->DisplayOn = state ? 1 : 0;
    EgApplyDisplayState(bi);
    return TRUE;
}

static BOOL ASM EgSetSwitch(__REGA0(struct BoardInfo *bi), __REGD0(BOOL state))
{
    struct EgBoard *board = EgGetBoard(bi);
    BOOL old;

    if (!board)
        return FALSE;
    old = board->SwitchOn ? TRUE : FALSE;
    board->SwitchOn = state ? 1 : 0;
    bi->MoniSwitch = (UWORD)((bi->MoniSwitch & ~1) | (state ? 1 : 0));
    EgApplyDisplayState(bi);
    return old;
}

static void ASM EgSetDPMSLevel(__REGA0(struct BoardInfo *bi), __REGD0(ULONG level))
{
    struct EgBoard *board = EgGetBoard(bi);

    if (!board || level > DPMS_OFF)
        return;
    board->Dpms = (UBYTE)level;
    EgApplyDisplayState(bi);
}

static void ASM EgWaitVerticalSync(__REGA0(struct BoardInfo *bi), __REGD0(BOOL end))
{
    struct EgBoard *board = EgGetBoard(bi);
    ULONG count;

    if (!board || !board->TimingValid || !board->Disp.On)
        return;
    /* each status read is ~2 us; 25000 polls cover a frame at 20 Hz */
    for (count = 0; count < 25000UL; ++count) {
        BOOL blank = eg_in_vblank(&board->Hw, 0);
        if ((!end && blank) || (end && !blank))
            return;
    }
}

static BOOL ASM EgGetVSyncState(__REGA0(struct BoardInfo *bi), __REGD0(BOOL expected))
{
    struct EgBoard *board = EgGetBoard(bi);
    (void)expected;
    return board && board->Disp.On ? eg_in_vblank(&board->Hw, 0) : FALSE;
}

static ULONG ASM EgGetVBeamPos(__REGA0(struct BoardInfo *bi))
{
    struct EgBoard *board = EgGetBoard(bi);
    return board && board->Disp.On ? eg_vpos(&board->Hw, 0) : 0;
}

static void ASM EgSetMemoryMode(__REGA0(struct BoardInfo *bi), __REGD7(RGBFTYPE format))
{
    (void)bi;
    (void)format;
}

static void ASM EgSetWriteMask(__REGA0(struct BoardInfo *bi), __REGD0(UBYTE mask))
{
    (void)bi;
    (void)mask;
}

static void ASM EgSetClearMask(__REGA0(struct BoardInfo *bi), __REGD0(UBYTE mask))
{
    bi->ClearMask = mask;
}

static void ASM EgSetReadPlane(__REGA0(struct BoardInfo *bi), __REGD0(UBYTE plane))
{
    (void)bi;
    (void)plane;
}

void EgInstallDisplayHooks(struct BoardInfo *bi)
{
    struct EgBoard *board = EgGetBoard(bi);
    ULONG formats = EgFormats(board);
    ULONG maxClock = board->Opt.MaxClockKHz;
    UWORD index;

    if (maxClock > board->Disp.MaxPixelClock * 10UL)
        maxClock = board->Disp.MaxPixelClock * 10UL;
    board->MinClockKHz = CLOCK_MIN_KHZ;
    board->ClockStepKHz = CLOCK_STEP_KHZ;
    board->ClockCount = (maxClock - CLOCK_MIN_KHZ) / CLOCK_STEP_KHZ + 1;

    for (index = 0; index < MAXMODES; ++index) {
        bi->MaxHorValue[index] = 0;
        bi->MaxVerValue[index] = 0;
        bi->MaxHorResolution[index] = 0;
        bi->MaxVerResolution[index] = 0;
        bi->PixelClockCount[index] = 0;
    }
    for (index = CHUNKY; index <= TRUEALPHA; ++index) {
        if (index == TRUECOLOR)
            continue; /* no 24-bit packed scanout */
        bi->MaxHorValue[index] = 8192;
        bi->MaxVerValue[index] = 8192;
        bi->MaxHorResolution[index] = 2560;
        bi->MaxVerResolution[index] = 1600;
        bi->PixelClockCount[index] = board->ClockCount;
    }
    bi->BitsPerCannon = 8;
    bi->RGBFormats = formats;
    bi->SoftSpriteFlags = formats;
    bi->MaxBMWidth = 4096;
    bi->MaxBMHeight = 4096;
    bi->MaxPlanarMemory = 0;
    bi->Flags &= ~(BIF_HARDWARESPRITE | BIF_HASSPRITEBUFFER |
                   BIF_DBLSCANDBLSPRITEY | BIF_VBLANKINTERRUPT |
                   BIF_VGASCREENSPLIT | BIF_FLICKERFIXER | BIF_BLITTER |
                   BIF_INDISPLAYCHAIN | BIF_PALETTESWITCH | BIF_DACSWITCH);
    bi->Flags |= BIF_GRANTDIRECTACCESS;

    bi->SetSwitch = EgSetSwitch;
    bi->SetColorArray = EgSetColorArray;
    bi->SetDAC = EgSetDAC;
    bi->SetGC = EgSetGC;
    bi->SetPanning = EgSetPanning;
    bi->CalculateBytesPerRow = EgCalculateBytesPerRow;
    bi->CalculateMemory = EgCalculateMemory;
    bi->GetCompatibleFormats = EgGetCompatibleFormats;
    bi->SetDisplay = EgSetDisplay;
    bi->ResolvePixelClock = EgResolvePixelClock;
    bi->GetPixelClock = EgGetPixelClock;
    bi->SetClock = EgSetClock;
    bi->SetMemoryMode = EgSetMemoryMode;
    bi->SetWriteMask = EgSetWriteMask;
    bi->SetClearMask = EgSetClearMask;
    bi->SetReadPlane = EgSetReadPlane;
    bi->WaitVerticalSync = EgWaitVerticalSync;
    bi->GetVSyncState = EgGetVSyncState;
    bi->GetVBeamPos = EgGetVBeamPos;
    bi->SetDPMSLevel = EgSetDPMSLevel;
}

/* 640x480@60, 8-bit: eight colour bars while rtg.library has not set a mode
 * yet (proves POST, PLL and the output from inside the driver). */
BOOL EgShowStartupScreen(struct BoardInfo *bi)
{
    static const UBYTE bars[8 * 3] = {
        0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255,
        255, 255, 0, 0, 255, 255, 255, 0, 255, 255, 255, 255,
    };
    struct EgBoard *board = EgGetBoard(bi);
    struct ExecBase *SysBase = bi->ExecBase;
    struct ModeInfo *mi;
    struct EgTiming t;
    ULONG x, y, pitch = Pitch(640, 1);
    UWORD i;

    mi = AllocMem(sizeof(*mi), MEMF_PUBLIC | MEMF_CLEAR);
    if (!mi)
        return FALSE;
    mi->Width = 640;
    mi->Height = 480;
    mi->Depth = 8;
    mi->Flags = GMF_HPOLARITY | GMF_VPOLARITY;
    mi->HorTotal = 800;
    mi->HorSyncStart = 16;
    mi->HorSyncSize = 96;
    mi->VerTotal = 525;
    mi->VerSyncStart = 10;
    mi->VerSyncSize = 2;
    mi->PixelClock = 25175000UL;
    board->StartupMode = mi;
    (void)TimingFromMode(mi, &t);
    board->Timing = t;

    for (y = 0; y < 480; ++y) {
        volatile ULONG *line = (volatile ULONG *)(bi->MemoryBase + y * pitch);
        for (x = 0; x < 640 / 4; ++x)
            line[x] = ((x * 4) / 80) * 0x01010101UL;
    }
    if (!eg_mode_set(&board->Hw, &board->Disp, 0, board->Conn, &t, 0,
                     pitch, EG_FMT_CLUT8, FALSE))
        return FALSE;
    for (i = 0; i < 256; ++i)
        bi->CLUT[i].Red = bi->CLUT[i].Green = bi->CLUT[i].Blue = (UBYTE)i;
    for (i = 0; i < 8; ++i) {
        bi->CLUT[i].Red = bars[i * 3];
        bi->CLUT[i].Green = bars[i * 3 + 1];
        bi->CLUT[i].Blue = bars[i * 3 + 2];
    }
    board->Format = EG_FMT_CLUT8;
    board->Bpp = 1;
    board->ScanBase = 0;
    board->Pitch = pitch;
    bi->RGBFormat = RGBFB_CLUT;
    LoadPalette(bi, 0, 256);
    bi->ModeInfo = mi;
    bi->XOffset = 0;
    bi->YOffset = 0;
    board->VisibleHeight = 480;
    board->TimingValid = 1;
    board->ModeSet = 1;
    board->DisplayOn = 1;
    board->SwitchOn = 1;
    board->Dpms = DPMS_ON;
    EgApplyDisplayState(bi);
    return TRUE;
}
