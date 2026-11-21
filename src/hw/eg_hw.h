#ifndef EG_HW_H
#define EG_HW_H

/*
 * OS-free hardware core for the Radeon HD 5450 (Evergreen / Cedar) behind
 * the Prometheus/FireStorm bridge. Built three ways: Evergreen.chip, the CLI
 * bring-up tools, and the host unit tests (EG_HOST).
 *
 * Byte order: the bridge is byte-address invariant, so a little-endian GPU
 * register arrives byte-reversed in a 68k long. Every register access swaps
 * (eg_rd32/eg_wr32). Bulk data paths use the GPU's own swappers instead
 * (scanout, CP ring, colour buffers, textures, vertices): docs/04-endianness.md.
 */

#include "eg_types.h"

/* PCI addresses from 0x1FC00000 up are the FireStorm config/I-O area; no
 * VRAM pointer may ever reach it. */
#define EG_PRM_PCI_MEM_TOP 0x1FC00000UL
#define EG_MAX_BARS 6

struct EgHw;
typedef void (*EgLogFunc)(struct EgHw *hw, const char *format, va_list args);
typedef void (*EgDelayFunc)(struct EgHw *hw, ULONG microseconds);
typedef ULONG (*EgMsFunc)(struct EgHw *hw);
typedef void (*EgTraceFunc)(struct EgHw *hw, char kind, ULONG reg, ULONG value);

struct EgBar {
    ULONG PciAddr;
    ULONG Size;
    UBYTE Valid;
    UBYTE Io;
    UBYTE Is64;
    UBYTE Prefetch;
};

struct EgHw {
    /* CPU (Zorro III) addresses */
    ULONG CpuBase;              /* CPU address of PCI address 0 */
    volatile UBYTE *Mmio;       /* BAR2: registers */
    ULONG MmioSize;
    volatile UBYTE *Vram;       /* BAR0: framebuffer aperture */
    ULONG ApertureSize;
    ULONG ApertureLimit;        /* usable bytes of BAR0 below the config area */
    volatile UBYTE *RomWin;     /* expansion ROM BAR, when decoded */
    ULONG RomWinSize;

    /* PCI */
    APTR PrometheusBase;        /* struct Library * */
    APTR Gpu;                   /* PCIBoard * */
    APTR Bridge;                /* PCIBoard * of the parent bridge, or NULL */
    UWORD VendorId;
    UWORD DeviceId;
    UBYTE Revision;
    UBYTE GpuBus;
    UWORD Pad0;
    struct EgBar Bar[EG_MAX_BARS];

    /* VBIOS image in RAM (eg_rom.c) and the interpreter context */
    UBYTE *Bios;
    ULONG BiosSize;
    APTR Atom;                  /* struct atom_context * */

    /* memory */
    ULONG VramSize;             /* bytes, from CONFIG_MEMSIZE after POST */
    ULONG VramGpuBase;          /* GPU address of VRAM offset 0 (0) */

    /* dry run: register writes go to Shadow instead of the card, reads come
     * from it, and time is virtual (1 ms per read, delays add their length);
     * used to compare the AtomBIOS port on the 68k with the host. */
    UBYTE DryRun;
    UBYTE Pad1[3];
    ULONG *Shadow;              /* MmioSize / 4 longs */
    ULONG VirtualUs;
    ULONG TraceCount;
    ULONG TraceCrc;
    EgTraceFunc Trace;          /* optional: every access, real or dry */

    /* services provided by the environment (tool, chip or host mock) */
    EgDelayFunc Delay;
    EgLogFunc Log;
    EgMsFunc Millis;
    APTR User;
};

/* ---- byte order ------------------------------------------------------ */

static __inline__ ULONG eg_swap32(ULONG v)
{
#if defined(EG_HOST) || !defined(__mc68000__)
    return (v >> 24) | ((v >> 8) & 0x0000ff00UL) | ((v << 8) & 0x00ff0000UL) |
           (v << 24);
#else
    __asm__("rol.w #8,%0\n\tswap %0\n\trol.w #8,%0" : "+d"(v));
    return v;
#endif
}

/* ---- registers ------------------------------------------------------- */

#define EG_MM_INDEX 0x0000
#define EG_MM_DATA  0x0004

/* Little-endian register as a number. Offsets beyond the MMIO BAR go
 * through MM_INDEX/MM_DATA, as Linux RREG32 does. */
ULONG eg_rd32(struct EgHw *hw, ULONG reg);
void eg_wr32(struct EgHw *hw, ULONG reg, ULONG value);
ULONG eg_mask32(struct EgHw *hw, ULONG reg, ULONG clear, ULONG set);

/* Hot-path access without dry-run/trace support (CP kicks, polling). */
#ifdef EG_HOST
ULONG eghost_fast_rd32(struct EgHw *hw, ULONG reg);
void eghost_fast_wr32(struct EgHw *hw, ULONG reg, ULONG value);
#define eg_fast_rd32 eghost_fast_rd32
#define eg_fast_wr32 eghost_fast_wr32
#else
static __inline__ ULONG eg_fast_rd32(struct EgHw *hw, ULONG reg)
{
    return eg_swap32(*(volatile ULONG *)(hw->Mmio + reg));
}
static __inline__ void eg_fast_wr32(struct EgHw *hw, ULONG reg, ULONG value)
{
    *(volatile ULONG *)(hw->Mmio + reg) = eg_swap32(value);
}
#endif

/* ---- PCI configuration access (eg_cfg_prm.c / host mock) ------------- */

ULONG eg_cfg_rd32(struct EgHw *hw, APTR board, UBYTE offset);
UWORD eg_cfg_rd16(struct EgHw *hw, APTR board, UBYTE offset);
UBYTE eg_cfg_rd08(struct EgHw *hw, APTR board, UBYTE offset);
void eg_cfg_wr32(struct EgHw *hw, APTR board, UBYTE offset, ULONG value);
void eg_cfg_wr16(struct EgHw *hw, APTR board, UBYTE offset, UWORD value);
void eg_cfg_wr08(struct EgHw *hw, APTR board, UBYTE offset, UBYTE value);
APTR eg_pci_find_bridge(struct EgHw *hw);

/* ---- services ---------------------------------------------------------- */

void eg_log(struct EgHw *hw, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
void eg_delay(struct EgHw *hw, ULONG microseconds);
ULONG eg_millis(struct EgHw *hw);

/* ---- eg_pci.c ------------------------------------------------------------ */

/* Read BARs (sizes must already be in Bar[i].Size, from the library). */
BOOL eg_pci_scan(struct EgHw *hw);
/* Check the bus set-up prometheus.library 4.7 made: bridge windows cover
 * the GPU BARs, nothing else overlaps, 64-bit upper halves are 0; enable
 * memory decode. Never re-assigns addresses. */
BOOL eg_pci_check(struct EgHw *hw);
/* CPU pointers and aperture limit. */
BOOL eg_pci_map(struct EgHw *hw);

/* ---- eg_rom.c ------------------------------------------------------------ */

/* Copy the VBIOS image into buf (size bytes, >= 64 KB); returns the image
 * length or 0. Uses the ROM BAR; falls back to the R700-family disabled-ROM
 * sequence (Linux r700_read_disabled_bios). */
ULONG eg_rom_read(struct EgHw *hw, UBYTE *buf, ULONG size);
/* Signature, PCIR, ATOM checks; logs the BIOS name. */
BOOL eg_rom_check(struct EgHw *hw, const UBYTE *bios, ULONG len);

/* ---- byte helpers for BIOS images (little-endian) --------------------- */

static __inline__ UWORD eg_bios16(const UBYTE *b, ULONG off)
{
    return (UWORD)(b[off] | (b[off + 1] << 8));
}
static __inline__ ULONG eg_bios32(const UBYTE *b, ULONG off)
{
    return (ULONG)b[off] | ((ULONG)b[off + 1] << 8) |
           ((ULONG)b[off + 2] << 16) | ((ULONG)b[off + 3] << 24);
}

#endif
