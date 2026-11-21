/*
 * egrom - dump the VBIOS and check it, then parse it with the AtomBIOS
 * interpreter (no table is executed).
 *
 *   egrom <file>
 *
 * Reads the image twice and compares; registers are only touched if the
 * ROM BAR does not show an image (disabled-ROM fallback).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tool_env.h"
#include "eg_atom.h"
#include "eg_regs.h"

#define MAXROM 0x20000UL

int main(int argc, char **argv)
{
    struct ToolEnv env;
    struct EgHw *hw = &env.Hw;
    UBYTE *a, *b;
    ULONG la, lb, i;
    int rc = 0;

    if (argc < 2) {
        printf("usage: egrom <file>\n");
        return 5;
    }
    if (!tool_open(&env)) {
        tool_close(&env);
        return 20;
    }
    printf("GPU %04x:%04x rev %02x, regs %08lx, fb %08lx (%lu MB, %lu usable), ROM %08lx\n",
           hw->VendorId, hw->DeviceId, hw->Revision, (ULONG)hw->Mmio,
           (ULONG)hw->Vram, hw->ApertureSize >> 20, hw->ApertureLimit >> 20,
           (ULONG)hw->RomWin);
    printf("CONFIG_MEMSIZE %08lx  BUS_CNTL %08lx  ROM_CNTL %08lx  CRTC0 %08lx CRTC1 %08lx\n",
           eg_rd32(hw, CONFIG_MEMSIZE), eg_rd32(hw, R600_BUS_CNTL),
           eg_rd32(hw, R600_ROM_CNTL), eg_rd32(hw, EVERGREEN_CRTC_CONTROL),
           eg_rd32(hw, EVERGREEN_CRTC_CONTROL + EG_CRTC1_OFFSET));
    a = calloc(1, MAXROM);
    b = calloc(1, MAXROM);
    if (!a || !b) {
        printf("no memory\n");
        rc = 20;
        goto out;
    }
    la = eg_rom_read(hw, a, MAXROM);
    lb = eg_rom_read(hw, b, MAXROM);
    if (!la || la != lb || memcmp(a, b, la)) {
        printf("ROM read failed or unstable (%lu / %lu bytes)\n", la, lb);
        rc = 10;
        goto out;
    }
    for (i = 0; i < 16; ++i)
        printf("%02x%s", a[i], i == 15 ? "\n" : " ");
    if (!eg_rom_check(hw, a, la))
        rc = 5;
    if (!tool_save(argv[1], a, la)) {
        printf("cannot write %s\n", argv[1]);
        rc = 10;
    } else
        printf("saved %lu bytes to %s\n", la, argv[1]);
    hw->Bios = a;
    hw->BiosSize = la;
    if (eg_atom_init(hw))
        printf("AtomBIOS parsed: cmd table %04lx data table %04lx\n",
               (ULONG)eg_bios16(a, eg_bios16(a, 0x48) + 0x1e),
               (ULONG)eg_bios16(a, eg_bios16(a, 0x48) + 0x20));
    else {
        printf("AtomBIOS parse failed\n");
        rc = 10;
    }
out:
    tool_close(&env);
    free(a);
    free(b);
    return rc;
}
