/*
 * egmode - display bring-up: connectors, EDID, mode set, test picture.
 *
 *   egmode [LIST] [W=640 H=480 HZ=60] [BPP=8|15|16|32] [PC] [OUT=VGA|DVI|HDMI]
 *          [EDID] [HOLD=<s>] [OFF]
 *
 * Draws colour bars written by the 68k in its own byte order (BE formats;
 * PC selects the little-endian ones) and measures the refresh rate from the
 * CRTC frame counter. OFF blanks and turns the output off.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <proto/dos.h>
#include <proto/exec.h>

#include "eg_setup.h"
#include "eg_mode.h"
#include "eg_post.h"
#include "eg_regs.h"

static struct EgDisplay Disp;

/* VESA DMT timings */
static const struct { UWORD w, h, hz; struct EgTiming t; } Modes[] = {
    { 640, 480, 60, { 25175, 640, 656, 752, 800, 480, 490, 492, 525, EG_SYNC_NH | EG_SYNC_NV } },
    { 800, 600, 60, { 40000, 800, 840, 968, 1056, 600, 601, 605, 628, 0 } },
    { 1024, 768, 60, { 65000, 1024, 1048, 1184, 1344, 768, 771, 777, 806, EG_SYNC_NH | EG_SYNC_NV } },
    { 1280, 1024, 60, { 108000, 1280, 1328, 1440, 1688, 1024, 1025, 1028, 1066, 0 } },
    { 1280, 720, 60, { 74250, 1280, 1390, 1430, 1650, 720, 725, 730, 750, 0 } },
    { 1920, 1080, 60, { 148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, 0 } },
};

static const ULONG Bars[8] = {   /* ARGB */
    0xffffffff, 0xffffff00, 0xff00ffff, 0xff00ff00,
    0xffff00ff, 0xffff0000, 0xff0000ff, 0xff000000
};

static ULONG Pack(ULONG argb, ULONG fmt)
{
    ULONG r = (argb >> 16) & 0xff, g = (argb >> 8) & 0xff, b = argb & 0xff;
    ULONG v;
    switch (fmt) {
    case EG_FMT_RGB565_BE:
    case EG_FMT_RGB565_LE:
        v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        return fmt == EG_FMT_RGB565_LE ? ((v >> 8) | (v << 8)) & 0xffff : v;
    case EG_FMT_RGB555_BE:
    case EG_FMT_RGB555_LE:
        v = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
        return fmt == EG_FMT_RGB555_LE ? ((v >> 8) | (v << 8)) & 0xffff : v;
    case EG_FMT_BGRA8888_LE:
        return eg_swap32(argb);
    default:
        return argb;
    }
}

static void Draw(struct EgHw *hw, ULONG fmt, UWORD w, UWORD h, ULONG pitchBytes)
{
    ULONG bpp = eg_fmt_bpp(fmt), x, y;
    volatile UBYTE *fb = hw->Vram;

    for (y = 0; y < h; ++y) {
        volatile UBYTE *row = fb + y * pitchBytes;
        for (x = 0; x < w; ++x) {
            ULONG bar = (x * 8) / w, v;
            ULONG argb = Bars[bar];
            /* bottom quarter: grey ramp; a white frame; text-like grid */
            if (y >= (ULONG)h * 3 / 4) {
                ULONG g = ((x * 8) / w) * 255 / 7;   /* 8 steps, as the CLUT ramp */
                argb = 0xff000000UL | (g << 16) | (g << 8) | g;
            }
            if (x == 0 || y == 0 || x == (ULONG)w - 1 || y == (ULONG)h - 1)
                argb = 0xffffffffUL;
            if (bpp == 1)
                v = y >= (ULONG)h * 3 / 4 ? 8 + (x * 8) / w : bar;
            else
                v = Pack(argb, fmt);
            if (bpp == 1)
                row[x] = (UBYTE)v;
            else if (bpp == 2)
                ((volatile UWORD *)row)[x] = (UWORD)v;
            else
                ((volatile ULONG *)row)[x] = v;
        }
    }
}

int main(int argc, char **argv)
{
    struct ToolEnv env;
    struct EgHw *hw = &env.Hw;
    const char *s;
    UWORD w = 640, h = 480, hz = 60;
    ULONG bpp = 8, fmt, pitch, i, f0, f1, t0, us;
    int conn = -1, m;
    BOOL pc = tool_arg(argc, argv, "PC");
    int rc = 0;

    if ((s = tool_opt(argc, argv, "W"))) w = (UWORD)atoi(s);
    if ((s = tool_opt(argc, argv, "H"))) h = (UWORD)atoi(s);
    if ((s = tool_opt(argc, argv, "HZ"))) hz = (UWORD)atoi(s);
    if ((s = tool_opt(argc, argv, "BPP"))) bpp = (ULONG)atoi(s);

    if (!tool_open(&env) || !tool_bringup(&env, tool_arg(argc, argv, "POST"))) {
        tool_bringdown(&env);
        return 20;
    }
    printf("VRAM %lu MB, temperature %ld C\n", hw->VramSize >> 20,
           (long)eg_temperature(hw));
    if (!eg_disp_init(hw, &Disp)) {
        printf("display init failed\n");
        rc = 20;
        goto out;
    }
    for (i = 0; i < Disp.NumConn; ++i)
        printf("  %lu: %-5s sensed %s\n", i, eg_conn_name(Disp.Conn[i].Type),
               eg_conn_sensed(hw, &Disp, (int)i) ? "yes" : "no");
    if (tool_arg(argc, argv, "EDID")) {
        for (i = 0; i < Disp.NumConn; ++i) {
            UBYTE e[128];
            struct EgTiming t;
            if (!eg_ddc_read(hw, &Disp.Conn[i].Ddc, 0, e)) {
                printf("  %lu: no EDID\n", i);
                continue;
            }
            printf("  %lu: EDID %c%c%c product %04x", i,
                   '@' + ((e[8] >> 2) & 31), '@' + (((e[8] & 3) << 3) | (e[9] >> 5)),
                   '@' + (e[9] & 31), e[10] | (e[11] << 8));
            if (eg_edid_timing(e, &t))
                printf(", preferred %ux%u %lu kHz", t.HDisp, t.VDisp, t.ClockKHz);
            printf("\n");
        }
    }
    if (tool_arg(argc, argv, "LIST"))
        goto out;

    s = tool_opt(argc, argv, "OUT");
    if (!s || !stricmp(s, "VGA"))
        conn = eg_conn_find(&Disp, EG_CONN_VGA);
    else if (!stricmp(s, "DVI")) {
        conn = eg_conn_find(&Disp, EG_CONN_DVI_D);
        if (conn < 0)
            conn = eg_conn_find(&Disp, EG_CONN_DVI_I);
        for (i = 0; conn >= 0 && i < Disp.NumConn; ++i)
            if ((Disp.Conn[i].Type == EG_CONN_DVI_I || Disp.Conn[i].Type == EG_CONN_DVI_D) &&
                !Disp.Conn[i].Analog) {
                conn = (int)i;
                break;
            }
    } else if (!stricmp(s, "HDMI"))
        conn = eg_conn_find(&Disp, EG_CONN_HDMI);
    if (conn < 0) {
        printf("no such output\n");
        rc = 10;
        goto out;
    }
    if (tool_arg(argc, argv, "OFF")) {
        Disp.ActiveConn = (BYTE)conn;
        Disp.ActiveCrtc = 0;
        Disp.On = 1;
        eg_dpms(hw, &Disp, FALSE);
        printf("output off\n");
        goto out;
    }
    for (m = 0; m < (int)(sizeof(Modes) / sizeof(Modes[0])); ++m)
        if (Modes[m].w == w && Modes[m].h == h && Modes[m].hz == hz)
            break;
    if (m == (int)(sizeof(Modes) / sizeof(Modes[0]))) {
        printf("unknown mode %ux%u@%u\n", w, h, hz);
        rc = 10;
        goto out;
    }
    switch (bpp) {
    case 8: fmt = EG_FMT_CLUT8; break;
    case 15: fmt = pc ? EG_FMT_RGB555_LE : EG_FMT_RGB555_BE; break;
    case 16: fmt = pc ? EG_FMT_RGB565_LE : EG_FMT_RGB565_BE; break;
    default: fmt = pc ? EG_FMT_BGRA8888_LE : EG_FMT_ARGB8888_BE; break;
    }
    pitch = (w * eg_fmt_bpp(fmt) + 255) & ~255UL;
    /* program with the output off, picture first, then enable */
    if (!eg_mode_set(hw, &Disp, 0, conn, &Modes[m].t, 0, pitch / eg_fmt_bpp(fmt),
                     fmt, FALSE)) {
        printf("mode set failed\n");
        rc = 10;
        goto out;
    }
    if (fmt == EG_FMT_CLUT8) {
        UBYTE pal[16 * 3];
        for (i = 0; i < 8; ++i) {
            pal[i * 3] = (UBYTE)(Bars[i] >> 16);
            pal[i * 3 + 1] = (UBYTE)(Bars[i] >> 8);
            pal[i * 3 + 2] = (UBYTE)Bars[i];
            pal[24 + i * 3] = pal[24 + i * 3 + 1] = pal[24 + i * 3 + 2] = (UBYTE)(i * 255 / 7);
        }
        eg_lut_set(hw, 0, 0, 16, pal);
        eg_lut_set(hw, 0, 255, 1, (const UBYTE *)"\xff\xff\xff");
    }
    Draw(hw, fmt, w, h, pitch);
    eg_dpms(hw, &Disp, TRUE);

    /* refresh rate from the frame counter over ~1 s */
    eg_wait_vblank(hw, 0);
    f0 = eg_frame_count(hw, 0);
    t0 = tool_ticks();
    Delay(50);
    eg_wait_vblank(hw, 0);
    f1 = eg_frame_count(hw, 0);
    us = tool_ticks_to_us(&env, tool_ticks() - t0);
    {
        ULONG hz100 = us >= 1000 ? (f1 - f0) * 100000UL / (us / 1000) : 0;
        ULONG exp100 = (Modes[m].t.ClockKHz * 1000UL /
                        ((ULONG)Modes[m].t.HTotal * Modes[m].t.VTotal / 100UL));
        printf("%ux%u@%u %lu-bit %s on %s: %lu frames in %lu us = %lu.%02lu Hz "
               "(expected %lu.%02lu), vpos %lu\n", w, h, hz, bpp, pc ? "PC" : "BE",
               eg_conn_name(Disp.Conn[conn].Type), f1 - f0, us, hz100 / 100,
               hz100 % 100, exp100 / 100, exp100 % 100, eg_vpos(hw, 0));
    }
    printf("CRTC_CONTROL %08lx GRPH_CONTROL %08lx SWAP %08lx PITCH %lu\n",
           eg_rd32(hw, EVERGREEN_CRTC_CONTROL), eg_rd32(hw, EVERGREEN_GRPH_CONTROL),
           eg_rd32(hw, EVERGREEN_GRPH_SWAP_CONTROL), eg_rd32(hw, EVERGREEN_GRPH_PITCH));
    if (tool_arg(argc, argv, "LUTDUMP")) {
        eg_wr32(hw, EVERGREEN_DC_LUT_RW_MODE, 0);
        eg_wr32(hw, EVERGREEN_DC_LUT_RW_INDEX, 0);
        for (i = 0; i < 8; ++i)
            printf(" lut[%lu]=%08lx", i, eg_rd32(hw, EVERGREEN_DC_LUT_30_COLOR));
        printf("\n LUT_CONTROL %08lx WRITE_EN %08lx BLACK %08lx %08lx %08lx WHITE %08lx\n",
               eg_rd32(hw, EVERGREEN_DC_LUT_CONTROL), eg_rd32(hw, EVERGREEN_DC_LUT_WRITE_EN_MASK),
               eg_rd32(hw, EVERGREEN_DC_LUT_BLACK_OFFSET_RED), eg_rd32(hw, EVERGREEN_DC_LUT_BLACK_OFFSET_GREEN),
               eg_rd32(hw, EVERGREEN_DC_LUT_BLACK_OFFSET_BLUE), eg_rd32(hw, EVERGREEN_DC_LUT_WHITE_OFFSET_RED));
        printf(" fb[0..3] %08lx %08lx  ramp row %08lx %08lx\n",
               ((volatile ULONG *)hw->Vram)[1], ((volatile ULONG *)hw->Vram)[2],
               ((volatile ULONG *)(hw->Vram + pitch * (h - 10)))[2],
               ((volatile ULONG *)(hw->Vram + pitch * (h - 10)))[100]);
    }
    if ((s = tool_opt(argc, argv, "HOLD")))
        Delay(50 * atoi(s));
    printf("temperature %ld C\n", (long)eg_temperature(hw));
out:
    tool_bringdown(&env);
    return rc;
}
