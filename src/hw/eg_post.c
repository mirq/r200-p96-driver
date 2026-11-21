/*
 * POST and memory controller for Cedar, after Linux evergreen.c (MIT):
 * radeon_card_posted, atom_asic_init, evergreen_init_golden_registers,
 * evergreen_mc_stop/program/resume, evergreen_mc_init.
 */
#include "eg_hw.h"
#include "eg_regs.h"
#include "eg_post.h"
#include "eg_atom.h"
#include "eg_golden.h"

const ULONG eg_crtc_offsets[6] = {
    0x0000, 0x79f0 - 0x6df0, 0x105f0 - 0x6df0,
    0x111f0 - 0x6df0, 0x11df0 - 0x6df0, 0x129f0 - 0x6df0
};

BOOL eg_posted(struct EgHw *hw)
{
    ULONG reg = 0;
    int i;

    for (i = 0; i < EG_NUM_CRTC; ++i)
        reg |= eg_rd32(hw, EVERGREEN_CRTC_CONTROL + eg_crtc_offsets[i]);
    if (reg & EG_CRTC_MASTER_EN)
        return TRUE;
    return eg_rd32(hw, CONFIG_MEMSIZE) != 0;
}

static void Sequence(struct EgHw *hw, const ULONG *seq, ULONG count)
{
    ULONG i;

    for (i = 0; i + 2 < count; i += 3) {
        ULONG reg = seq[i], and_mask = seq[i + 1], or_mask = seq[i + 2], tmp;
        if (and_mask == 0xffffffffUL)
            tmp = or_mask;
        else
            tmp = (eg_rd32(hw, reg) & ~and_mask) | or_mask;
        eg_wr32(hw, reg, tmp);
    }
}

BOOL eg_post(struct EgHw *hw)
{
    int r;

    if (!hw->Atom)
        return FALSE;
    r = eg_atom_asic_init(hw);
    if (r) {
        eg_log(hw, "post: ASIC_Init failed (%d)\n", r);
        return FALSE;
    }
    Sequence(hw, cedar_golden_registers, CEDAR_GOLDEN_REGISTERS_COUNT);
    Sequence(hw, evergreen_golden_registers2, EVERGREEN_GOLDEN_REGISTERS2_COUNT);
    Sequence(hw, cedar_mgcg_init, CEDAR_MGCG_INIT_COUNT);
    hw->VramSize = eg_rd32(hw, CONFIG_MEMSIZE) * 1024UL * 1024UL;
    eg_log(hw, "post: done, CONFIG_MEMSIZE %lu MB\n",
           (unsigned long)(hw->VramSize >> 20));
    return hw->VramSize != 0;
}

BOOL eg_mc_info(struct EgHw *hw, ULONG *channels, ULONG *chansize)
{
    ULONG ramcfg = eg_rd32(hw, MC_ARB_RAMCFG);
    ULONG chmap = eg_rd32(hw, MC_SHARED_CHMAP);
    static const UBYTE chans[8] = { 1, 2, 4, 8, 1, 1, 1, 1 };

    if (chansize)
        *chansize = (ramcfg & MC_ARB_RAMCFG_CHANSIZE_OVERRIDE) ? 16 :
                    (ramcfg & MC_ARB_RAMCFG_CHANSIZE_MASK) ? 64 : 32;
    if (channels)
        *channels = chans[(chmap & NOOFCHAN_MASK) >> NOOFCHAN_SHIFT];
    hw->VramSize = eg_rd32(hw, CONFIG_MEMSIZE) * 1024UL * 1024UL;
    return hw->VramSize != 0;
}

static BOOL WaitMcIdle(struct EgHw *hw)
{
    ULONG i;

    for (i = 0; i < 100000UL; ++i) {
        ULONG v = eg_rd32(hw, SRBM_STATUS);
        if (v == 0xffffffffUL)
            return FALSE;
        if (!(v & SRBM_MC_BUSY_MASK))
            return TRUE;
        eg_delay(hw, 1);
    }
    return FALSE;
}

void eg_irq_off(struct EgHw *hw)
{
    int i;

    eg_wr32(hw, CP_INT_CNTL, 0);
    eg_wr32(hw, GRBM_INT_CNTL, 0);
    eg_wr32(hw, SRBM_INT_CNTL, 0);
    eg_wr32(hw, IH_RB_CNTL, eg_rd32(hw, IH_RB_CNTL) & ~1UL);
    eg_wr32(hw, IH_CNTL, eg_rd32(hw, IH_CNTL) & ~1UL);
    for (i = 0; i < EG_NUM_CRTC; ++i) {
        eg_wr32(hw, INT_MASK + eg_crtc_offsets[i], 0);
        eg_wr32(hw, GRPH_INT_CONTROL + eg_crtc_offsets[i], 0);
    }
    for (i = 0; i < 6; ++i)
        eg_wr32(hw, DC_HPD1_INT_CONTROL + i * EG_HPD_STRIDE,
                eg_rd32(hw, DC_HPD1_INT_CONTROL + i * EG_HPD_STRIDE) &
                    ~(1UL << 16));
}

BOOL eg_mc_program(struct EgHw *hw)
{
    ULONG start = hw->VramGpuBase, end, tmp, blackout, i, j;
    ULONG vga_hdp;

    if (!hw->VramSize)
        return FALSE;
    end = start + hw->VramSize - 1;

    /* HDP init (Linux: "Initialize HDP") */
    for (i = 0, j = 0; i < 32; i++, j += 0x18) {
        eg_wr32(hw, 0x2c14 + j, 0);
        eg_wr32(hw, 0x2c18 + j, 0);
        eg_wr32(hw, 0x2c1c + j, 0);
        eg_wr32(hw, 0x2c20 + j, 0);
        eg_wr32(hw, 0x2c24 + j, 0);
    }
    eg_wr32(hw, HDP_REG_COHERENCY_FLUSH_CNTL, 0);

    /* mc_stop: VGA render off, CRTCs off, CPU access off, blackout */
    vga_hdp = eg_rd32(hw, VGA_HDP_CONTROL);
    (void)vga_hdp;
    eg_wr32(hw, AVIVO_VGA_RENDER_CONTROL, 0);
    for (i = 0; i < EG_NUM_CRTC; ++i) {
        tmp = eg_rd32(hw, EVERGREEN_CRTC_CONTROL + eg_crtc_offsets[i]);
        if (tmp & EG_CRTC_MASTER_EN) {
            eg_wr32(hw, EVERGREEN_CRTC_UPDATE_LOCK + eg_crtc_offsets[i], 1);
            eg_wr32(hw, EVERGREEN_CRTC_CONTROL + eg_crtc_offsets[i],
                    tmp & ~EG_CRTC_MASTER_EN);
            eg_wr32(hw, EVERGREEN_CRTC_UPDATE_LOCK + eg_crtc_offsets[i], 0);
        }
    }
    if (!WaitMcIdle(hw))
        eg_log(hw, "mc: not idle before programming\n");
    blackout = eg_rd32(hw, MC_SHARED_BLACKOUT_CNTL);
    if ((blackout & BLACKOUT_MODE_MASK) != 1) {
        eg_wr32(hw, BIF_FB_EN, 0);
        eg_wr32(hw, MC_SHARED_BLACKOUT_CNTL,
                (blackout & ~BLACKOUT_MODE_MASK) | 1);
    }
    eg_delay(hw, 100);

    /* lock out the VGA aperture */
    eg_wr32(hw, VGA_HDP_CONTROL, VGA_MEMORY_DISABLE);
    eg_wr32(hw, MC_VM_SYSTEM_APERTURE_LOW_ADDR, start >> 12);
    eg_wr32(hw, MC_VM_SYSTEM_APERTURE_HIGH_ADDR, end >> 12);
    eg_wr32(hw, MC_VM_SYSTEM_APERTURE_DEFAULT_ADDR, start >> 12);
    tmp = ((end >> 24) & 0xFFFF) << 16;
    tmp |= (start >> 24) & 0xFFFF;
    eg_wr32(hw, MC_VM_FB_LOCATION, tmp);
    eg_wr32(hw, HDP_NONSURFACE_BASE, start >> 8);
    eg_wr32(hw, HDP_NONSURFACE_INFO, (2UL << 7) | (1UL << 30));
    eg_wr32(hw, HDP_NONSURFACE_SIZE, 0x3FFFFFFFUL);
    eg_wr32(hw, MC_VM_AGP_BASE, 0);
    eg_wr32(hw, MC_VM_AGP_TOP, 0x0FFFFFFFUL);
    eg_wr32(hw, MC_VM_AGP_BOT, 0x0FFFFFFFUL);
    if (!WaitMcIdle(hw))
        eg_log(hw, "mc: not idle after programming\n");

    /* mc_resume: surface addresses, VGA base, unblackout, CPU access on */
    for (i = 0; i < EG_NUM_CRTC; ++i) {
        eg_wr32(hw, EVERGREEN_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH + eg_crtc_offsets[i], 0);
        eg_wr32(hw, EVERGREEN_GRPH_SECONDARY_SURFACE_ADDRESS_HIGH + eg_crtc_offsets[i], 0);
        eg_wr32(hw, EVERGREEN_GRPH_PRIMARY_SURFACE_ADDRESS + eg_crtc_offsets[i], start);
        eg_wr32(hw, EVERGREEN_GRPH_SECONDARY_SURFACE_ADDRESS + eg_crtc_offsets[i], start);
    }
    eg_wr32(hw, EVERGREEN_VGA_MEMORY_BASE_ADDRESS_HIGH, 0);
    eg_wr32(hw, EVERGREEN_VGA_MEMORY_BASE_ADDRESS, start);
    tmp = eg_rd32(hw, MC_SHARED_BLACKOUT_CNTL);
    eg_wr32(hw, MC_SHARED_BLACKOUT_CNTL, tmp & ~BLACKOUT_MODE_MASK);
    eg_wr32(hw, BIF_FB_EN, FB_READ_EN | FB_WRITE_EN);
    /* VGA stays off: we own all of VRAM (rv515_vga_render_disable) */
    eg_wr32(hw, AVIVO_VGA_RENDER_CONTROL,
            eg_rd32(hw, AVIVO_VGA_RENDER_CONTROL) & ~AVIVO_VGA_VSTATUS_CNTL_MASK);
    return TRUE;
}

void eg_hdp_flush(struct EgHw *hw)
{
    eg_fast_wr32(hw, HDP_MEM_COHERENCY_FLUSH_CNTL, 1);
}

LONG eg_temperature(struct EgHw *hw)
{
    ULONG t = (eg_rd32(hw, CG_MULT_THERMAL_STATUS) & ASIC_T_MASK) >> ASIC_T_SHIFT;

    LONG c;

    /* Linux evergreen_get_temp: 9-bit two's complement, 0.5 degree units */
    if (t & 0x400)
        return -256;
    if (t & 0x200)
        return 255;
    c = (t & 0x100) ? (LONG)((t & 0x1ff) | ~0x1ffUL) : (LONG)(t & 0xff);
    return c / 2;
}
