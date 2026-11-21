/*
 * eg2d - 2D on the 3D engine: the big-endian go/no-go (Gate 4).
 *
 *   eg2d [N=20000] [SHOW]
 *
 * For 8, 16 and 32-bit surfaces (68k-native byte order), checks by readback:
 * fills with distinct-byte pens, ROP fills (invert, xor), copies of a
 * distinct-byte pattern (aligned, unaligned x, overlapping, xor ROP), then
 * times N small fills. SHOW also draws on a 640x480x32 screen for the camera.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <proto/dos.h>

#include "eg_setup.h"
#include "eg_cp.h"
#include "eg_draw.h"
#include "eg_layout.h"
#include "eg_mode.h"
#include "eg_post.h"
#include "eg_regs.h"

static struct EgCp Cp;
static struct EgDraw Draw;
static struct EgDisplay Disp;
static int Fails, Checks;

#define SURF_OFF 0x01000000UL   /* 16 MB into VRAM */
#define SW 256
#define SH 64

static ULONG Get(struct EgHw *hw, const struct EgSurf *s, int x, int y)
{
    volatile UBYTE *p = hw->Vram + s->Offset + (ULONG)y * s->BytesPerRow + (ULONG)x * s->Bpp;
    if (s->Bpp == 1) return *p;
    if (s->Bpp == 2) return *(volatile UWORD *)p;
    return *(volatile ULONG *)p;
}

static void Put(struct EgHw *hw, const struct EgSurf *s, int x, int y, ULONG v)
{
    volatile UBYTE *p = hw->Vram + s->Offset + (ULONG)y * s->BytesPerRow + (ULONG)x * s->Bpp;
    if (s->Bpp == 1) *p = (UBYTE)v;
    else if (s->Bpp == 2) *(volatile UWORD *)p = (UWORD)v;
    else *(volatile ULONG *)p = v;
}

static ULONG Pat(int x, int y, int bpp)
{
    ULONG v = (ULONG)(x * 7 + y * 131) * 0x01030507UL + 0x10203040UL;
    return bpp == 1 ? (v & 0xff) : bpp == 2 ? (v & 0xffff) : v;
}

static ULONG Mask(int bpp)
{
    return bpp == 1 ? 0xff : bpp == 2 ? 0xffff : 0xffffffffUL;
}

static void Expect(const char *what, struct EgHw *hw, const struct EgSurf *s,
                   int x, int y, int w, int h, ULONG (*f)(int, int, int, void *), void *u)
{
    int i, j, bad = 0;
    ULONG fx = 0, fy = 0, got = 0, want = 0;

    for (j = y; j < y + h; ++j)
        for (i = x; i < x + w; ++i) {
            ULONG g = Get(hw, s, i, j), e = f(i, j, s->Bpp, u) & Mask(s->Bpp);
            if (g != e) {
                if (!bad) { fx = i; fy = j; got = g; want = e; }
                ++bad;
            }
        }
    ++Checks;
    if (bad) {
        ++Fails;
        printf("  FAIL %-28s %d-bit: %d bad, first (%lu,%lu) %08lx want %08lx\n",
               what, s->Bpp * 8, bad, fx, fy, got, want);
    } else
        printf("  ok   %-28s %d-bit\n", what, s->Bpp * 8);
}

static ULONG ConstF(int x, int y, int b, void *u) { (void)x; (void)y; (void)b; return *(ULONG *)u; }
static ULONG PatF(int x, int y, int b, void *u) { int *o = u; return Pat(x - o[0], y - o[1], b); }
static ULONG XorF(int x, int y, int b, void *u) { int *o = u; return Pat(x - o[0], y - o[1], b) ^ (ULONG)o[2]; }

static const UBYTE MonoRows[4][4] = {
    { 0x80, 0x00, 0x00, 0x01 },
    { 0x12, 0x34, 0x56, 0x78 },
    { 0xf0, 0x0f, 0xaa, 0x55 },
    { 0x01, 0x80, 0xc3, 0x3c },
};

static BOOL Sync(void);

/* 1-bit expansion: which texel bit lands on which pixel (MSB-first wanted) */
static void TestMono(struct EgHw *hw, int bpp, ULONG pitchBits, int transparent, int show)
{
    struct EgSurf s;
    ULONG fg = bpp == 1 ? 0xa5 : bpp == 2 ? 0xf81f : 0x11223344UL;
    ULONG bg = bpp == 1 ? 0x3c : bpp == 2 ? 0x07e0 : 0x55667788UL;
    ULONG pre = bpp == 1 ? 0x99 : bpp == 2 ? 0x9999 : 0x99999999UL;
    ULONG gpu, bad = 0;
    volatile UBYTE *m;
    int i, j;

    s.Offset = SURF_OFF;
    s.BytesPerRow = SW * bpp;
    s.Width = SW;
    s.Height = SH;
    s.Bpp = (UBYTE)bpp;
    for (j = 0; j < 8; ++j) for (i = 0; i < 64; ++i) Put(hw, &s, i, j, pre);
    m = eg_draw_upload(&Draw, pitchBits / 8 * 4, &gpu);
    if (!m) { printf("  FAIL upload\n"); ++Fails; return; }
    for (j = 0; j < 4; ++j)
        for (i = 0; i < 4; ++i)
            m[(ULONG)j * (pitchBits / 8) + i] = eg_bitrev[MonoRows[j][i]];
    eg_draw_expand(&Draw, &s, 8, 2, 32, 4, gpu, pitchBits, 32, 4, 0, 0, fg, bg,
                   transparent, 0xCC);
    Sync();
    for (j = 0; j < 4; ++j) {
        char line[40];
        for (i = 0; i < 32; ++i) {
            ULONG g = Get(hw, &s, 8 + i, 2 + j);
            int bit = (MonoRows[j][i >> 3] >> (7 - (i & 7))) & 1;
            ULONG want = bit ? fg : transparent ? pre : bg;
            line[i] = g == fg ? '#' : g == bg ? '.' : g == pre ? ' ' : '?';
            if (g != want) ++bad;
        }
        line[32] = 0;
        if (show || bad)
            printf("    row %d |%s|  want %02x%02x%02x%02x\n", j, line, MonoRows[j][0],
                   MonoRows[j][1], MonoRows[j][2], MonoRows[j][3]);
    }
    /* untouched around it */
    for (i = 0; i < 64; ++i)
        if (Get(hw, &s, i, 1) != pre || Get(hw, &s, i, 6) != pre) ++bad;
    if (Get(hw, &s, 7, 3) != pre || Get(hw, &s, 40, 3) != pre) ++bad;
    ++Checks;
    if (bad) {
        ++Fails;
        printf("  FAIL expand %s %d-bit pitch %lu: %lu bad (sample %08lx)\n",
               transparent ? "transparent" : "opaque", bpp * 8, pitchBits, bad,
               Get(hw, &s, 8, 2));
    } else
        printf("  ok   expand %s %d-bit pitch %lu\n", transparent ? "transparent" : "opaque",
               bpp * 8, pitchBits);
}

static BOOL Sync(void)
{
    return eg_cp_idle(&Cp);
}

static void TestBpp(struct EgHw *hw, int bpp)
{
    struct EgSurf s;
    ULONG pen = bpp == 1 ? 0x5a : bpp == 2 ? 0x1234 : 0x11223344UL, v;
    int i, j, o[3];

    s.Offset = SURF_OFF;
    s.BytesPerRow = SW * bpp;
    s.Width = SW;
    s.Height = SH;
    s.Bpp = (UBYTE)bpp;

    /* fill */
    for (j = 0; j < SH; ++j) for (i = 0; i < SW; ++i) Put(hw, &s, i, j, 0);
    eg_draw_fill(&Draw, &s, 8, 4, 64, 16, pen, 0xCC);
    Sync();
    Expect("fill (distinct bytes)", hw, &s, 8, 4, 64, 16, ConstF, &pen);
    v = 0;
    Expect("fill leaves outside alone", hw, &s, 72, 4, 8, 16, ConstF, &v);
    /* invert the filled block in place (ROP3 Dn) */
    eg_draw_fill(&Draw, &s, 8, 4, 64, 16, 0, 0x55);
    Sync();
    v = ~pen & Mask(bpp);
    Expect("invert (ROP Dn)", hw, &s, 8, 4, 64, 16, ConstF, &v);
    /* unaligned x (bias inside the 256-byte base) */
    eg_draw_fill(&Draw, &s, 3, 30, 5, 3, pen, 0xCC);
    Sync();
    Expect("fill at odd x", hw, &s, 3, 30, 5, 3, ConstF, &pen);

    /* copy of a distinct-byte pattern */
    for (j = 0; j < SH; ++j) for (i = 0; i < SW; ++i) Put(hw, &s, i, j, Pat(i, j, bpp));
    eg_draw_copy(&Draw, &s, 0, 0, &s, 128, 0, 100, 20, 0xCC);
    Sync();
    o[0] = 128; o[1] = 0;
    Expect("copy (distinct bytes)", hw, &s, 128, 0, 100, 20, PatF, o);
    eg_draw_copy(&Draw, &s, 1, 21, &s, 133, 25, 77, 9, 0xCC);
    Sync();
    o[0] = 132; o[1] = 4;
    Expect("copy at odd x", hw, &s, 133, 25, 77, 9, PatF, o);
    /* overlapping: shift right by 3 and down by 1 */
    for (j = 0; j < SH; ++j) for (i = 0; i < SW; ++i) Put(hw, &s, i, j, Pat(i, j, bpp));
    eg_draw_copy(&Draw, &s, 10, 40, &s, 13, 41, 60, 12, 0xCC);
    Sync();
    o[0] = 3; o[1] = 1;
    Expect("overlapping copy", hw, &s, 13, 41, 60, 12, PatF, o);
    /* ROP copy: dst = src xor dst, dst cleared to a constant first */
    for (j = 0; j < SH; ++j) for (i = 0; i < SW; ++i) Put(hw, &s, i, j, Pat(i, j, bpp));
    eg_draw_fill(&Draw, &s, 140, 40, 50, 10, Mask(bpp) & 0x0f0f0f0fUL, 0xCC);
    eg_draw_copy(&Draw, &s, 0, 0, &s, 140, 40, 50, 10, eg_minterm_rop3(0x06));
    Sync();
    o[0] = 140; o[1] = 40; o[2] = (int)(Mask(bpp) & 0x0f0f0f0fUL);
    Expect("copy minterm 0x60 (xor)", hw, &s, 140, 40, 50, 10, XorF, o);
}

int main(int argc, char **argv)
{
    struct ToolEnv env;
    struct EgHw *hw = &env.Hw;
    ULONG priv, n = 20000, i, t0, us;
    const char *s;
    int rc = 0;

    if ((s = tool_opt(argc, argv, "N"))) n = (ULONG)atol(s);
    if (!tool_open(&env) || !tool_bringup(&env, tool_arg(argc, argv, "POST"))) {
        tool_bringdown(&env);
        return 20;
    }
    priv = EG_PRIV_BASE(hw->ApertureLimit);
    eg_gfx_reset(hw);
    eg_gpu_init(hw);
    if (!eg_cp_init(&Cp, hw, priv + EG_PRIV_RING, EG_RING_SIZE, priv + EG_PRIV_FENCE) ||
        !eg_draw_init(&Draw, hw, &Cp, priv + EG_PRIV_SHADERS, priv + EG_PRIV_STREAM,
                      EG_STREAM_SIZE, EG_GPU_TEMP(hw->ApertureSize), EG_GPU_TEMP_SIZE)) {
        printf("engine init failed\n");
        rc = 20;
        goto out;
    }
    if (tool_arg(argc, argv, "MONO")) {
        ULONG pb = 2048;
        int show = tool_arg(argc, argv, "SHOWBITS");
        if ((s = tool_opt(argc, argv, "ENDIAN"))) Draw.MonoEndian = (ULONG)atol(s);
        if ((s = tool_opt(argc, argv, "PITCH"))) pb = (ULONG)atol(s);
        printf("1-bit texture, endian %lu, pitch %lu bits\n", Draw.MonoEndian, pb);
        if (tool_arg(argc, argv, "PITCHES")) {
            static const ULONG p[] = { 32, 64, 128, 256, 512, 1024 };
            for (i = 0; i < 6; ++i)
                TestMono(hw, 4, p[i], 0, 0);
        }
        TestMono(hw, 4, pb, 0, show);
        TestMono(hw, 4, pb, 1, show);
        TestMono(hw, 2, pb, 0, 0);
        TestMono(hw, 2, pb, 1, 0);
        TestMono(hw, 1, pb, 0, 0);
        TestMono(hw, 1, pb, 1, 0);
        printf("%d of %d checks passed\n", Checks - Fails, Checks);
        goto done;
    }
    if (tool_arg(argc, argv, "SEQ")) {
        /* rtg.library's order: fill, fill, overlapping copy, then wait */
        struct EgSurf sc = { SURF_OFF, 768, 768, 300, 1, { 0 } };
        int k;
        for (k = 0; k < 2; ++k) {
            ULONG a = 3, b = 4;
            int o2[3] = { 10, 0, 0 };
            for (i = 0; i < 300; ++i) { int x; for (x = 0; x < 768; ++x) Put(hw, &sc, x, (int)i, 0); }
            eg_draw_fill(&Draw, &sc, 20, 80, 20, 20, a, 0xCC);
            eg_draw_fill(&Draw, &sc, 40, 80, 20, 20, b, 0xCC);
            if (k == 1) Sync();
            eg_draw_copy(&Draw, &sc, 20, 80, &sc, 30, 80, 40, 20, 0xCC);
            Sync();
            printf("%s: pixel(35,90)=%lu (3) pixel(55,90)=%lu (4)\n", k ? "with sync" : "no sync",
                   Get(hw, &sc, 35, 90), Get(hw, &sc, 55, 90));
            (void)o2;
        }
        goto done;
    }
    TestBpp(hw, 1);
    TestBpp(hw, 2);
    TestBpp(hw, 4);
    printf("%d of %d checks passed\n", Checks - Fails, Checks);

    {
        struct EgSurf sf = { SURF_OFF, SW * 4, SW, SH, 4, { 0 } };
        t0 = tool_ticks();
        for (i = 0; i < n && !Cp.Dead; ++i)
            eg_draw_fill(&Draw, &sf, (WORD)(i & 127), (WORD)((i >> 7) & 31), 16, 16, i, 0xCC);
        Sync();
        us = tool_ticks_to_us(&env, tool_ticks() - t0);
        printf("%lu 16x16 fills in %lu ms (%lu us each), ring dead: %s\n", i,
               us / 1000, i ? us / i : 0, Cp.Dead ? "YES" : "no");
    }
    if (tool_arg(argc, argv, "SHOW") && eg_disp_init(hw, &Disp)) {
        static const struct EgTiming t = { 25175, 640, 656, 752, 800, 480, 490, 492, 525,
                                           EG_SYNC_NH | EG_SYNC_NV };
        struct EgSurf scr = { 0, 640 * 4, 640, 480, 4, { 0 } };
        int conn = eg_conn_find(&Disp, EG_CONN_VGA);
        eg_mode_set(hw, &Disp, 0, conn, &t, 0, 640, EG_FMT_ARGB8888_BE, TRUE);
        eg_draw_fill(&Draw, &scr, 0, 0, 640, 480, 0x00202020UL, 0xCC);
        for (i = 0; i < 8; ++i)
            eg_draw_fill(&Draw, &scr, (WORD)(20 + i * 75), 20, 60, 200,
                         i & 1 ? 0x00ff0000UL >> (8 * (i % 3)) : 0x00ffffffUL >> (8 * (i % 3)), 0xCC);
        eg_draw_copy(&Draw, &scr, 0, 0, &scr, 0, 250, 640, 200, 0xCC);
        eg_draw_fill(&Draw, &scr, 100, 300, 440, 100, 0, 0x55);
        Sync();
        printf("screen: bars top, copy below with an inverted band\n");
    }
done:
    printf("GRBM_STATUS %08lx, temperature %ld C\n", eg_rd32(hw, GRBM_STATUS),
           (long)eg_temperature(hw));
    if (Fails)
        rc = 10;
out:
    tool_bringdown(&env);
    return rc;
}
