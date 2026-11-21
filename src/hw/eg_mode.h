#ifndef EG_MODE_H
#define EG_MODE_H

#include "eg_hw.h"

/* ---- connectors (AtomBIOS object table) ----------------------------------- */

#define EG_MAX_CONN 6

enum {
    EG_CONN_NONE = 0,
    EG_CONN_VGA,
    EG_CONN_DVI_I,
    EG_CONN_DVI_D,
    EG_CONN_HDMI,
    EG_CONN_DP,
    EG_CONN_OTHER
};

struct EgI2cBus {
    ULONG MaskClkReg, MaskDataReg, EnClkReg, EnDataReg;
    ULONG YClkReg, YDataReg, AClkReg, ADataReg;
    ULONG MaskClk, MaskData, EnClk, EnData, YClk, YData, AClk, AData;
    UBYTE Valid;
    UBYTE HwCapable;
    UBYTE Id;
    UBYTE Pad;
};

struct EgConn {
    UWORD ConnObj;          /* connector object id (type/enum/id) */
    UWORD EncObj;           /* encoder object id driving it */
    UWORD Devices;          /* ATOM_DEVICE_xxx_SUPPORT bits of the path */
    UBYTE Type;             /* EG_CONN_xxx */
    UBYTE Hpd;              /* 0 = none, 1..6 */
    UBYTE LinkB;            /* UNIPHY link B */
    UBYTE Analog;           /* the path drives a DAC */
    UBYTE Pad[2];
    struct EgI2cBus Ddc;
};

struct EgDisplay {
    struct EgConn Conn[EG_MAX_CONN];
    UBYTE NumConn;
    UBYTE DigInit;          /* UNIPHY transmitters initialised */
    UWORD Pad;
    /* pixel PLL limits from FirmwareInfo, 10 kHz units like Linux */
    ULONG RefFreq;
    ULONG PllOutMin, PllOutMax, PllInMin, PllInMax;
    ULONG DispClk;          /* display engine clock (10 kHz) */
    ULONG MaxPixelClock;    /* 10 kHz */
    /* active output */
    BYTE ActiveConn;        /* index into Conn or -1 */
    BYTE ActiveCrtc;
    UBYTE On;
    UBYTE Pad2;
    ULONG PixelClock;       /* kHz, programmed */
};

/* ---- timings, formats ----------------------------------------------------- */

#define EG_SYNC_NH 1    /* negative hsync */
#define EG_SYNC_NV 2    /* negative vsync */
#define EG_DBLSCAN 4

struct EgTiming {
    ULONG ClockKHz;
    UWORD HDisp, HSyncStart, HSyncEnd, HTotal;
    UWORD VDisp, VSyncStart, VSyncEnd, VTotal;
    UWORD Flags;
};

enum {
    EG_FMT_CLUT8 = 0,
    EG_FMT_RGB565_BE,     /* 68k-native R5G6B5 words, swapped by the CRTC */
    EG_FMT_RGB555_BE,     /* 68k-native 0R5G5B5 words */
    EG_FMT_ARGB8888_BE,   /* 68k-native A8R8G8B8 longs */
    EG_FMT_RGB565_LE,     /* PC order (P96 R5G6B5PC) */
    EG_FMT_RGB555_LE,
    EG_FMT_BGRA8888_LE,   /* PC order (P96 B8G8R8A8) */
    EG_FMT_COUNT
};

ULONG eg_fmt_bpp(ULONG fmt);

/* ---- display core ------------------------------------------------------------ */

/* Read FirmwareInfo and the object table, set up BIOS scratch, initialise
 * digital transmitters and the display engine PLL. After eg_post(). */
BOOL eg_disp_init(struct EgHw *hw, struct EgDisplay *d);
const char *eg_conn_name(UBYTE type);
/* index of the first connector of a type, or -1 */
int eg_conn_find(struct EgDisplay *d, UBYTE type);
/* hot-plug sense for digital connectors; analog: DDC answer */
BOOL eg_conn_sensed(struct EgHw *hw, struct EgDisplay *d, int conn);

/* Program CRTC crtc for connector conn with timing t, scanning out from
 * VRAM offset base (256-byte aligned), pitch in pixels. Leaves the output
 * blanked when !enable. */
BOOL eg_mode_set(struct EgHw *hw, struct EgDisplay *d, int crtc, int conn,
                 const struct EgTiming *t, ULONG base, ULONG pitch,
                 ULONG fmt, BOOL enable);
/* Scanout surface only (panning, format change); base 256-byte aligned
 * after subtracting xoff pixels */
void eg_scanout(struct EgHw *hw, int crtc, ULONG base, ULONG pitch,
                ULONG fmt, UWORD width, UWORD height);
/* CRTC + output on/off (DPMS) */
void eg_dpms(struct EgHw *hw, struct EgDisplay *d, BOOL on);
/* 256-entry palette, 8-bit components (index 0..255) */
void eg_lut_set(struct EgHw *hw, int crtc, int first, int count,
                const UBYTE *rgb);
/* identity ramp (direct colour) */
void eg_lut_linear(struct EgHw *hw, int crtc);
BOOL eg_in_vblank(struct EgHw *hw, int crtc);
BOOL eg_wait_vblank(struct EgHw *hw, int crtc);
ULONG eg_vpos(struct EgHw *hw, int crtc);
ULONG eg_frame_count(struct EgHw *hw, int crtc);

/* PLL search (Linux radeon_compute_pll_avivo); clock in kHz. Host-tested. */
struct EgPll {
    ULONG RefFreq;          /* 10 kHz */
    ULONG PllOutMin, PllOutMax;
    ULONG MinRefDiv, MaxRefDiv, MinPostDiv, MaxPostDiv;
    ULONG MinFbDiv, MaxFbDiv;
    ULONG Flags;
    ULONG RefDiv, PostDiv;  /* forced values (flags) */
};
#define EG_PLL_USE_REF_DIV       (1UL << 2)
#define EG_PLL_USE_POST_DIV      (1UL << 12)
#define EG_PLL_PREFER_LOW_REF_DIV (1UL << 4)
#define EG_PLL_USE_FRAC_FB_DIV   (1UL << 10)
void eg_pll_compute(const struct EgPll *pll, ULONG freq10k, ULONG *dot10k,
                    ULONG *fb, ULONG *frac, ULONG *ref, ULONG *post);

/* ---- DDC (eg_i2c.c) ---------------------------------------------------------- */
/* Read 128 bytes of EDID block 'block'. TRUE on a valid checksum. */
BOOL eg_ddc_read(struct EgHw *hw, const struct EgI2cBus *bus, UBYTE block,
                 UBYTE *edid);
/* Preferred detailed timing of an EDID base block */
BOOL eg_edid_timing(const UBYTE *edid, struct EgTiming *t);

#endif
