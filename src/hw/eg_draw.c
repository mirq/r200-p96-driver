/*
 * 2D drawing on the Evergreen 3D engine, after xf86-video-ati evergreen_exa.c
 * (MIT): EVERGREENPrepareSolid/Solid, EVERGREENDoPrepareCopy/AppendCopyVertex,
 * the overlapping-copy path through a temporary surface, and finish_op.
 * State emission is the copied evergreen_accel.c (src/hw/xati).
 *
 * Byte order: vertices and pens are written by the 68k as native longs; the
 * vertex fetch swaps 8-in-32, the colour buffer of a fill swaps 8-in-16 /
 * 8-in-32 like X on big-endian hosts. Copies need no swap: texture fetch and
 * colour write use the same format, so the bits round-trip unchanged.
 * Shader words and ALU constants are little-endian only: written swapped.
 */
#include "xati/xati_compat.h"
#include "eg_draw.h"
#include "eg_unorm.h"

#define SOLID_VS 0
#define SOLID_PS 512
#define COPY_VS  1024
#define COPY_PS  1536
#define SHADER_BYTES 2048

static ULONG I2F(LONG n)
{
    ULONG s = 0, e = 150, m;
    if (n == 0)
        return 0;
    if (n < 0) {
        s = 0x80000000UL;
        n = -n;
    }
    m = (ULONG)n;
    while (m >= 0x01000000UL) {   /* not reached for screen coordinates */
        m >>= 1;
        ++e;
    }
    while (!(m & 0x00800000UL)) {
        m <<= 1;
        --e;
    }
    return s | (e << 23) | (m & 0x007fffffUL);
}

static RADEONInfoPtr Info(struct EgDraw *d)
{
    return (RADEONInfoPtr)d->Info;
}

UBYTE eg_minterm_rop3(UBYTE m)
{
    /* rtg.library passes the minterm's significant nibble in bits 3..0:
     * bit 3 = S&D, 2 = S&~D, 1 = ~S&D, 0 = ~S&~D - the ROP3 layout for
     * (S, D) at P = 0 and P = 1 (GeForce7200.chip uses the same formula) */
    return (UBYTE)((m & 0x0f) * 0x11);
}

static void WriteShaders(struct EgDraw *d, ULONG off)
{
    uint32_t buf[128];
    volatile ULONG *dst = (volatile ULONG *)(d->Hw->Vram + off);
    static const int place[4] = { SOLID_VS, SOLID_PS, COPY_VS, COPY_PS };
    int k, i, n;

    for (k = 0; k < 4; ++k) {
        memset(buf, 0, sizeof(buf));
        switch (k) {
        case 0: n = evergreen_solid_vs(CHIP_FAMILY_CEDAR, buf); break;
        case 1: n = evergreen_solid_ps(CHIP_FAMILY_CEDAR, buf); break;
        case 2: n = evergreen_copy_vs(CHIP_FAMILY_CEDAR, buf); break;
        default: n = evergreen_copy_ps(CHIP_FAMILY_CEDAR, buf); break;
        }
        /* buf holds cpu_to_le32() words: on the 68k a long write puts them
         * in memory little-endian, as the shader fetch expects */
        for (i = 0; i < n && i < 128; ++i)
            dst[place[k] / 4 + i] = buf[i];
    }
}

BOOL eg_draw_init(struct EgDraw *d, struct EgHw *hw, struct EgCp *cp,
                  ULONG shaderOff, ULONG streamOff, ULONG streamSize,
                  ULONG tempOff, ULONG tempSize)
{
    RADEONInfoPtr info;
    struct radeon_accel_state *st;

    if (sizeof(RADEONInfoRec) > sizeof(d->InfoMem) ||
        sizeof(struct radeon_accel_state) > sizeof(d->StateMem))
        return FALSE;
    memset(d, 0, sizeof(*d));
    d->Hw = hw;
    d->Cp = cp;
    d->Info = d->InfoMem;
    d->State = d->StateMem;
    info = Info(d);
    st = (struct radeon_accel_state *)d->State;
    info->cs = cp;
    info->accel_state = st;
    info->ChipFamily = CHIP_FAMILY_CEDAR;
    info->num_banks = 4;
    st->vbo.vb_start_op = -1;
    st->cbuf.vb_start_op = -1;
    d->ShaderGpu = hw->VramGpuBase + shaderOff;
    d->StreamOff = streamOff;
    d->StreamSize = streamSize;
    d->StreamPos = 0;
    d->TempOff = tempOff;
    d->TempSize = tempSize;
    {
        /* banks: MC_ARB_RAMCFG NOOFBANK (bits 0:1): 4/8/16 */
        ULONG ramcfg = eg_rd32(hw, 0x2760);
        static const int banks[4] = { 4, 8, 16, 16 };
        info->num_banks = banks[ramcfg & 3];
    }
    if (shaderOff + SHADER_BYTES > hw->ApertureLimit ||
        streamOff + streamSize > hw->ApertureLimit)
        return FALSE;
    WriteShaders(d, shaderOff);
    d->Ready = cp->Ready;
    return d->Ready;
}

void eg_draw_invalidate(struct EgDraw *d)
{
    ((struct radeon_accel_state *)d->State)->XInited3D = 0;
}

/* space in the stream area (vertices, constants), 256-byte aligned */
static volatile ULONG *Stream(struct EgDraw *d, ULONG bytes, ULONG *gpu)
{
    ULONG pos = (d->StreamPos + 255) & ~255UL;

    if (pos + bytes > d->StreamSize) {
        /* wrap: everything that read the old contents must be done */
        eg_cp_idle(d->Cp);
        pos = 0;
    }
    d->StreamPos = pos + bytes;
    *gpu = d->Hw->VramGpuBase + d->StreamOff + pos;
    return (volatile ULONG *)(d->Hw->Vram + d->StreamOff + pos);
}

/* Place a rectangle of a surface on a 256-byte aligned base: returns the
 * base GPU address and the x bias in pixels; FALSE if it does not fit. */
static BOOL Place(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                  WORD w, WORD h, ULONG *base, ULONG *xoff, ULONG *pitch)
{
    ULONG a, p;

    if (!s->Bpp || (s->BytesPerRow % (8UL * s->Bpp)) || x < 0 || y < 0 ||
        w <= 0 || h <= 0 || x + w > s->Width || y + h > s->Height)
        return FALSE;
    p = s->BytesPerRow / s->Bpp;
    a = s->Offset + (ULONG)y * s->BytesPerRow + (ULONG)x * s->Bpp;
    *base = d->Hw->VramGpuBase + (a & ~255UL);
    *xoff = (a & 255UL) / s->Bpp;
    *pitch = p;
    if ((a & 255UL) % s->Bpp || *xoff + (ULONG)w > p || p > 16384 ||
        (ULONG)h > 16384)
        return FALSE;
    return TRUE;
}

static void Scissors(RADEONInfoPtr info, int w, int h)
{
    evergreen_set_generic_scissor(info, 0, 0, w, h);
    evergreen_set_screen_scissor(info, 0, 0, w, h);
    evergreen_set_window_scissor(info, 0, 0, w, h);
}

static void Target(RADEONInfoPtr info, ULONG base, ULONG pitch, ULONG h,
                   UBYTE bpp, UBYTE rop3, BOOL swap)
{
    cb_config_t cb;

    CLEAR(cb);
    cb.id = 0;
    cb.w = pitch;
    cb.h = h;
    cb.base = base;
    if (bpp == 1) {
        cb.format = COLOR_8;
        cb.comp_swap = 3;
    } else if (bpp == 2) {
        cb.format = COLOR_5_6_5;
        cb.comp_swap = 2;
        if (swap)
            cb.endian = ENDIAN_8IN16;
    } else {
        cb.format = COLOR_8_8_8_8;
        cb.comp_swap = 1;
        if (swap)
            cb.endian = ENDIAN_8IN32;
    }
    cb.source_format = EXPORT_4C_16BPC;
    cb.blend_clamp = 1;
    cb.pmask = 0xf;
    cb.rop = rop3;
    cb.array_mode = 0;
    cb.non_disp_tiling = 1;
    evergreen_set_render_target(info, &cb, RADEON_GEM_DOMAIN_VRAM);
}

static void Shaders(struct EgDraw *d, ULONG vs, ULONG ps)
{
    RADEONInfoPtr info = Info(d);
    shader_config_t vs_conf, ps_conf;

    CLEAR(vs_conf);
    CLEAR(ps_conf);
    vs_conf.shader_addr = d->ShaderGpu + vs;
    vs_conf.shader_size = 512;
    vs_conf.num_gprs = 2;
    vs_conf.stack_size = 0;
    evergreen_vs_setup(info, &vs_conf, RADEON_GEM_DOMAIN_VRAM);
    ps_conf.shader_addr = d->ShaderGpu + ps;
    ps_conf.shader_size = 512;
    ps_conf.num_gprs = 1;
    ps_conf.stack_size = 0;
    ps_conf.clamp_consts = 0;
    ps_conf.export_mode = 2;
    evergreen_ps_setup(info, &ps_conf, RADEON_GEM_DOMAIN_VRAM);
}

static void Finish(struct EgDraw *d, ULONG vbGpu, ULONG vbBytes, ULONG vtxSize,
                   ULONG dstBytes)
{
    struct radeon_accel_state *st = (struct radeon_accel_state *)d->State;

    st->vbo.vb_start_op = (LONG)vbGpu;
    st->vbo.vb_offset = vbGpu + vbBytes;
    /* finish_op flushes the colour buffer from GPU address 0 (X relies on a
     * relocation to add the buffer address, which we do not have): flush
     * the whole range so a following texture read sees the data */
    (void)dstBytes;
    st->dst_size = 0xffffffffUL;
    st->dst_obj.domain = RADEON_GEM_DOMAIN_VRAM;
    evergreen_finish_op(Info(d), (int)vtxSize);
    eg_cp_commit(d->Cp);
    d->Ops++;
}

BOOL eg_draw_fill(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                  WORD w, WORD h, ULONG pen, UBYTE rop3)
{
    RADEONInfoPtr info = Info(d);
    ScrnInfoPtr pScrn = info;
    ULONG base, xoff, pitch, cgpu, vgpu, r, g, b, a;
    volatile ULONG *c, *v;

    if (!d->Ready || d->Cp->Dead || !Place(d, s, x, y, w, h, &base, &xoff, &pitch))
        return FALSE;
    /* pen as raw pixel bits, decomposed in the target format's fields */
    if (s->Bpp == 1) {
        r = g = b = 0;
        a = eg_unorm8[pen & 0xff];
    } else if (s->Bpp == 2) {
        r = eg_unorm5[(pen >> 11) & 31];
        g = eg_unorm6[(pen >> 5) & 63];
        b = eg_unorm5[pen & 31];
        a = 0x3f800000UL;
    } else {
        a = eg_unorm8[(pen >> 24) & 0xff];
        r = eg_unorm8[(pen >> 16) & 0xff];
        g = eg_unorm8[(pen >> 8) & 0xff];
        b = eg_unorm8[pen & 0xff];
    }
    c = Stream(d, 256 + 32, &cgpu);
    c[0] = eg_swap32(r);   /* ALU constants are read little-endian */
    c[1] = eg_swap32(g);
    c[2] = eg_swap32(b);
    c[3] = eg_swap32(a);
    v = c + 64;
    vgpu = cgpu + 256;
    v[0] = I2F((LONG)xoff);       v[1] = I2F(0);
    v[2] = I2F((LONG)xoff);       v[3] = I2F(h);
    v[4] = I2F((LONG)(xoff + w)); v[5] = I2F(h);

    evergreen_set_default_state(info);
    Scissors(info, (int)pitch, h);
    Shaders(d, SOLID_VS, SOLID_PS);
    Target(info, base, pitch, (ULONG)h, s->Bpp, rop3, TRUE);
    evergreen_set_spi(info, 0, 0);
    /* constant buffer (evergreen_set_alu_consts without its in-place swap) */
    BEGIN_BATCH(7 + 3 + 3);
    PACK3(IT_SURFACE_SYNC, 4);
    E32(SH_ACTION_ENA_bit);
    E32(1);
    E32(cgpu >> 8);
    E32(10);
    EREG(SQ_ALU_CONST_BUFFER_SIZE_PS_0, 1);
    EREG(SQ_ALU_CONST_CACHE_PS_0, cgpu >> 8);
    END_BATCH();
    Finish(d, vgpu, 24, 8, pitch * h * s->Bpp);
    return !d->Cp->Dead;
}

static void CopyState(struct EgDraw *d, ULONG sbase, ULONG spitch, ULONG sh,
                      ULONG dbase, ULONG dpitch, ULONG dh, UBYTE bpp, UBYTE rop3)
{
    RADEONInfoPtr info = Info(d);
    tex_resource_t tex;
    tex_sampler_t samp;

    evergreen_set_default_state(info);
    Scissors(info, (int)dpitch, (int)dh);
    Shaders(d, COPY_VS, COPY_PS);
    CLEAR(tex);
    tex.id = 0;
    tex.w = spitch;
    tex.h = sh;
    tex.pitch = spitch;
    tex.depth = 0;
    tex.dim = SQ_TEX_DIM_2D;
    tex.base = sbase;
    tex.mip_base = sbase;
    tex.size = spitch * sh * bpp;
    if (bpp == 1) {
        tex.format = FMT_8;
        tex.dst_sel_x = SQ_SEL_1;
        tex.dst_sel_y = SQ_SEL_1;
        tex.dst_sel_z = SQ_SEL_1;
        tex.dst_sel_w = SQ_SEL_X;
    } else if (bpp == 2) {
        tex.format = FMT_5_6_5;
        tex.dst_sel_x = SQ_SEL_Z;
        tex.dst_sel_y = SQ_SEL_Y;
        tex.dst_sel_z = SQ_SEL_X;
        tex.dst_sel_w = SQ_SEL_1;
    } else {
        tex.format = FMT_8_8_8_8;
        tex.dst_sel_x = SQ_SEL_Z;
        tex.dst_sel_y = SQ_SEL_Y;
        tex.dst_sel_z = SQ_SEL_X;
        tex.dst_sel_w = SQ_SEL_W;
    }
    tex.array_mode = 0;
    evergreen_set_tex_resource(info, &tex, RADEON_GEM_DOMAIN_VRAM);
    CLEAR(samp);
    samp.id = 0;
    samp.clamp_x = SQ_TEX_CLAMP_LAST_TEXEL;
    samp.clamp_y = SQ_TEX_CLAMP_LAST_TEXEL;
    samp.clamp_z = SQ_TEX_WRAP;
    samp.xy_mag_filter = SQ_TEX_XY_FILTER_POINT;
    samp.xy_min_filter = SQ_TEX_XY_FILTER_POINT;
    samp.mc_coord_truncate = 1;
    samp.z_filter = SQ_TEX_Z_FILTER_NONE;
    samp.mip_filter = 0;
    evergreen_set_tex_sampler(info, &samp);
    /* copies keep the bits as they are: no swap on either side */
    Target(info, dbase, dpitch, dh, bpp, rop3, FALSE);
    evergreen_set_spi(info, 0, 1);
}

static BOOL CopyOnce(struct EgDraw *d, ULONG sbase, ULONG sx, ULONG spitch,
                     ULONG sh, ULONG dbase, ULONG dx, ULONG dpitch, ULONG dh,
                     WORD w, WORD h, UBYTE bpp, UBYTE rop3)
{
    ULONG vgpu;
    volatile ULONG *v = Stream(d, 48, &vgpu);

    v[0] = I2F((LONG)dx);         v[1] = I2F(0);
    v[2] = I2F((LONG)sx);         v[3] = I2F(0);
    v[4] = I2F((LONG)dx);         v[5] = I2F(h);
    v[6] = I2F((LONG)sx);         v[7] = I2F(h);
    v[8] = I2F((LONG)(dx + w));   v[9] = I2F(h);
    v[10] = I2F((LONG)(sx + w));  v[11] = I2F(h);
    CopyState(d, sbase, spitch, sh, dbase, dpitch, dh, bpp, rop3);
    Finish(d, vgpu, 48, 16, dpitch * dh * bpp);
    return !d->Cp->Dead;
}

BOOL eg_draw_copy(struct EgDraw *d, const struct EgSurf *src, WORD sx, WORD sy,
                  const struct EgSurf *dst, WORD dx, WORD dy, WORD w, WORD h,
                  UBYTE rop3)
{
    ULONG sb, sxo, sp, db, dxo, dp, s0, s1, d0, d1;

    if (!d->Ready || d->Cp->Dead || src->Bpp != dst->Bpp ||
        !Place(d, src, sx, sy, w, h, &sb, &sxo, &sp) ||
        !Place(d, dst, dx, dy, w, h, &db, &dxo, &dp))
        return FALSE;
    /* byte ranges touched: overlapping copies go through the temp surface
     * (the engine gives no ordering guarantee between texels and pixels) */
    s0 = src->Offset + (ULONG)sy * src->BytesPerRow;
    s1 = s0 + (ULONG)(h - 1) * src->BytesPerRow + (ULONG)(sx + w) * src->Bpp;
    s0 += (ULONG)sx * src->Bpp;
    d0 = dst->Offset + (ULONG)dy * dst->BytesPerRow;
    d1 = d0 + (ULONG)(h - 1) * dst->BytesPerRow + (ULONG)(dx + w) * dst->Bpp;
    d0 += (ULONG)dx * dst->Bpp;
    if (s0 < d1 && d0 < s1) {
        ULONG tp = (((ULONG)w + 63) & ~63UL);
        ULONG tbase = d->Hw->VramGpuBase + d->TempOff;
        if (tp * h * src->Bpp > d->TempSize)
            return FALSE;
        if (!CopyOnce(d, sb, sxo, sp, (ULONG)h, tbase, 0, tp, (ULONG)h, w, h,
                      src->Bpp, 0xCC))
            return FALSE;
        /* the second pass reads what the first wrote */
        return CopyOnce(d, tbase, 0, tp, (ULONG)h, db, dxo, dp, (ULONG)h, w, h,
                        src->Bpp, rop3);
    }
    return CopyOnce(d, sb, sxo, sp, (ULONG)h, db, dxo, dp, (ULONG)h, w, h,
                    src->Bpp, rop3);
}
