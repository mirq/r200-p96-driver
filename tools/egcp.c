/*
 * egcp - command processor bring-up: GPU init, microcode, ring with
 * BUF_SWAP_32BIT in VRAM, ring test, indirect buffer test, EOP fences and a
 * wrap-around stress run.
 *
 *   egcp [N=20000]
 */
#include <stdio.h>
#include <stdlib.h>
#include "eg_setup.h"
#include "eg_cp.h"
#include "eg_post.h"
#include "eg_layout.h"
#include "eg_regs.h"

int main(int argc, char **argv)
{
    struct ToolEnv env;
    struct EgHw *hw = &env.Hw;
    struct EgCp cp;
    const char *s;
    ULONG priv, n = 20000, i, t0, us, seq, bad = 0;
    volatile ULONG *ib;
    int rc = 0;

    if ((s = tool_opt(argc, argv, "N")))
        n = (ULONG)atol(s);
    if (!tool_open(&env) || !tool_bringup(&env, tool_arg(argc, argv, "POST"))) {
        tool_bringdown(&env);
        return 20;
    }
    priv = EG_PRIV_BASE(hw->ApertureLimit);
    printf("private VRAM at %08lx, temperature %ld C\n", priv, (long)eg_temperature(hw));
    eg_gfx_reset(hw);
    eg_gpu_init(hw);
    printf("GRBM_STATUS %08lx after gpu init\n", eg_rd32(hw, GRBM_STATUS));
    if (!eg_cp_init(&cp, hw, priv + EG_PRIV_RING, EG_RING_SIZE, priv + EG_PRIV_FENCE)) {
        printf("CP init failed\n");
        rc = 10;
        goto out;
    }

    /* fence */
    seq = eg_cp_fence(&cp);
    printf("fence %lu: %s (memory %08lx)\n", seq, eg_cp_wait(&cp, seq) ? "ok" : "TIMEOUT",
           eg_swap32(*cp.Fence));

    /* indirect buffer: SET_CONFIG_REG scratch, written by the 68k as plain longs */
    ib = (volatile ULONG *)(hw->Vram + priv + EG_PRIV_IB);
    eg_wr32(hw, SCRATCH_REG0, 0x11111111UL);
    ib[0] = PACKET3(PACKET3_SET_CONFIG_REG, 1);
    ib[1] = (SCRATCH_REG0 - PACKET3_SET_CONFIG_REG_START) >> 2;
    ib[2] = 0x12345678UL;
    for (i = 3; i < 16; ++i)
        ib[i] = 0x80000000UL;
    eg_cp_ib(&cp, priv + EG_PRIV_IB, 16);
    seq = eg_cp_fence(&cp);
    eg_cp_wait(&cp, seq);
    printf("IB test: scratch %08lx (%s)\n", eg_rd32(hw, SCRATCH_REG0),
           eg_rd32(hw, SCRATCH_REG0) == 0x12345678UL ? "ok" : "FAILED");
    if (eg_rd32(hw, SCRATCH_REG0) != 0x12345678UL)
        rc = 10;

    /* stress: n register writes through the wrapping ring, a fence every 64 */
    t0 = tool_ticks();
    for (i = 0; i < n && !cp.Dead; ++i) {
        if (!eg_cp_begin(&cp, 3))
            break;
        eg_cp_set_config(&cp, SCRATCH_REG0, i);
        if ((i & 63) == 63)
            eg_cp_fence(&cp);
        else if ((i & 7) == 7)
            eg_cp_commit(&cp);
    }
    eg_cp_commit(&cp);
    if (!eg_cp_idle(&cp) || eg_rd32(hw, SCRATCH_REG0) != n - 1)
        bad = 1;
    us = tool_ticks_to_us(&env, tool_ticks() - t0);
    printf("stress: %lu packets in %lu ms, last scratch %lu, fences %lu, wrapped %lu times: %s\n",
           i, us / 1000, eg_rd32(hw, SCRATCH_REG0), cp.Seq,
           (i * 3 + cp.Seq * 16) / (EG_RING_SIZE / 4), bad ? "FAILED" : "ok");
    if (bad)
        rc = 10;
    printf("GRBM_STATUS %08lx CP_STAT %08lx temperature %ld C\n",
           eg_rd32(hw, GRBM_STATUS), eg_rd32(hw, CP_STAT), (long)eg_temperature(hw));
out:
    tool_bringdown(&env);
    return rc;
}
