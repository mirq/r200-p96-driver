/*
 * Evergreen.chip entry points: InitChip (LVO -30), InitEvergreenChipFeatures
 * (-36) and EgEarlyInit (-42), called by Prometheus.card 7.604+.
 *
 * InitChip: check the PCI set-up, read the VBIOS, POST through AtomBIOS if
 * the card is cold, set up the memory controller, pick the output and show
 * a 640x480 startup screen, fill the BoardInfo. Features: install the P96
 * hooks, start the command processor and the 3D-engine 2D path, the cursor.
 * Any failure returns FALSE with the board released, so rtg.library carries
 * on without it.
 */
#include <exec/memory.h>
#include <proto/exec.h>

#include "chip.h"
#include "eg_atom.h"
#include "eg_post.h"
#include "eg_regs.h"
#include "eg_layout.h"

static void CiaDelay(struct EgHw *hw, ULONG microseconds)
{
    /* Each CIA-A access takes one E-clock cycle (~1.4 us). */
    volatile UBYTE *ciapra = (volatile UBYTE *)0x00bfe001UL;
    (void)hw;
    while (microseconds) {
        ULONG chunk = microseconds > 100000UL ? 100000UL : microseconds;
        ULONG count = ((chunk << 4) + 15UL) / 22UL;
        while (count--)
            (void)*ciapra;
        microseconds -= chunk;
    }
}

/* Time for the AtomBIOS loop guard: each call advances 1 ms (the guard
 * calls it once per backward jump, so it bounds the loop count). */
static ULONG StepMillis(struct EgHw *hw)
{
    return ++hw->VirtualUs;
}

static char Upper(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static const char *Option(char **toolTypes, const char *key)
{
    char **tt;

    for (tt = toolTypes; tt && *tt; ++tt) {
        const char *a = *tt, *b = key;
        while (*b && Upper(*a) == Upper(*b)) {
            ++a;
            ++b;
        }
        if (!*b)
            return a;
    }
    return NULL;
}

static ULONG Number(const char *s)
{
    ULONG v = 0;
    while (s && *s >= '0' && *s <= '9')
        v = v * 10 + (ULONG)(*s++ - '0');
    return v;
}

static void ParseOptions(struct EgOptions *opt, char **toolTypes)
{
    const char *v;

    opt->PcFormats = 0;
    opt->Output = EG_OUT_AUTO;
    opt->NoAccel = 0;
    opt->NoSprite = 0;
    opt->MaxClockKHz = 230000;
    opt->VramLimit = 0;
    opt->Reserve3D = 0;
    opt->SmallFill = 0;
    opt->Sync = 0;
    opt->NoPlanar = 0;
    opt->NoTemplate = 0;
    if ((v = Option(toolTypes, "PCFORMATS=")) && Upper(v[0]) == 'Y')
        opt->PcFormats = 1;
    if ((v = Option(toolTypes, "OUTPUT="))) {
        if (Upper(v[0]) == 'V') opt->Output = EG_OUT_VGA;
        else if (Upper(v[0]) == 'D') opt->Output = EG_OUT_DVI;
        else if (Upper(v[0]) == 'H') opt->Output = EG_OUT_HDMI;
    }
    if ((v = Option(toolTypes, "MAXCLOCK=")) && Number(v) >= 25 &&
        Number(v) <= 400)
        opt->MaxClockKHz = Number(v) * 1000UL;
    if ((v = Option(toolTypes, "VRAMSIZE=")) && Number(v) >= 8)
        opt->VramLimit = Number(v) << 20;
    if ((v = Option(toolTypes, "ACCEL=")) && Upper(v[0]) == 'N')
        opt->NoAccel = 1;
    if ((v = Option(toolTypes, "RESERVEVRAM=")) && Number(v) >= 1 &&
        Number(v) <= 192)
        opt->Reserve3D = Number(v) << 20;
    if ((v = Option(toolTypes, "TEXT=")) && Upper(v[0]) == 'N')
        opt->NoTemplate = 1;
    if ((v = Option(toolTypes, "PLANAR=")) && Upper(v[0]) == 'N')
        opt->NoPlanar = 1;
    if ((v = Option(toolTypes, "SYNC=")) && Upper(v[0]) == 'Y')
        opt->Sync = 1;
    if ((v = Option(toolTypes, "SMALLFILL=")))
        opt->SmallFill = (UWORD)Number(v);
}

static void FreeBoard(struct EgChipBase *base, struct BoardInfo *bi)
{
    struct ExecBase *SysBase = base->ExecBase;
    struct EgBoard *board = EgGetBoard(bi);

    if (board) {
        if (board->Hw.Atom)
            eg_atom_fini(&board->Hw);
        if (board->StartupMode) {
            if (bi->ModeInfo == board->StartupMode)
                bi->ModeInfo = NULL;
            FreeMem(board->StartupMode, sizeof(*board->StartupMode));
        }
        if (board->BiosImage)
            FreeMem(board->BiosImage, EG_BIOS_SIZE);
        bi->ChipData[0] = 0;
        FreeMem(board, sizeof(*board));
    }
    if (base->BoardInfo == bi)
        base->BoardInfo = NULL;
}

void EgReleaseBoard(struct EgChipBase *base)
{
    struct ExecBase *SysBase = base->ExecBase;
    struct BoardInfo *bi;

    ObtainSemaphore(&base->Lock);
    bi = base->BoardInfo;
    if (bi) {
        struct EgBoard *board = EgGetBoard(bi);
        if (board && board->AccelReady)
            EgIdle(board);
        if (board && board->Initialized)
            eg_dpms(&board->Hw, &board->Disp, FALSE);
        FreeBoard(base, bi);
    }
    ReleaseSemaphore(&base->Lock);
}

/* Bus check, ROM, POST, memory controller. *apertureOut = CPU-visible VRAM */
static BOOL BringUpHw(struct EgBoard *board,
                      const struct PrometheusEvergreenHandoff *handoff,
                      ULONG *apertureOut)
{
    struct EgHw *hw = &board->Hw;
    ULONG len;

    hw->PrometheusBase = board->Base->PrometheusBase;
    hw->Gpu = handoff->Board;
    hw->Delay = CiaDelay;
    hw->Millis = StepMillis;
    hw->Log = EgLogFunc_();
    hw->Bar[0].Size = handoff->FramebufferSize;
    hw->Bar[2].Size = handoff->RegisterSize;

    if (!eg_pci_scan(hw))
        return FALSE;
    hw->CpuBase = (ULONG)handoff->RegisterBase - hw->Bar[2].PciAddr;
    hw->Bridge = eg_pci_find_bridge(hw);
    if (!eg_pci_map(hw) || !eg_pci_check(hw))
        return FALSE;
    eg_log(hw, "evergreen: %04lx:%04lx regs %08lx fb %08lx (%lu MB usable)\n",
           (unsigned long)hw->VendorId, (unsigned long)hw->DeviceId,
           (unsigned long)hw->Mmio, (unsigned long)hw->Vram,
           (unsigned long)(hw->ApertureLimit >> 20));

    len = eg_rom_read(hw, board->BiosImage, EG_BIOS_SIZE);
    if (!len || !eg_rom_check(hw, board->BiosImage, len))
        return FALSE;
    hw->Bios = board->BiosImage;
    hw->BiosSize = len;
    if (!eg_atom_init(hw))
        return FALSE;
    if (!eg_posted(hw)) {
        eg_log(hw, "evergreen: POST\n");
        if (!eg_post(hw) || !eg_mc_info(hw, NULL, NULL) || !eg_mc_program(hw))
            return FALSE;
    } else {
        if (!eg_mc_info(hw, NULL, NULL))
            return FALSE;
        /* an earlier bring-up (DMA arena) left it set up: do not disturb
         * VRAM traffic of other cards */
        if ((eg_rd32(hw, MC_VM_FB_LOCATION) & 0xffff) != 0 ||
            eg_rd32(hw, BIF_FB_EN) != (FB_READ_EN | FB_WRITE_EN))
            if (!eg_mc_program(hw))
                return FALSE;
    }
    eg_irq_off(hw);
    eg_log(hw, "evergreen: VRAM %lu MB, temperature %ld C\n",
           (unsigned long)(hw->VramSize >> 20), (long)eg_temperature(hw));
    *apertureOut = hw->VramSize < hw->ApertureLimit ? hw->VramSize : hw->ApertureLimit;
    return *apertureOut >= 0x02000000UL;
}

static int PickOutput(struct EgBoard *board)
{
    struct EgHw *hw = &board->Hw;
    struct EgDisplay *d = &board->Disp;
    int vga = eg_conn_find(d, EG_CONN_VGA), dvi = -1, hdmi, i;

    for (i = 0; i < d->NumConn; ++i)
        if ((d->Conn[i].Type == EG_CONN_DVI_D || d->Conn[i].Type == EG_CONN_DVI_I) &&
            !d->Conn[i].Analog) {
            dvi = i;
            break;
        }
    hdmi = eg_conn_find(d, EG_CONN_HDMI);
    switch (board->Opt.Output) {
    case EG_OUT_VGA: if (vga >= 0) return vga; break;
    case EG_OUT_DVI: if (dvi >= 0) return dvi; break;
    case EG_OUT_HDMI: if (hdmi >= 0) return hdmi; break;
    default: break;
    }
    /* AUTO: a monitor answering on VGA DDC, else a plugged digital output */
    if (vga >= 0 && eg_conn_sensed(hw, d, vga))
        return vga;
    if (dvi >= 0 && eg_conn_sensed(hw, d, dvi))
        return dvi;
    if (hdmi >= 0 && eg_conn_sensed(hw, d, hdmi))
        return hdmi;
    return vga >= 0 ? vga : (dvi >= 0 ? dvi : (hdmi >= 0 ? hdmi : 0));
}

static BOOL BringUp(struct EgBoard *board, struct BoardInfo *bi,
                    const struct PrometheusEvergreenHandoff *handoff)
{
    struct EgHw *hw = &board->Hw;
    ULONG aperture, p96;

    if (!BringUpHw(board, handoff, &aperture))
        return FALSE;
    if (!eg_disp_init(hw, &board->Disp))
        return FALSE;
    board->Conn = (UBYTE)PickOutput(board);
    eg_log(hw, "evergreen: output %s\n",
           eg_conn_name(board->Disp.Conn[board->Conn].Type));

    board->PrivOffset = EG_PRIV_BASE(aperture);
    p96 = board->PrivOffset;
    if (board->Opt.VramLimit && board->Opt.VramLimit < p96)
        p96 = board->Opt.VramLimit;
    bi->RegisterBase = NULL;
    bi->MemoryIOBase = (UBYTE *)hw->Mmio;
    bi->MemoryBase = (UBYTE *)hw->Vram;
    bi->MemorySize = p96;
    bi->MemorySpaceBase = (APTR)hw->Vram;
    bi->MemorySpaceSize = aperture;
    bi->GraphicsControllerType = GCT_Unknown;
    bi->PaletteChipType = PCT_Unknown;
    bi->BitsPerCannon = 8;
    bi->RGBFormats = EgFormats(board);
    return TRUE;
}

BOOL InitChip(__REGA0(struct BoardInfo *bi), __REGA6(struct EgChipBase *base))
{
    struct ExecBase *SysBase = base ? base->ExecBase : NULL;
    struct PrometheusEvergreenHandoff handoff;
    struct EgBoard *board;
    UBYTE *src, *dst;
    ULONG i;

    if (!bi || !SysBase || !base->PrometheusBase)
        return FALSE;
    src = (UBYTE *)bi->CardData;
    dst = (UBYTE *)&handoff;
    for (i = 0; i < sizeof(handoff); ++i)
        *dst++ = *src++;
    if (handoff.Magic != PROM_EVERGREEN_HANDOFF_MAGIC ||
        handoff.Version != PROM_EVERGREEN_HANDOFF_VERSION || !handoff.Board ||
        !handoff.RegisterBase || !handoff.FramebufferBase)
        return FALSE;

    ObtainSemaphore(&base->Lock);
    if (base->BoardInfo) {
        ReleaseSemaphore(&base->Lock);
        return FALSE;
    }
    board = AllocMem(sizeof(*board), MEMF_PUBLIC | MEMF_CLEAR);
    if (!board) {
        ReleaseSemaphore(&base->Lock);
        return FALSE;
    }
    bi->ChipData[0] = (ULONG)board;
    base->BoardInfo = bi;
    board->Base = base;
    board->Format = ~0UL;
    InitSemaphore(&board->EngineLock);
    board->BiosImage = AllocMem(EG_BIOS_SIZE, MEMF_PUBLIC);
    ParseOptions(&board->Opt, handoff.ToolTypes);

    if (!board->BiosImage || !BringUp(board, bi, &handoff)) {
        eg_log(&board->Hw, "evergreen: bring-up failed\n");
        FreeBoard(base, bi);
        ReleaseSemaphore(&base->Lock);
        return FALSE;
    }
    board->Initialized = 1;
    if (!EgShowStartupScreen(bi)) {
        eg_log(&board->Hw, "evergreen: startup screen failed\n");
        eg_dpms(&board->Hw, &board->Disp, FALSE);
        FreeBoard(base, bi);
        ReleaseSemaphore(&base->Lock);
        return FALSE;
    }
    ReleaseSemaphore(&base->Lock);
    return TRUE;
}

BOOL InitEvergreenChipFeatures(__REGA0(struct BoardInfo *bi),
                               __REGD0(ULONG features),
                               __REGA6(struct EgChipBase *base))
{
    struct ExecBase *SysBase = base ? base->ExecBase : NULL;
    BOOL ok = FALSE;

    if (!bi || !SysBase)
        return FALSE;
    ObtainSemaphore(&base->Lock);
    if (base->BoardInfo == bi && EgGetBoard(bi)) {
        struct EgBoard *board = EgGetBoard(bi);
        ULONG top = bi->MemorySize < board->PrivOffset ? bi->MemorySize
                                                       : board->PrivOffset;

        EgInstallDisplayHooks(bi);
        /* RESERVEVRAM: a block below the private area for a 3D client
         * (docs/03-3d-handoff.md), only if P96 keeps at least 16 MB */
        bi->MemorySize = top;
        if (board->Opt.Reserve3D && top > board->Opt.Reserve3D + 0x01000000UL) {
            board->Reserve3DSize = board->Opt.Reserve3D;
            board->Reserve3DOffset = (top - board->Reserve3DSize) & ~0xfffffUL;
            bi->MemorySize = board->Reserve3DOffset;
            eg_log(&board->Hw, "evergreen: %lu MB reserved for 3D at %08lx\n",
                   (unsigned long)(board->Reserve3DSize >> 20),
                   (unsigned long)board->Reserve3DOffset);
        }
        if (!board->Opt.NoAccel)
            (void)EgInitAcceleration(bi);
        if ((features & PROM_EVERGREEN_FEATURE_HWSPRITE) && !board->Opt.NoSprite)
            (void)EgInitCursor(bi, board->PrivOffset + EG_PRIV_CURSOR);
        eg_log(&board->Hw, "evergreen: %lu MB for Picasso96\n",
               (unsigned long)(bi->MemorySize >> 20));
        ok = TRUE;
    }
    ReleaseSemaphore(&base->Lock);
    return ok;
}

/*
 * LVO -42, for Prometheus.card before Picasso96 loads the monitor: check
 * the bus and POST the card so its VRAM can hold the shared DMA arena that
 * sound/USB/network drivers allocate from. Returns the CPU-visible VRAM size;
 * the card puts its 2 MB arena at the top of it, which is where eg_layout.h
 * expects it. 0 on failure.
 */
ULONG EgEarlyInit(__REGA0(const struct PrometheusEvergreenHandoff *handoff),
                  __REGA6(struct EgChipBase *base))
{
    struct ExecBase *SysBase = base ? base->ExecBase : NULL;
    struct EgBoard *board;
    ULONG aperture = 0;

    if (!SysBase || !base->PrometheusBase || !handoff ||
        handoff->Magic != PROM_EVERGREEN_HANDOFF_MAGIC ||
        handoff->Version != PROM_EVERGREEN_HANDOFF_VERSION || !handoff->Board ||
        !handoff->RegisterBase || !handoff->FramebufferBase)
        return 0;
    ObtainSemaphore(&base->Lock);
    board = AllocMem(sizeof(*board), MEMF_PUBLIC | MEMF_CLEAR);
    if (board) {
        board->Base = base;
        board->BiosImage = AllocMem(EG_BIOS_SIZE, MEMF_PUBLIC);
        if (board->BiosImage) {
            ParseOptions(&board->Opt, NULL);
            if (!BringUpHw(board, handoff, &aperture))
                aperture = 0;
            else
                eg_log(&board->Hw, "evergreen: early bring-up for the DMA arena\n");
            if (board->Hw.Atom)
                eg_atom_fini(&board->Hw);
            FreeMem(board->BiosImage, EG_BIOS_SIZE);
        }
        FreeMem(board, sizeof(*board));
    }
    ReleaseSemaphore(&base->Lock);
    return aperture;
}
