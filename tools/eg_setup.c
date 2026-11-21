#include <stdio.h>
#include <stdlib.h>
#include "eg_setup.h"
#include "eg_atom.h"
#include "eg_post.h"
#include "eg_regs.h"

#define MAXROM 0x20000UL
static UBYTE *Bios;

BOOL tool_bringup(struct ToolEnv *env, BOOL forcePost)
{
    struct EgHw *hw = &env->Hw;
    ULONG len;

    Bios = calloc(1, MAXROM);
    len = Bios ? eg_rom_read(hw, Bios, MAXROM) : 0;
    if (!len || !eg_rom_check(hw, Bios, len)) {
        printf("no usable VBIOS\n");
        return FALSE;
    }
    hw->Bios = Bios;
    hw->BiosSize = len;
    if (!eg_atom_init(hw)) {
        printf("AtomBIOS parse failed\n");
        return FALSE;
    }
    if (!eg_posted(hw) || forcePost) {
        if (!eg_post(hw)) {
            printf("POST failed\n");
            return FALSE;
        }
        if (!eg_mc_info(hw, NULL, NULL) || !eg_mc_program(hw)) {
            printf("memory controller set-up failed\n");
            return FALSE;
        }
    } else if (!eg_mc_info(hw, NULL, NULL)) {
        printf("posted but no VRAM size\n");
        return FALSE;
    } else if ((eg_rd32(hw, MC_VM_FB_LOCATION) & 0xffff) != 0 ||
               eg_rd32(hw, BIF_FB_EN) != (FB_READ_EN | FB_WRITE_EN)) {
        if (!eg_mc_program(hw)) {
            printf("memory controller set-up failed\n");
            return FALSE;
        }
    }
    eg_irq_off(hw);
    return TRUE;
}

void tool_bringdown(struct ToolEnv *env)
{
    tool_close(env);
    free(Bios);
    Bios = NULL;
}
