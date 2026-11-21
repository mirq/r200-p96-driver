/*
 * Graphics engine and command processor for Cedar, after Linux evergreen.c
 * (MIT): evergreen_gpu_init (Cedar branch), evergreen_cp_load_microcode,
 * evergreen_cp_resume, evergreen_cp_start, evergreen_ring_ib_execute,
 * evergreen_fence_ring_emit, r600_ring_test/r600_ib_test.
 *
 * Differences from Linux, all forced by the Amiga bus: the ring, indirect
 * buffers and fences are in VRAM (no GART, nothing behind the bridge may
 * master the Amiga bus), there is no read-pointer write-back, no
 * interrupts. The 68k writes the ring as native longs (BUF_SWAP_32BIT).
 */
#include "eg_hw.h"
#define RADEON_PACKET_TYPE0 0
#define RADEON_PACKET_TYPE3 3
#include "eg_evergreend.h"
#include "eg_cp.h"
#include "eg_post.h"
#include "eg_blit_state.h"

#define R600_RCU_INDEX 0x0100
#define R600_RCU_DATA  0x0104
#define HDP_MEM_FLUSH  0x5480
/* EVENT_WRITE_EOP fields (Linux r600d.h) */
#define EVENT_TYPE(x)  ((ULONG)(x) << 0)
#define EVENT_INDEX(x) ((ULONG)(x) << 8)
#define DATA_SEL(x)    ((ULONG)(x) << 29)
#define INT_SEL(x)     ((ULONG)(x) << 24)
#define CACHE_FLUSH_AND_INV_EVENT_TS (0x14 << 0)
#define EG_PACKET2     0x80000000UL

static ULONG RcuRead(struct EgHw *hw, ULONG reg)
{
    eg_wr32(hw, R600_RCU_INDEX, reg & 0x1fff);
    return eg_rd32(hw, R600_RCU_DATA);
}

void eg_gpu_init(struct EgHw *hw)
{
    /* Cedar configuration (Linux evergreen_gpu_init, CHIP_CEDAR) */
    const ULONG max_gprs = 256, max_threads = 192, max_stack = 256;
    const ULONG sx_sets = 4, sx_export = 128, sx_pos = 32, sx_smx = 96;
    const ULONG sq_num_cf_insts = 1, max_simds = 2, max_backends = 1;
    const ULONG ps_threads = 96;
    ULONG gb_addr_config = CEDAR_GB_ADDR_CONFIG_GOLDEN;
    ULONG tmp, i, j, disabled_rb, sq_config, other;

    for (i = 0, j = 0; i < 32; i++, j += 0x18) {
        eg_wr32(hw, 0x2c14 + j, 0);
        eg_wr32(hw, 0x2c18 + j, 0);
        eg_wr32(hw, 0x2c1c + j, 0);
        eg_wr32(hw, 0x2c20 + j, 0);
        eg_wr32(hw, 0x2c24 + j, 0);
    }
    eg_wr32(hw, GRBM_CNTL, GRBM_READ_TIMEOUT(0xff));
    eg_wr32(hw, SRBM_INT_CNTL, 0x1);
    eg_wr32(hw, SRBM_INT_ACK, 0x1);
    (void)eg_rd32(hw, MC_SHARED_CHMAP);

    /* render backends: efuse straps for Cedar..Hemlock */
    disabled_rb = ((RcuRead(hw, 0x204) & 0xf) << 4) |
                  ((RcuRead(hw, 0x203) & 0xf0000000UL) >> 28);
    if ((disabled_rb & 1) == 1)
        disabled_rb &= ~1UL;    /* "if all the backends are disabled" */

    /* SIMDs (only reported) */
    eg_wr32(hw, GRBM_GFX_INDEX, INSTANCE_BROADCAST_WRITES | SE_INDEX(0));
    eg_wr32(hw, RLC_GFX_INDEX, INSTANCE_BROADCAST_WRITES | SE_INDEX(0));
    tmp = (eg_rd32(hw, CC_GC_SHADER_PIPE_CONFIG) & 0xffff0000UL) >> 16;
    tmp |= 0xffffffffUL << max_simds;
    eg_log(hw, "gpu: disabled RB mask %02lx, SIMD disable %04lx\n",
           (unsigned long)disabled_rb, (unsigned long)(tmp & 0xffff));
    eg_wr32(hw, GRBM_GFX_INDEX, INSTANCE_BROADCAST_WRITES | SE_BROADCAST_WRITES);
    eg_wr32(hw, RLC_GFX_INDEX, INSTANCE_BROADCAST_WRITES | SE_BROADCAST_WRITES);

    eg_wr32(hw, GB_ADDR_CONFIG, gb_addr_config);
    eg_wr32(hw, DMIF_ADDR_CONFIG, gb_addr_config);
    eg_wr32(hw, HDP_ADDR_CONFIG, gb_addr_config);
    eg_wr32(hw, DMA_TILING_CONFIG, gb_addr_config);
    eg_wr32(hw, UVD_UDEC_ADDR_CONFIG, gb_addr_config);
    eg_wr32(hw, UVD_UDEC_DB_ADDR_CONFIG, gb_addr_config);
    eg_wr32(hw, UVD_UDEC_DBW_ADDR_CONFIG, gb_addr_config);
    /* r6xx_remap_render_backend with one RB on 2 pipes: all pipes -> RB0 */
    (void)max_backends;
    eg_wr32(hw, GB_BACKEND_MAP, 0);
    eg_wr32(hw, CGTS_SYS_TCC_DISABLE, 0);
    eg_wr32(hw, CGTS_TCC_DISABLE, 0);
    eg_wr32(hw, CGTS_USER_SYS_TCC_DISABLE, 0);
    eg_wr32(hw, CGTS_USER_TCC_DISABLE, 0);

    eg_wr32(hw, CP_QUEUE_THRESHOLDS, ROQ_IB1_START(0x16) | ROQ_IB2_START(0x2b));
    eg_wr32(hw, CP_MEQ_THRESHOLDS, STQ_SPLIT(0x30));
    eg_wr32(hw, TA_CNTL_AUX, DISABLE_CUBE_ANISO | SYNC_GRADIENT | SYNC_WALKER |
                             SYNC_ALIGNER);
    eg_wr32(hw, SX_DEBUG_1, eg_rd32(hw, SX_DEBUG_1) | ENABLE_NEW_SMX_ADDRESS);
    tmp = eg_rd32(hw, SMX_DC_CTL0);
    tmp &= ~NUMBER_OF_SETS(0x1ff);
    tmp |= NUMBER_OF_SETS(sx_sets);
    eg_wr32(hw, SMX_DC_CTL0, tmp);
    eg_wr32(hw, SMX_SAR_CTL0, 0x00010000);
    eg_wr32(hw, SX_EXPORT_BUFFER_SIZES,
            COLOR_BUFFER_SIZE((sx_export / 4) - 1) |
            POSITION_BUFFER_SIZE((sx_pos / 4) - 1) |
            SMX_BUFFER_SIZE((sx_smx / 4) - 1));
    eg_wr32(hw, PA_SC_FIFO_SIZE, SC_PRIM_FIFO_SIZE(0x40) |
                                 SC_HIZ_TILE_FIFO_SIZE(0x30) |
                                 SC_EARLYZ_TILE_FIFO_SIZE(0x130));
    eg_wr32(hw, VGT_NUM_INSTANCES, 1);
    eg_wr32(hw, SPI_CONFIG_CNTL, 0);
    eg_wr32(hw, SPI_CONFIG_CNTL_1, VTX_DONE_DELAY(4));
    eg_wr32(hw, CP_PERFMON_CNTL, 0);
    eg_wr32(hw, SQ_MS_FIFO_SIZES, CACHE_FIFO_SIZE(16 * sq_num_cf_insts) |
                                  FETCH_FIFO_HIWATER(0x4) |
                                  DONE_FIFO_HIWATER(0xe0) |
                                  ALU_UPDATE_FIFO_HIWATER(0x8));
    sq_config = eg_rd32(hw, SQ_CONFIG);
    sq_config &= ~(PS_PRIO(3) | VS_PRIO(3) | GS_PRIO(3) | ES_PRIO(3));
    sq_config |= EXPORT_SRC_C | PS_PRIO(0) | VS_PRIO(1) | GS_PRIO(2) | ES_PRIO(3);
    sq_config &= ~VC_ENABLE;    /* Cedar: no vertex cache */

    other = (((max_threads - ps_threads) / 6) / 8) * 8;
    eg_wr32(hw, SQ_CONFIG, sq_config);
    eg_wr32(hw, SQ_GPR_RESOURCE_MGMT_1,
            NUM_PS_GPRS((max_gprs - 8) * 12 / 32) |
            NUM_VS_GPRS((max_gprs - 8) * 6 / 32) | NUM_CLAUSE_TEMP_GPRS(4));
    eg_wr32(hw, SQ_GPR_RESOURCE_MGMT_2,
            NUM_GS_GPRS((max_gprs - 8) * 4 / 32) |
            NUM_ES_GPRS((max_gprs - 8) * 4 / 32));
    eg_wr32(hw, SQ_GPR_RESOURCE_MGMT_3,
            NUM_HS_GPRS((max_gprs - 8) * 3 / 32) |
            NUM_LS_GPRS((max_gprs - 8) * 3 / 32));
    eg_wr32(hw, SQ_THREAD_RESOURCE_MGMT,
            NUM_PS_THREADS(ps_threads) | NUM_VS_THREADS(other) |
            NUM_GS_THREADS(other) | NUM_ES_THREADS(other));
    eg_wr32(hw, SQ_THREAD_RESOURCE_MGMT_2,
            NUM_HS_THREADS(other) | NUM_LS_THREADS(other));
    eg_wr32(hw, SQ_STACK_RESOURCE_MGMT_1,
            NUM_PS_STACK_ENTRIES(max_stack / 6) | NUM_VS_STACK_ENTRIES(max_stack / 6));
    eg_wr32(hw, SQ_STACK_RESOURCE_MGMT_2,
            NUM_GS_STACK_ENTRIES(max_stack / 6) | NUM_ES_STACK_ENTRIES(max_stack / 6));
    eg_wr32(hw, SQ_STACK_RESOURCE_MGMT_3,
            NUM_HS_STACK_ENTRIES(max_stack / 6) | NUM_LS_STACK_ENTRIES(max_stack / 6));
    eg_wr32(hw, SQ_DYN_GPR_CNTL_PS_FLUSH_REQ, 0);
    eg_wr32(hw, SQ_LDS_RESOURCE_MGMT, eg_rd32(hw, SQ_LDS_RESOURCE_MGMT));
    eg_wr32(hw, PA_SC_FORCE_EOV_MAX_CNTS, FORCE_EOV_MAX_CLK_CNT(4095) |
                                          FORCE_EOV_MAX_REZ_CNT(255));
    eg_wr32(hw, VGT_CACHE_INVALIDATION, CACHE_INVALIDATION(TC_ONLY) |
                                        AUTO_INVLD_EN(ES_AND_GS_AUTO));
    eg_wr32(hw, VGT_GS_VERTEX_REUSE, 16);
    eg_wr32(hw, PA_SU_LINE_STIPPLE_VALUE, 0);
    eg_wr32(hw, PA_SC_LINE_STIPPLE_STATE, 0);
    eg_wr32(hw, VGT_VERTEX_REUSE_BLOCK_CNTL, 14);
    eg_wr32(hw, VGT_OUT_DEALLOC_CNTL, 16);
    for (i = 0; i < 12; ++i)
        eg_wr32(hw, CB_COLOR0_BASE + i * 0x3c, 0);
    for (i = SQ_ALU_CONST_BUFFER_SIZE_PS_0; i < 0x28200; i += 4)
        eg_wr32(hw, i, 0);
    for (i = SQ_ALU_CONST_BUFFER_SIZE_HS_0; i < 0x29000; i += 4)
        eg_wr32(hw, i, 0);
    eg_wr32(hw, HDP_MISC_CNTL, eg_rd32(hw, HDP_MISC_CNTL) | HDP_FLUSH_INVALIDATE_CACHE);
    eg_wr32(hw, HDP_HOST_PATH_CNTL, eg_rd32(hw, HDP_HOST_PATH_CNTL));
    eg_wr32(hw, PA_CL_ENHANCE, CLIP_VTX_REORDER_ENA | NUM_CLIP_SEQ(3));
    eg_delay(hw, 50);
}

void eg_gfx_reset(struct EgHw *hw)
{
    eg_wr32(hw, CP_ME_CNTL, CP_ME_HALT | CP_PFP_HALT);
    eg_wr32(hw, GRBM_SOFT_RESET, SOFT_RESET_CB | SOFT_RESET_DB | SOFT_RESET_PA |
            SOFT_RESET_SC | SOFT_RESET_SPI | SOFT_RESET_SH | SOFT_RESET_SX |
            SOFT_RESET_TC | SOFT_RESET_TA | SOFT_RESET_VC | SOFT_RESET_VGT |
            SOFT_RESET_CP);
    (void)eg_rd32(hw, GRBM_SOFT_RESET);
    eg_delay(hw, 50);
    eg_wr32(hw, GRBM_SOFT_RESET, 0);
    (void)eg_rd32(hw, GRBM_SOFT_RESET);
    eg_delay(hw, 50);
}

static ULONG Order2(ULONG v)
{
    ULONG n = 0;
    while ((1UL << n) < v)
        ++n;
    return n;
}

void eg_cp_stop(struct EgCp *cp)
{
    eg_wr32(cp->Hw, CP_ME_CNTL, CP_ME_HALT | CP_PFP_HALT);
    eg_wr32(cp->Hw, SCRATCH_UMSK, 0);
    cp->Ready = 0;
}

static void LoadMicrocode(struct EgCp *cp)
{
    struct EgHw *hw = cp->Hw;
    ULONG i;

    eg_cp_stop(cp);
    eg_wr32(hw, CP_RB_CNTL, BUF_SWAP_32BIT | RB_NO_UPDATE | RB_BLKSZ(15) | RB_BUFSZ(3));
    eg_wr32(hw, CP_PFP_UCODE_ADDR, 0);
    for (i = 0; i < 1120; i++)
        eg_fast_wr32(hw, CP_PFP_UCODE_DATA, eg_pfp_ucode[i]);
    eg_wr32(hw, CP_PFP_UCODE_ADDR, 0);
    eg_wr32(hw, CP_ME_RAM_WADDR, 0);
    for (i = 0; i < 1376; i++)
        eg_fast_wr32(hw, CP_ME_RAM_DATA, eg_me_ucode[i]);
    eg_wr32(hw, CP_PFP_UCODE_ADDR, 0);
    eg_wr32(hw, CP_ME_RAM_WADDR, 0);
    eg_wr32(hw, CP_ME_RAM_RADDR, 0);
}

static ULONG ReadPtr(struct EgCp *cp)
{
    return eg_fast_rd32(cp->Hw, CP_RB_RPTR) & (cp->RingDw - 1);
}

BOOL eg_cp_begin(struct EgCp *cp, ULONG n)
{
    ULONG tries = 0, last = 0xffffffffUL;

    if (cp->Dead || n + 16 >= cp->RingDw)
        return FALSE;
    /* free space as of the last read pointer we fetched: a register read
     * costs ~2 us through the bridges, most packets fit without one */
    if (((cp->LastRptr - cp->Wptr - 1) & (cp->RingDw - 1)) > n + 16)
        return TRUE;
    for (;;) {
        ULONG r = ReadPtr(cp);
        ULONG used = (cp->Wptr - r) & (cp->RingDw - 1);
        cp->LastRptr = r;
        if (cp->RingDw - used > n + 16)
            return TRUE;
        /* progress-based bound: give up after ~200 ms without movement */
        if (r != last) {
            last = r;
            tries = 0;
        } else if (++tries > 2000) {
            eg_log(cp->Hw, "cp: ring stuck at %lu (wptr %lu)\n",
                   (unsigned long)r, (unsigned long)cp->Wptr);
            cp->Dead = 1;
            cp->Timeouts++;
            return FALSE;
        }
        eg_delay(cp->Hw, 100);
    }
}

void eg_cp_commit(struct EgCp *cp)
{
    struct EgHw *hw = cp->Hw;

    if (cp->Wptr == cp->Committed)
        return;
    /* pad to 16 dwords with type-2 NOPs, like radeon_ring_commit */
    while (cp->Wptr & 15)
        eg_cp_out(cp, EG_PACKET2);
    /* make the CPU's VRAM writes visible to the GPU, then kick; reading the
     * last ring dword back keeps the posted writes ordered on the bridge */
    (void)cp->Ring[(cp->Wptr - 1) & (cp->RingDw - 1)];
    eg_fast_wr32(hw, HDP_MEM_FLUSH, 1);
    eg_fast_wr32(hw, CP_RB_WPTR, cp->Wptr);
    (void)eg_fast_rd32(hw, CP_RB_WPTR);
    cp->Committed = cp->Wptr;
}

void eg_cp_set_config(struct EgCp *cp, ULONG reg, ULONG v)
{
    eg_cp_out(cp, PACKET3(PACKET3_SET_CONFIG_REG, 1));
    eg_cp_out(cp, (reg - PACKET3_SET_CONFIG_REG_START) >> 2);
    eg_cp_out(cp, v);
}

void eg_cp_set_context(struct EgCp *cp, ULONG reg, ULONG n)
{
    eg_cp_out(cp, PACKET3(PACKET3_SET_CONTEXT_REG, n));
    eg_cp_out(cp, (reg - PACKET3_SET_CONTEXT_REG_START) >> 2);
}

ULONG eg_cp_fence(struct EgCp *cp)
{
    if (!eg_cp_begin(cp, 16))
        return cp->Seq;
    cp->Seq++;
    /* flush read caches over the GART range (Linux evergreen_fence_ring_emit) */
    eg_cp_out(cp, PACKET3(PACKET3_SURFACE_SYNC, 3));
    eg_cp_out(cp, PACKET3_TC_ACTION_ENA | PACKET3_VC_ACTION_ENA |
                  PACKET3_SH_ACTION_ENA | PACKET3_FULL_CACHE_ENA);
    eg_cp_out(cp, 0xFFFFFFFFUL);
    eg_cp_out(cp, 0);
    eg_cp_out(cp, 10);
    /* EOP event: flush and invalidate CB/DB, then write the sequence */
    eg_cp_out(cp, PACKET3(PACKET3_EVENT_WRITE_EOP, 4));
    eg_cp_out(cp, EVENT_TYPE(CACHE_FLUSH_AND_INV_EVENT_TS) | EVENT_INDEX(5));
    eg_cp_out(cp, cp->FenceGpu & 0xfffffffcUL);
    eg_cp_out(cp, DATA_SEL(1) | INT_SEL(0));
    eg_cp_out(cp, cp->Seq);
    eg_cp_out(cp, 0);
    eg_cp_commit(cp);
    return cp->Seq;
}

BOOL eg_cp_fence_done(struct EgCp *cp, ULONG seq)
{
    /* the GPU writes the dword little-endian */
    ULONG v = eg_swap32(*cp->Fence);
    return (LONG)(v - seq) >= 0;
}

BOOL eg_cp_wait(struct EgCp *cp, ULONG seq)
{
    ULONG tries = 0, lastR = 0xffffffffUL;

    for (;;) {
        ULONG r;
        if (eg_cp_fence_done(cp, seq)) {
            /* the CPU is about to read what the engine wrote: drop stale
             * lines from the host data path (HDP_FLUSH_INVALIDATE_CACHE is
             * set in eg_gpu_init, so the flush also invalidates) */
            eg_fast_wr32(cp->Hw, HDP_MEM_FLUSH, 1);
            (void)eg_fast_rd32(cp->Hw, HDP_MEM_FLUSH);
            return TRUE;
        }
        if (cp->Dead)
            return FALSE;
        r = ReadPtr(cp);
        if (r != lastR) {
            lastR = r;
            tries = 0;
        } else if (++tries > 20000) {   /* ~2 s without CP progress */
            eg_log(cp->Hw, "cp: fence %lu timeout (have %lu, rptr %lu wptr %lu, "
                   "GRBM %08lx)\n", (unsigned long)seq,
                   (unsigned long)eg_swap32(*cp->Fence), (unsigned long)r,
                   (unsigned long)cp->Wptr,
                   (unsigned long)eg_rd32(cp->Hw, GRBM_STATUS));
            cp->Timeouts++;
            cp->Dead = 1;
            return FALSE;
        }
        eg_delay(cp->Hw, 100);
    }
}

BOOL eg_cp_idle(struct EgCp *cp)
{
    return eg_cp_wait(cp, eg_cp_fence(cp));
}

static BOOL Start(struct EgCp *cp)
{
    struct EgHw *hw = cp->Hw;
    ULONG i;

    if (!eg_cp_begin(cp, 7))
        return FALSE;
    eg_cp_out(cp, PACKET3(PACKET3_ME_INITIALIZE, 5));
    eg_cp_out(cp, 0x1);
    eg_cp_out(cp, 0x0);
    eg_cp_out(cp, 4 - 1);                       /* max_hw_contexts - 1 */
    eg_cp_out(cp, PACKET3_ME_INITIALIZE_DEVICE_ID(1));
    eg_cp_out(cp, 0);
    eg_cp_out(cp, 0);
    eg_cp_commit(cp);

    eg_wr32(hw, CP_ME_CNTL, 0xff);

    if (!eg_cp_begin(cp, EG_DEFAULT_STATE_SIZE + 19))
        return FALSE;
    eg_cp_out(cp, PACKET3(PACKET3_PREAMBLE_CNTL, 0));
    eg_cp_out(cp, PACKET3_PREAMBLE_BEGIN_CLEAR_STATE);
    for (i = 0; i < EG_DEFAULT_STATE_SIZE; i++)
        eg_cp_out(cp, eg_default_state[i]);
    eg_cp_out(cp, PACKET3(PACKET3_PREAMBLE_CNTL, 0));
    eg_cp_out(cp, PACKET3_PREAMBLE_END_CLEAR_STATE);
    eg_cp_out(cp, PACKET3(PACKET3_CLEAR_STATE, 0));
    eg_cp_out(cp, 0);
    /* SQ_VTX_BASE_VTX_LOC */
    eg_cp_out(cp, 0xc0026f00);
    eg_cp_out(cp, 0x00000000);
    eg_cp_out(cp, 0x00000000);
    eg_cp_out(cp, 0x00000000);
    /* Clear consts */
    eg_cp_out(cp, 0xc0036f00);
    eg_cp_out(cp, 0x00000bc4);
    eg_cp_out(cp, 0xffffffff);
    eg_cp_out(cp, 0xffffffff);
    eg_cp_out(cp, 0xffffffff);
    eg_cp_out(cp, 0xc0026900);
    eg_cp_out(cp, 0x00000316);
    eg_cp_out(cp, 0x0000000e);  /* VGT_VERTEX_REUSE_BLOCK_CNTL */
    eg_cp_out(cp, 0x00000010);
    eg_cp_commit(cp);
    return TRUE;
}

static BOOL RingTest(struct EgCp *cp)
{
    struct EgHw *hw = cp->Hw;
    ULONG i;

    eg_wr32(hw, SCRATCH_REG0, 0xCAFEDEADUL);
    if (!eg_cp_begin(cp, 3))
        return FALSE;
    eg_cp_set_config(cp, SCRATCH_REG0, 0xDEADBEEFUL);
    eg_cp_commit(cp);
    for (i = 0; i < 10000; i++) {
        if (eg_rd32(hw, SCRATCH_REG0) == 0xDEADBEEFUL) {
            eg_log(hw, "cp: ring test passed after %lu polls\n", (unsigned long)i);
            return TRUE;
        }
        eg_delay(hw, 10);
    }
    eg_log(hw, "cp: ring test failed: scratch %08lx rptr %lu wptr %lu "
           "GRBM %08lx CP_STAT %08lx\n", (unsigned long)eg_rd32(hw, SCRATCH_REG0),
           (unsigned long)ReadPtr(cp), (unsigned long)cp->Wptr,
           (unsigned long)eg_rd32(hw, GRBM_STATUS), (unsigned long)eg_rd32(hw, CP_STAT));
    return FALSE;
}

BOOL eg_cp_ib(struct EgCp *cp, ULONG ibOff, ULONG ndw)
{
    if (!eg_cp_begin(cp, 6))
        return FALSE;
    eg_cp_out(cp, PACKET3(PACKET3_MODE_CONTROL, 0));
    eg_cp_out(cp, 1);
    eg_cp_out(cp, PACKET3(PACKET3_INDIRECT_BUFFER, 2));
    /* bits 1:0 = 2: fetch the IB with the same 32-bit swap as the ring */
    eg_cp_out(cp, ((cp->Hw->VramGpuBase + ibOff) & 0xFFFFFFFCUL) | 2);
    eg_cp_out(cp, 0);
    eg_cp_out(cp, ndw);
    eg_cp_commit(cp);
    return TRUE;
}

BOOL eg_cp_init(struct EgCp *cp, struct EgHw *hw, ULONG ringOff,
                ULONG ringBytes, ULONG fenceOff)
{
    ULONG rb_bufsz, tmp;

    if ((ringOff & 0xff) || (ringBytes & (ringBytes - 1)) || ringBytes < 4096 ||
        ringOff + ringBytes > hw->ApertureLimit ||
        fenceOff + 4 > hw->ApertureLimit || (fenceOff & 3))
        return FALSE;
    cp->Hw = hw;
    cp->Ring = (volatile ULONG *)(hw->Vram + ringOff);
    cp->RingGpu = hw->VramGpuBase + ringOff;
    cp->RingDw = ringBytes / 4;
    cp->Wptr = cp->Committed = 0;
    cp->LastRptr = 0;
    cp->Fence = (volatile ULONG *)(hw->Vram + fenceOff);
    cp->FenceGpu = hw->VramGpuBase + fenceOff;
    cp->Seq = 0;
    cp->Dead = 0;
    cp->Ready = 0;
    *cp->Fence = 0;

    LoadMicrocode(cp);

    /* evergreen_cp_resume */
    eg_wr32(hw, GRBM_SOFT_RESET, SOFT_RESET_CP | SOFT_RESET_PA | SOFT_RESET_SH |
            SOFT_RESET_VGT | SOFT_RESET_SPI | SOFT_RESET_SX);
    (void)eg_rd32(hw, GRBM_SOFT_RESET);
    eg_delay(hw, 15000);
    eg_wr32(hw, GRBM_SOFT_RESET, 0);
    (void)eg_rd32(hw, GRBM_SOFT_RESET);

    rb_bufsz = Order2(ringBytes / 8);
    tmp = (Order2(4096 / 8) << 8) | rb_bufsz | BUF_SWAP_32BIT;
    eg_wr32(hw, CP_RB_CNTL, tmp);
    eg_wr32(hw, CP_SEM_WAIT_TIMER, 0);
    eg_wr32(hw, CP_SEM_INCOMPLETE_TIMER_CNTL, 0);
    eg_wr32(hw, CP_RB_WPTR_DELAY, 0);
    eg_wr32(hw, CP_RB_CNTL, tmp | RB_RPTR_WR_ENA);
    eg_wr32(hw, CP_RB_RPTR_WR, 0);
    eg_wr32(hw, CP_RB_WPTR, 0);
    /* no write-back: the address only has to be harmless (our fence page) */
    eg_wr32(hw, CP_RB_RPTR_ADDR, (cp->FenceGpu + 64) & 0xFFFFFFFCUL);
    eg_wr32(hw, CP_RB_RPTR_ADDR_HI, 0);
    eg_wr32(hw, SCRATCH_ADDR, ((cp->FenceGpu + 256) >> 8) & 0xFFFFFFFFUL);
    tmp |= RB_NO_UPDATE;
    eg_wr32(hw, SCRATCH_UMSK, 0);
    eg_delay(hw, 1000);
    eg_wr32(hw, CP_RB_CNTL, tmp);
    eg_wr32(hw, CP_RB_BASE, cp->RingGpu >> 8);
    eg_wr32(hw, CP_DEBUG, (1UL << 27) | (1UL << 28));

    if (!Start(cp) || !RingTest(cp)) {
        cp->Dead = 1;
        return FALSE;
    }
    cp->Ready = 1;
    return TRUE;
}
