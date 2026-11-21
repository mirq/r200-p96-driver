#ifndef EG_CHIP_H
#define EG_CHIP_H

#include <exec/types.h>
#include <exec/libraries.h>
#include <exec/semaphores.h>
#include <boardinfo.h>

#include "eg_hw.h"
#include "eg_mode.h"
#include "eg_cp.h"
#include "eg_draw.h"
#include "prometheus_evergreen.h"

#define EG_CHIP_NAME "Evergreen.chip"
#define EG_BIOS_SIZE 0x20000UL

struct EgChipBase {
    struct Library Library;
    UBYTE Flags;
    UBYTE Pad;
    struct ExecBase *ExecBase;  /* must match struct ChipBase */
    APTR SegList;               /* must match struct ChipBase */
    struct Library *PrometheusBase;
    struct BoardInfo *BoardInfo;
    struct SignalSemaphore Lock;
};

typedef char EgChipBaseExecBaseOffsetCheck[
    __builtin_offsetof(struct EgChipBase, ExecBase) ==
            __builtin_offsetof(struct ChipBase, ExecBase) ? 1 : -1];
typedef char EgChipBaseSegListOffsetCheck[
    __builtin_offsetof(struct EgChipBase, SegList) ==
            __builtin_offsetof(struct ChipBase, SegList) ? 1 : -1];

enum { EG_OUT_AUTO = 0, EG_OUT_VGA, EG_OUT_DVI, EG_OUT_HDMI };

/* Options from the monitor icon's ToolTypes */
struct EgOptions {
    UBYTE PcFormats;     /* PCFORMATS=YES: R5G6B5PC/B8G8R8A8 */
    UBYTE Output;        /* OUTPUT=AUTO|VGA|DVI|HDMI */
    UBYTE NoAccel;       /* ACCEL=NO */
    UBYTE NoSprite;      /* HWSPRITE=NO (card feature bit 1) */
    ULONG MaxClockKHz;   /* MAXCLOCK=<MHz> */
    ULONG VramLimit;     /* VRAMSIZE=<MB> for P96 */
    ULONG Reserve3D;     /* RESERVEVRAM=<MB> kept from P96 for 3D */
    UWORD SmallFill;     /* SMALLFILL=<pixels>: smaller fills in software */
    UBYTE Sync;          /* SYNC=YES: every engine operation completes before returning */
    UBYTE NoPlanar;      /* PLANAR=NO: planar blits in software */
    UBYTE NoTemplate;    /* TEXT=NO: templates (text) in software */
    UBYTE Pad[3];
};

/* Per-board state; bi->ChipData[0] holds the pointer (P96 callbacks get no
 * chip base in A6). */
struct EgBoard {
    struct EgHw Hw;
    struct EgDisplay Disp;
    struct EgCp Cp;
    struct EgDraw Draw;
    UBYTE *BiosImage;
    struct EgChipBase *Base;
    struct EgOptions Opt;
    struct ModeInfo *StartupMode;
    ULONG MinClockKHz, ClockStepKHz, ClockCount;
    ULONG PrivOffset;     /* 4 MB private VRAM (eg_layout.h) */
    ULONG Reserve3DOffset, Reserve3DSize;
    ULONG ScanBase;       /* current scanout: VRAM offset, pitch (bytes) */
    ULONG Pitch;
    ULONG Format;         /* EG_FMT_xxx of the scanout, ~0 unknown */
    struct EgTiming Timing;
    UWORD VisibleHeight;
    UBYTE Bpp;
    UBYTE Conn;           /* connector index in Disp */
    UBYTE TimingValid, DisplayOn, SwitchOn, Dpms;
    UBYTE Initialized, AccelReady, AccelPending, ModeSet;
    UBYTE InSoftware;     /* inside an rtg.library software routine */
    UBYTE Locked3D;       /* a 3D client holds the engine */
    UBYTE Pad3[2];
    struct SignalSemaphore EngineLock;
    ULONG LastFence;
    ULONG CursorOffset;
    ULONG CursorColors[3];
    UBYTE CursorReady, CursorVisible, Pad2[2];
    ULONG HwFills, SwFills, HwBlits, SwBlits, HwPlanar, SwPlanar, HwTemplates, SwTemplates;
    UBYTE *PlanarBuf;       /* Fast RAM copy of planar rows (chip RAM reads are slow) */
    ULONG PlanarBufSize;
    BOOL ASM (*FreeCardMemDefault)(__REGA0(struct BoardInfo *), __REGA1(APTR));
};

static __inline__ struct EgBoard *EgGetBoard(struct BoardInfo *bi)
{
    return bi ? (struct EgBoard *)bi->ChipData[0] : NULL;
}

BOOL InitChip(__REGA0(struct BoardInfo *bi), __REGA6(struct EgChipBase *base));
BOOL InitEvergreenChipFeatures(__REGA0(struct BoardInfo *bi),
                               __REGD0(ULONG features),
                               __REGA6(struct EgChipBase *base));
ULONG EgEarlyInit(__REGA0(const struct PrometheusEvergreenHandoff *handoff),
                  __REGA6(struct EgChipBase *base));
void EgReleaseBoard(struct EgChipBase *base);

/* eg3d.c: 3D hand-off API (include/evergreen3d.h) */
struct Eg3DInfo;
BOOL Eg3DGetInfo(__REGA0(struct Eg3DInfo *info), __REGA6(struct EgChipBase *base));
BOOL Eg3DLock(__REGA6(struct EgChipBase *base));
void Eg3DUnlock(__REGA6(struct EgChipBase *base));
ULONG Eg3DSubmit(__REGD0(ULONG offset), __REGD1(ULONG dwords),
                 __REGA6(struct EgChipBase *base));
BOOL Eg3DWait(__REGD0(ULONG fence), __REGA6(struct EgChipBase *base));
BOOL Eg3DDone(__REGD0(ULONG fence), __REGA6(struct EgChipBase *base));

/* p96_mode.c */
ULONG EgFormats(const struct EgBoard *board);
BOOL EgFormatInfo(const struct EgBoard *board, RGBFTYPE format, UBYTE *bpp,
                  ULONG *egfmt);
void EgInstallDisplayHooks(struct BoardInfo *bi);
BOOL EgShowStartupScreen(struct BoardInfo *bi);
void EgApplyDisplayState(struct BoardInfo *bi);

/* p96_accel.c */
BOOL EgInitAcceleration(struct BoardInfo *bi);
void EgIdle(struct EgBoard *board);

/* p96_cursor.c */
BOOL EgInitCursor(struct BoardInfo *bi, ULONG cursorOffset);
void EgCursorRestore(struct BoardInfo *bi);

/* debug.c: log sink (serial) in DEBUG builds, NULL otherwise */
EgLogFunc EgLogFunc_(void);
void EgChipLogInit(void);

#endif
