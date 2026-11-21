/*
 * PCI set-up of the Radeon HD 5450 behind its PEX8112 bridge.
 *
 * prometheus.library 4.7 assigns everything (docs/01-hardware.md): GPU
 * BAR0 (256 MB framebuffer, 64-bit prefetchable) at PCI 0, BAR2 (128 KB
 * registers) and the ROM behind it, the bridge's own register BAR and the
 * bus-0 cards outside the bridge windows. This file only verifies that and
 * turns off what must stay off:
 *  - bridge bus mastering (nothing behind it may master the Amiga bus);
 *  - GPU I/O decoding (the AtomBIOS interpreter uses MMIO for indirect I/O).
 * It never moves a BAR: other drivers may already use the addresses.
 */
#include "eg_hw.h"

#define PCI_VENDOR_ID      0x00
#define PCI_COMMAND        0x04
#define PCI_STATUS         0x06
#define PCI_REVISION       0x08
#define PCI_BAR0           0x10
#define PCI_ROM            0x30
#define PCI_BRIDGE_ROM     0x38
#define PCI_IO_BASE        0x1c
#define PCI_MEM_BASE       0x20
#define PCI_PREF_BASE      0x24
#define PCI_PREF_BASE_UP   0x28
#define PCI_PREF_LIMIT_UP  0x2c
#define PCI_SEC_STATUS     0x1e

#define PCI_CMD_IO         0x0001
#define PCI_CMD_MEMORY     0x0002
#define PCI_CMD_MASTER     0x0004
#define PCI_STATUS_ERRORS  0xf900

#define EG_BAR_FB   0
#define EG_BAR_MMIO 2

BOOL eg_pci_scan(struct EgHw *hw)
{
    ULONG id;
    int i;

    if (!hw || !hw->Gpu)
        return FALSE;
    id = eg_cfg_rd32(hw, hw->Gpu, PCI_VENDOR_ID);
    hw->VendorId = (UWORD)(id & 0xffff);
    hw->DeviceId = (UWORD)(id >> 16);
    hw->Revision = eg_cfg_rd08(hw, hw->Gpu, PCI_REVISION);
    if (hw->VendorId != 0x1002 || (hw->DeviceId & 0xffe0) != 0x68e0) {
        eg_log(hw, "pci: %04lx:%04lx is not a Cedar (68E0-68FF)\n",
               (unsigned long)hw->VendorId, (unsigned long)hw->DeviceId);
        return FALSE;
    }
    for (i = 0; i < EG_MAX_BARS; ++i) {
        struct EgBar *bar = &hw->Bar[i];
        ULONG v = eg_cfg_rd32(hw, hw->Gpu, (UBYTE)(PCI_BAR0 + 4 * i));

        bar->Valid = bar->Io = bar->Is64 = bar->Prefetch = 0;
        bar->PciAddr = 0;
        if (v & 1) {
            bar->Io = 1;
            bar->PciAddr = v & ~3UL;
            bar->Valid = bar->Size != 0;
            continue;
        }
        bar->PciAddr = v & ~15UL;
        bar->Prefetch = (v & 8) ? 1 : 0;
        bar->Valid = bar->Size != 0;
        if (((v >> 1) & 3) == 2) {
            bar->Is64 = 1;
            if (i + 1 < EG_MAX_BARS) {
                hw->Bar[i + 1].Valid = 0;
                hw->Bar[i + 1].Size = 0;
                hw->Bar[i + 1].PciAddr = 0;
            }
            ++i;
        }
    }
    return hw->Bar[EG_BAR_FB].Valid && hw->Bar[EG_BAR_MMIO].Valid;
}

static BOOL Inside(ULONG a, ULONG size, ULONG lo, ULONG hi)
{
    return hi >= lo && a >= lo && a + size - 1 <= hi;
}

static BOOL Overlap(ULONG a, ULONG asize, ULONG b, ULONG bsize)
{
    return asize && bsize && a < b + bsize && b < a + asize;
}

BOOL eg_pci_check(struct EgHw *hw)
{
    const struct EgBar *fb = &hw->Bar[EG_BAR_FB];
    const struct EgBar *mmio = &hw->Bar[EG_BAR_MMIO];
    ULONG rom = eg_cfg_rd32(hw, hw->Gpu, PCI_ROM);
    BOOL ok = TRUE;
    UWORD cmd;

    if (fb->Is64 && eg_cfg_rd32(hw, hw->Gpu, PCI_BAR0 + 4) != 0) {
        eg_log(hw, "pci: framebuffer BAR above 4 GB\n");
        ok = FALSE;
    }
    if (mmio->Is64 && eg_cfg_rd32(hw, hw->Gpu, PCI_BAR0 + 12) != 0) {
        eg_log(hw, "pci: register BAR above 4 GB\n");
        ok = FALSE;
    }
    if (mmio->PciAddr + mmio->Size > EG_PRM_PCI_MEM_TOP) {
        eg_log(hw, "pci: register BAR in the config area\n");
        ok = FALSE;
    }

    if (hw->Bridge) {
        ULONG mem = eg_cfg_rd32(hw, hw->Bridge, PCI_MEM_BASE);
        ULONG pref = eg_cfg_rd32(hw, hw->Bridge, PCI_PREF_BASE);
        ULONG mlo = (mem & 0xfff0) << 16, mhi = (mem & 0xfff00000UL) | 0xfffff;
        ULONG plo = (pref & 0xfff0) << 16, phi = (pref & 0xfff00000UL) | 0xfffff;
        ULONG bbar = eg_cfg_rd32(hw, hw->Bridge, PCI_BAR0);
        ULONG fbsize = fb->Size;

        if (fb->PciAddr + fbsize > EG_PRM_PCI_MEM_TOP)
            fbsize = EG_PRM_PCI_MEM_TOP - fb->PciAddr;
        if (!Inside(fb->PciAddr, fbsize, plo, phi) &&
            !Inside(fb->PciAddr, fbsize, mlo, mhi)) {
            eg_log(hw, "pci: framebuffer %08lx not inside the bridge windows\n",
                   (unsigned long)fb->PciAddr);
            ok = FALSE;
        }
        if (!Inside(mmio->PciAddr, mmio->Size, mlo, mhi) &&
            !Inside(mmio->PciAddr, mmio->Size, plo, phi)) {
            eg_log(hw, "pci: registers %08lx not inside the bridge windows\n",
                   (unsigned long)mmio->PciAddr);
            ok = FALSE;
        }
        /* the bridge's own register BAR (PEX8112 BAR0) must not sit under
         * the framebuffer: prometheus.library 4.6 left it at 0 */
        if (!(bbar & 1) && bbar != 0xffffffffUL) {
            ULONG a = bbar & ~15UL;
            if (Overlap(a, 0x10000, fb->PciAddr, fb->Size) ||
                Overlap(a, 0x10000, mmio->PciAddr, mmio->Size) ||
                Inside(a, 1, mlo, mhi) || Inside(a, 1, plo, phi)) {
                eg_log(hw, "pci: bridge register BAR %08lx overlaps the GPU "
                       "(prometheus.library 4.7 needed)\n", (unsigned long)a);
                ok = FALSE;
            }
        }
        if (eg_cfg_rd32(hw, hw->Bridge, PCI_PREF_BASE_UP) ||
            eg_cfg_rd32(hw, hw->Bridge, PCI_PREF_LIMIT_UP)) {
            eg_log(hw, "pci: bridge prefetchable window above 4 GB\n");
            ok = FALSE;
        }
        if (!ok)
            return FALSE;
        /* memory forwarding only; no bus mastering towards the Amiga */
        cmd = eg_cfg_rd16(hw, hw->Bridge, PCI_COMMAND);
        if ((cmd & 7) != PCI_CMD_MEMORY)
            eg_cfg_wr16(hw, hw->Bridge, PCI_COMMAND,
                        (UWORD)((cmd & ~7) | PCI_CMD_MEMORY));
        eg_cfg_wr16(hw, hw->Bridge, PCI_STATUS, PCI_STATUS_ERRORS);
        eg_cfg_wr16(hw, hw->Bridge, PCI_SEC_STATUS, PCI_STATUS_ERRORS);
    }
    if (!ok)
        return FALSE;

    /* GPU: memory decode + bus master (the GPU's own engines need it; it
     * cannot reach past the bridge), I/O off */
    cmd = eg_cfg_rd16(hw, hw->Gpu, PCI_COMMAND);
    if ((cmd & 7) != (PCI_CMD_MEMORY | PCI_CMD_MASTER))
        eg_cfg_wr16(hw, hw->Gpu, PCI_COMMAND,
                    (UWORD)((cmd & ~7) | PCI_CMD_MEMORY | PCI_CMD_MASTER));
    eg_cfg_wr16(hw, hw->Gpu, PCI_STATUS, PCI_STATUS_ERRORS);

    hw->RomWin = NULL;
    hw->RomWinSize = 0;
    if ((rom & 1) && (rom & ~0x7ffUL) &&
        (rom & ~0x7ffUL) + 0x20000UL <= EG_PRM_PCI_MEM_TOP)
        hw->RomWin = (volatile UBYTE *)(size_t)(hw->CpuBase + (rom & ~0x7ffUL));
    return TRUE;
}

BOOL eg_pci_map(struct EgHw *hw)
{
    const struct EgBar *fb = &hw->Bar[EG_BAR_FB];
    const struct EgBar *mmio = &hw->Bar[EG_BAR_MMIO];
    ULONG limit;

    if (!hw->CpuBase || !fb->Valid || !mmio->Valid)
        return FALSE;
    if (fb->PciAddr >= EG_PRM_PCI_MEM_TOP ||
        mmio->PciAddr + mmio->Size > EG_PRM_PCI_MEM_TOP)
        return FALSE;
    hw->Mmio = (volatile UBYTE *)(size_t)(hw->CpuBase + mmio->PciAddr);
    hw->MmioSize = mmio->Size;
    hw->Vram = (volatile UBYTE *)(size_t)(hw->CpuBase + fb->PciAddr);
    hw->ApertureSize = fb->Size;
    limit = EG_PRM_PCI_MEM_TOP - fb->PciAddr;
    hw->ApertureLimit = fb->Size < limit ? fb->Size : limit;
    return TRUE;
}
