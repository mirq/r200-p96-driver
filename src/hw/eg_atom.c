/*
 * Glue between struct EgHw and the Linux AtomBIOS interpreter (atom/atom.c).
 * Register callbacks follow Linux radeon_device.c (cail_*): ATOM register
 * indices are dword indices; indirect I/O goes through MMIO because the
 * interpreter is never given the I/O BAR (Linux does the same when it has
 * none). Evergreen tables do not use the MC/PLL indirect spaces.
 */
#include "eg_hw.h"
#include "eg_atom.h"
#include "atom/atom.h"

static struct EgHw *HwOf(struct card_info *card)
{
    return (struct EgHw *)card->hw;
}

static uint32_t RegRead(struct card_info *card, uint32_t reg)
{
    return eg_rd32(HwOf(card), reg << 2);
}

static void RegWrite(struct card_info *card, uint32_t reg, uint32_t value)
{
    eg_wr32(HwOf(card), reg << 2, value);
}

static uint32_t BadRead(struct card_info *card, uint32_t reg)
{
    eg_log(HwOf(card), "atom: MC/PLL read %04lx not supported\n",
           (unsigned long)reg);
    return 0;
}

static void BadWrite(struct card_info *card, uint32_t reg, uint32_t value)
{
    eg_log(HwOf(card), "atom: MC/PLL write %04lx=%08lx not supported\n",
           (unsigned long)reg, (unsigned long)value);
}

void eg_atom_udelay(struct card_info *card, unsigned long us)
{
    eg_delay(HwOf(card), us);
}

unsigned long eg_atom_ms(struct card_info *card)
{
    return eg_millis(HwOf(card));
}

BOOL eg_atom_init(struct EgHw *hw)
{
    struct card_info *card;
    struct atom_context *ctx;

    if (hw->Atom)
        return TRUE;
    if (!hw->Bios || hw->BiosSize < 0x200)
        return FALSE;
    card = eg_atom_alloc(sizeof(*card));
    if (!card)
        return FALSE;
    card->hw = hw;
    card->reg_read = RegRead;
    card->reg_write = RegWrite;
    card->ioreg_read = card->reg_read;
    card->ioreg_write = card->reg_write;
    card->mc_read = BadRead;
    card->mc_write = BadWrite;
    card->pll_read = card->mc_read;
    card->pll_write = card->mc_write;

    ctx = atom_parse(card, hw->Bios);
    if (!ctx) {
        eg_atom_free(card);
        return FALSE;
    }
    if (atom_allocate_fb_scratch(ctx) != 0) {
        atom_destroy(ctx);
        eg_atom_free(card);
        return FALSE;
    }
    hw->Atom = ctx;
    return TRUE;
}

void eg_atom_fini(struct EgHw *hw)
{
    struct atom_context *ctx = hw->Atom;

    if (!ctx)
        return;
    hw->Atom = NULL;
    eg_atom_free(ctx->scratch);
    eg_atom_free(ctx->card);
    atom_destroy(ctx);
}

int eg_atom_exec(struct EgHw *hw, int index, void *params)
{
    struct atom_context *ctx = hw->Atom;

    if (!ctx)
        return -1;
    return atom_execute_table(ctx, index, (uint32_t *)params);
}

BOOL eg_atom_has_cmd(struct EgHw *hw, int index, UBYTE *frev, UBYTE *crev)
{
    struct atom_context *ctx = hw->Atom;
    return ctx && atom_parse_cmd_header(ctx, index, frev, crev);
}

BOOL eg_atom_data(struct EgHw *hw, int index, UWORD *size, UBYTE *frev,
                  UBYTE *crev, UWORD *offset)
{
    struct atom_context *ctx = hw->Atom;
    return ctx && atom_parse_data_header(ctx, index, size, frev, crev, offset);
}

int eg_atom_asic_init(struct EgHw *hw)
{
    struct atom_context *ctx = hw->Atom;
    return ctx ? atom_asic_init(ctx) : -1;
}
