/*
 * eg3ddemo - a 3D client of Evergreen.chip's hand-off API
 * (include/evergreen3d.h): builds an indirect buffer itself (with the same
 * xf86-video-ati state code the 2D path uses), draws two textured triangles
 * into a 640x480 32-bit Picasso96 screen through Eg3DLock/Submit/Wait, and
 * checks pixels by readback.
 *
 *   eg3ddemo [HOLD=<s>]
 *
 * Big-endian: the checkerboard texture, the vertices and the screen are
 * 68k-native (ENDIAN_8IN32 on texture, vertex fetch and colour buffer); the
 * IB is plain longs; only the shader words are swapped (cpu_to_le32).
 */
#include "p96_api.h"
#include "xati_compat.h"
#include "eg_cp.h"
#include "evergreen3d.h"

struct Library *Eg3DBase;

#define IB_OFF    0x00000UL
#define SH_OFF    0x10000UL
#define VB_OFF    0x20000UL
#define TEX_OFF   0x40000UL
#define TEX_W     64

static ULONG I2F(LONG n)
{
    ULONG s = 0, e = 150, m;
    if (!n) return 0;
    if (n < 0) { s = 0x80000000UL; n = -n; }
    m = (ULONG)n;
    while (!(m & 0x00800000UL)) { m <<= 1; --e; }
    return s | (e << 23) | (m & 0x007fffffUL);
}

static ULONG Texel(int u, int v)
{
    return (((u >> 3) ^ (v >> 3)) & 1) ? 0xffff0000UL : 0xffffff00UL;
}

int main(int argc, char **argv)
{
    struct Eg3DInfo info;
    struct EgHw hw;
    struct EgCp ib;
    RADEONInfoRec xi;
    struct radeon_accel_state st;
    ScrnInfoPtr pScrn = &xi;
    struct List *modes;
    struct P96Mode *mode;
    struct Screen *screen = NULL;
    struct TagItem mt[] = {
        {P96MA_MinWidth, 640}, {P96MA_MinHeight, 480}, {P96MA_MinDepth, 24},
        {P96MA_MaxWidth, 640}, {P96MA_MaxHeight, 480}, {P96MA_MaxDepth, 32},
        {P96MA_FormatsAllowed, RGBFF_A8R8G8B8}, {TAG_DONE, 0}};
    ULONG displayId = (ULONG)INVALID_ID, mem, bpr, scr, i, j, fence, bad = 0, checked = 0;
    volatile ULONG *p;
    uint32_t sh[128];
    LONG hold = 5;
    int rc = 20, n;


    for (i = 1; i < (ULONG)argc; ++i)
        if (!strnicmp(argv[i], "HOLD=", 5))
            hold = atol(argv[i] + 5);
    P96Base = OpenLibrary((CONST_STRPTR)"Picasso96API.library", 2);
    Eg3DBase = OpenLibrary((CONST_STRPTR)"Evergreen.chip", 1);
    if (!P96Base || !Eg3DBase) {
        printf("need Picasso96API.library and a loaded Evergreen.chip\n");
        goto out;
    }
    memset(&info, 0, sizeof(info));
    if (!Eg3DGetInfo(&info)) {
        printf("Eg3DGetInfo failed (acceleration off?)\n");
        goto out;
    }
    printf("Eg3D v%lu: aperture %08lx (%lu MB of %lu MB), scratch %08lx+%lu KB, "
           "GPU-only %08lx+%lu MB, reserve %lu MB\n", info.Version, (ULONG)info.Aperture,
           info.ApertureSize >> 20, info.VramSize >> 20, info.ScratchOffset,
           info.ScratchSize >> 10, info.GpuOnlyOffset, info.GpuOnlySize >> 20,
           info.ReserveSize >> 20);

    modes = p96AllocModeListTagList(mt);
    if (modes) {
        for (mode = (struct P96Mode *)modes->lh_Head; mode->Node.ln_Succ;
             mode = (struct P96Mode *)mode->Node.ln_Succ)
            if ((ULONG)(mode->DisplayID & 0xff000000UL) == 0x50000000UL) {
                displayId = mode->DisplayID;
                break;
            }
        p96FreeModeList(modes);
    }
    {
        struct TagItem stags[] = {
            {P96SA_DisplayID, displayId}, {P96SA_Width, 640}, {P96SA_Height, 480},
            {P96SA_Depth, 24}, {P96SA_RGBFormat, RGBFB_A8R8G8B8},
            {P96SA_Title, (ULONG)"Evergreen 3D demo"}, {P96SA_ShowTitle, FALSE},
            {TAG_DONE, 0}};
        if (displayId != (ULONG)INVALID_ID)
            screen = p96OpenScreenTagList(stags);
    }
    if (!screen) {
        printf("no 640x480x32 Evergreen screen\n");
        goto out;
    }
    mem = p96GetBitMapAttr(screen->RastPort.BitMap, P96BMA_MEMORY);
    bpr = p96GetBitMapAttr(screen->RastPort.BitMap, P96BMA_BYTESPERROW);
    scr = mem - (ULONG)info.Aperture;
    printf("screen at VRAM %08lx, %lu bytes per row\n", scr, bpr);
    if ((scr & 255) || (bpr & 255)) {
        printf("screen not 256-byte aligned\n");
        goto out;
    }

    /* background, texture, shaders, vertices: all written by the CPU */
    for (j = 0; j < 480; ++j) {
        p = (volatile ULONG *)(mem + j * bpr);
        for (i = 0; i < 640; ++i)
            p[i] = 0xff202040UL;
    }
    p = (volatile ULONG *)((ULONG)info.Aperture + info.ScratchOffset + TEX_OFF);
    for (j = 0; j < TEX_W; ++j)
        for (i = 0; i < TEX_W; ++i)
            p[j * TEX_W + i] = Texel((int)i, (int)j);
    p = (volatile ULONG *)((ULONG)info.Aperture + info.ScratchOffset + SH_OFF);
    memset(sh, 0, sizeof(sh));
    n = evergreen_copy_vs(CHIP_FAMILY_CEDAR, sh);
    for (i = 0; i < (ULONG)n; ++i) p[i] = sh[i];
    memset(sh, 0, sizeof(sh));
    n = evergreen_copy_ps(CHIP_FAMILY_CEDAR, sh);
    for (i = 0; i < (ULONG)n; ++i) p[128 + i] = sh[i];
    /* two triangles: pos (x, y), texcoord (u, v) in texels (unnormalized) */
    {
        static const LONG tri[6][4] = {
            {100, 60, 0, 0}, {540, 60, 64, 0}, {100, 420, 0, 64},
            {540, 80, 64, 2}, {540, 420, 64, 64}, {120, 420, 2, 64},
        };
        p = (volatile ULONG *)((ULONG)info.Aperture + info.ScratchOffset + VB_OFF);
        for (i = 0; i < 6; ++i)
            for (j = 0; j < 4; ++j)
                p[i * 4 + j] = I2F(tri[i][j]);
    }

    /* build the indirect buffer: an EgCp whose "ring" is the IB area */
    memset(&hw, 0, sizeof(hw));
    memset(&ib, 0, sizeof(ib));
    ib.Hw = &hw;
    ib.Ring = (volatile ULONG *)((ULONG)info.Aperture + info.ScratchOffset + IB_OFF);
    ib.RingDw = 0x10000 / 4;
    memset(&xi, 0, sizeof(xi));
    memset(&st, 0, sizeof(st));
    xi.cs = &ib;
    xi.accel_state = &st;
    xi.ChipFamily = CHIP_FAMILY_CEDAR;
    xi.num_banks = 4;
    {
        ULONG gpu = info.VramGpuBase + info.ScratchOffset;
        shader_config_t vs, ps;
        tex_resource_t tex;
        tex_sampler_t samp;
        cb_config_t cb;

        evergreen_set_default_state(pScrn);
        evergreen_set_generic_scissor(pScrn, 0, 0, 640, 480);
        evergreen_set_screen_scissor(pScrn, 0, 0, 640, 480);
        evergreen_set_window_scissor(pScrn, 0, 0, 640, 480);
        CLEAR(vs);
        vs.shader_addr = gpu + SH_OFF;
        vs.shader_size = 512;
        vs.num_gprs = 2;
        evergreen_vs_setup(pScrn, &vs, RADEON_GEM_DOMAIN_VRAM);
        CLEAR(ps);
        ps.shader_addr = gpu + SH_OFF + 512;
        ps.shader_size = 512;
        ps.num_gprs = 1;
        ps.export_mode = 2;
        evergreen_ps_setup(pScrn, &ps, RADEON_GEM_DOMAIN_VRAM);
        CLEAR(tex);
        tex.id = 0;
        tex.w = TEX_W;
        tex.h = TEX_W;
        tex.pitch = TEX_W;
        tex.dim = SQ_TEX_DIM_2D;
        tex.base = tex.mip_base = gpu + TEX_OFF;
        tex.size = TEX_W * TEX_W * 4;
        tex.format = FMT_8_8_8_8;
        tex.dst_sel_x = SQ_SEL_Z;
        tex.dst_sel_y = SQ_SEL_Y;
        tex.dst_sel_z = SQ_SEL_X;
        tex.dst_sel_w = SQ_SEL_W;
        tex.endian = SQ_ENDIAN_8IN32;
        evergreen_set_tex_resource(pScrn, &tex, RADEON_GEM_DOMAIN_VRAM);
        CLEAR(samp);
        samp.clamp_x = samp.clamp_y = SQ_TEX_CLAMP_LAST_TEXEL;
        samp.clamp_z = SQ_TEX_WRAP;
        samp.xy_mag_filter = samp.xy_min_filter = SQ_TEX_XY_FILTER_POINT;
        samp.mc_coord_truncate = 1;
        samp.z_filter = SQ_TEX_Z_FILTER_NONE;
        evergreen_set_tex_sampler(pScrn, &samp);
        CLEAR(cb);
        cb.w = bpr / 4;
        cb.h = 480;
        cb.base = info.VramGpuBase + scr;
        cb.format = COLOR_8_8_8_8;
        cb.comp_swap = 1;
        cb.endian = ENDIAN_8IN32;
        cb.source_format = EXPORT_4C_16BPC;
        cb.blend_clamp = 1;
        cb.pmask = 0xf;
        cb.rop = 0xCC;
        cb.non_disp_tiling = 1;
        evergreen_set_render_target(pScrn, &cb, RADEON_GEM_DOMAIN_VRAM);
        evergreen_set_spi(pScrn, 0, 1);
        st.vbo.vb_start_op = (LONG)(gpu + VB_OFF);
        st.vbo.vb_offset = gpu + VB_OFF + 6 * 16;
        st.dst_size = 0xffffffffUL;
        st.prim_type = DI_PT_TRILIST;
        evergreen_finish_op(pScrn, 16);
    }
    printf("IB: %lu dwords\n", ib.Wptr);

    if (!Eg3DLock()) {
        printf("Eg3DLock failed\n");
        goto out;
    }
    fence = Eg3DSubmit(info.ScratchOffset + IB_OFF, ib.Wptr);
    i = fence && Eg3DWait(fence);
    Eg3DUnlock();
    printf("submit: fence %lu %s\n", fence, i ? "passed" : "FAILED");
    if (!i)
        goto out;

    /* readback: inside the first triangle the texel is point-sampled at
     * u = (x-100)*64/440, v = (y-60)*64/360; outside, the background */
    for (j = 70; j < 400; j += 37)
        for (i = 110; i + (j - 60) * 440 / 360 < 520; i += 41) {
            ULONG got = ((volatile ULONG *)(mem + j * bpr))[i];
            ULONG u = ((i - 100) * 64 + 32) / 440, v = ((j - 60) * 64 + 32) / 360;
            ULONG want = Texel((int)u, (int)v);
            ++checked;
            /* sampling falls on a cell edge for some pixels: accept a
             * neighbouring texel, never anything else */
            if (got != want && got != Texel((int)u + 1, (int)v) &&
                got != Texel((int)u, (int)v + 1) && got != Texel((int)u - 1, (int)v) &&
                got != Texel((int)u, (int)v - 1))
                ++bad;
        }
    {
        ULONG bg = ((volatile ULONG *)(mem + 20 * bpr))[20];
        printf("readback: %lu of %lu texels right, background %08lx (%s)\n",
               checked - bad, checked, bg, bg == 0xff202040UL ? "ok" : "CHANGED");
        rc = (bad || bg != 0xff202040UL) ? 10 : 0;
    }
    Delay(50 * hold);
out:
    if (screen)
        p96CloseScreen(screen);
    if (Eg3DBase)
        CloseLibrary(Eg3DBase);
    if (P96Base)
        CloseLibrary(P96Base);
    return rc;
}
