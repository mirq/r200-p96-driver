/*
 * egpost - POST the Radeon (AtomBIOS ASIC_Init), program the memory
 * controller and test VRAM through the aperture.
 *
 *   egpost [DRYRUN] [FORCE] [NOVRAM] [TRACE]
 *
 * DRYRUN runs ASIC_Init against a register shadow with virtual time and
 * prints the access count and CRC, to compare with the host (make test):
 * nothing is written to the card. FORCE posts even if the card looks
 * posted. TRACE prints every register access.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tool_env.h"
#include "eg_atom.h"
#include "eg_post.h"
#include "eg_regs.h"

#define MAXROM 0x20000UL

static void PrintTrace(struct EgHw *hw, char kind, ULONG reg, ULONG value)
{
    (void)hw;
    printf("%c %05lx %08lx\n", kind, reg, value);
}

static ULONG Pattern(ULONG off, ULONG seed)
{
    ULONG x = off * 0x9E3779B1UL + seed;
    return x ^ (x >> 15);
}

static BOOL VramTest(struct ToolEnv *env, ULONG offset, ULONG bytes, ULONG seed)
{
    volatile ULONG *p = (volatile ULONG *)(env->Hw.Vram + offset);
    ULONG i, n = bytes / 4, bad = 0;

    for (i = 0; i < n; ++i)
        p[i] = Pattern(offset + i * 4, seed);
    for (i = 0; i < n; ++i) {
        ULONG want = Pattern(offset + i * 4, seed), got = p[i];
        if (got != want) {
            if (bad < 4)
                printf("  vram %08lx: %08lx, wanted %08lx\n", offset + i * 4,
                       got, want);
            ++bad;
        }
    }
    printf("  vram %08lx +%lu KB: %s\n", offset, bytes >> 10,
           bad ? "ERRORS" : "ok");
    return bad == 0;
}

int main(int argc, char **argv)
{
    struct ToolEnv env;
    struct EgHw *hw = &env.Hw;
    UBYTE *bios = NULL;
    ULONG len, channels = 0, chansize = 0;
    BOOL dry = tool_arg(argc, argv, "DRYRUN");
    int rc = 0;

    if (!tool_open(&env)) {
        tool_close(&env);
        return 20;
    }
    bios = calloc(1, MAXROM);
    len = bios ? eg_rom_read(hw, bios, MAXROM) : 0;
    if (!len || !eg_rom_check(hw, bios, len)) {
        printf("no usable VBIOS\n");
        rc = 20;
        goto out;
    }
    hw->Bios = bios;
    hw->BiosSize = len;
    if (!eg_atom_init(hw)) {
        printf("AtomBIOS parse failed\n");
        rc = 20;
        goto out;
    }
    if (tool_arg(argc, argv, "TRACE"))
        hw->Trace = PrintTrace;

    if (dry) {
        ULONG *shadow = calloc(1, hw->MmioSize);
        int r;
        if (!shadow) {
            rc = 20;
            goto out;
        }
        hw->DryRun = 1;
        hw->Shadow = shadow;
        r = eg_atom_asic_init(hw);
        printf("DRYRUN ASIC_Init: result %d, %lu accesses, crc %08lx, "
               "virtual %lu ms\n", r, hw->TraceCount, hw->TraceCrc,
               hw->VirtualUs / 1000);
        hw->DryRun = 0;
        hw->Shadow = NULL;
        free(shadow);
        goto out;
    }

    printf("temperature %ld C, posted: %s\n", (long)eg_temperature(hw),
           eg_posted(hw) ? "yes" : "no");
    if (!eg_posted(hw) || tool_arg(argc, argv, "FORCE")) {
        ULONG t0 = tool_ticks();
        if (!eg_post(hw)) {
            printf("POST failed\n");
            rc = 10;
            goto out;
        }
        printf("POST took %lu ms\n", tool_ticks_to_us(&env, tool_ticks() - t0) / 1000);
    }
    hw->Trace = NULL;
    eg_irq_off(hw);
    if (!eg_mc_info(hw, &channels, &chansize)) {
        printf("no VRAM size after POST\n");
        rc = 10;
        goto out;
    }
    printf("VRAM %lu MB, %lu x %lu-bit channels, MC_ARB_RAMCFG %08lx\n",
           hw->VramSize >> 20, channels, chansize, eg_rd32(hw, MC_ARB_RAMCFG));
    if (!eg_mc_program(hw)) {
        printf("MC programming failed\n");
        rc = 10;
        goto out;
    }
    printf("MC_VM_FB_LOCATION %08lx HDP_NONSURFACE_BASE %08lx BIF_FB_EN %08lx\n",
           eg_rd32(hw, MC_VM_FB_LOCATION), eg_rd32(hw, HDP_NONSURFACE_BASE),
           eg_rd32(hw, BIF_FB_EN));
    if (!tool_arg(argc, argv, "NOVRAM")) {
        ULONG lim = hw->ApertureLimit, t0, us;
        BOOL ok = TRUE;
        ok &= VramTest(&env, 0, 0x10000, 1);
        ok &= VramTest(&env, 0x100000, 0x10000, 2);
        ok &= VramTest(&env, lim / 2, 0x10000, 3);
        ok &= VramTest(&env, lim - 0x10000, 0x10000, 4);
        t0 = tool_ticks();
        ok &= VramTest(&env, 0x400000, 0x100000, 5);
        us = tool_ticks_to_us(&env, tool_ticks() - t0);
        printf("  1 MB write+read in %lu ms\n", us / 1000);
        /* registers still answer and the card is not wedged */
        printf("  GRBM_STATUS %08lx SRBM_STATUS %08lx\n",
               eg_rd32(hw, GRBM_STATUS), eg_rd32(hw, SRBM_STATUS));
        if (!ok)
            rc = 10;
    }
    printf("temperature %ld C\n", (long)eg_temperature(hw));
out:
    tool_close(&env);
    free(bios);
    return rc;
}
