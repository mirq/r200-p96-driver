/*
 * VBIOS image: read through the expansion ROM BAR (assigned and enabled by
 * prometheus.library), with Linux's R700-family "disabled ROM" sequence as
 * a fallback (radeon_bios.c r700_read_disabled_bios, MIT): VIP off, ROM
 * enabled in BUS_CNTL, VGA modes off, ROM clock overridden.
 *
 * The bridge is byte-address invariant: a 68k long read at offset i holds
 * ROM bytes i..i+3 most significant first, i.e. a long-for-long copy into
 * RAM gives the image in ROM byte order. No MOVE16 (corrupts on this bus).
 */
#include "eg_hw.h"
#include "eg_regs.h"

#define ROM_MAX 0x20000UL

static ULONG CopyRom(struct EgHw *hw, UBYTE *buf, ULONG size)
{
    volatile ULONG *src = (volatile ULONG *)hw->RomWin;
    ULONG *dst = (ULONG *)buf;
    ULONG i, len;

    if (!src || size < 512)
        return 0;
    for (i = 0; i < size / 4; ++i)
        dst[i] = src[i];
    if (buf[0] != 0x55 || buf[1] != 0xaa)
        return 0;
    len = (ULONG)buf[2] * 512UL;
    return len && len <= size ? len : size;
}

ULONG eg_rom_read(struct EgHw *hw, UBYTE *buf, ULONG size)
{
    ULONG viph, bus, d1, d2, vga, romc, len;

    if (size > ROM_MAX)
        size = ROM_MAX;
    len = CopyRom(hw, buf, size);
    if (len) {
        eg_log(hw, "rom: %lu bytes through the ROM BAR\n", (unsigned long)len);
        return len;
    }
    eg_log(hw, "rom: no image through the ROM BAR, trying disabled-ROM read\n");

    viph = eg_rd32(hw, RADEON_VIPH_CONTROL);
    bus = eg_rd32(hw, R600_BUS_CNTL);
    d1 = eg_rd32(hw, AVIVO_D1VGA_CONTROL);
    d2 = eg_rd32(hw, AVIVO_D2VGA_CONTROL);
    vga = eg_rd32(hw, AVIVO_VGA_RENDER_CONTROL);
    romc = eg_rd32(hw, R600_ROM_CNTL);

    eg_wr32(hw, RADEON_VIPH_CONTROL, viph & ~RADEON_VIPH_EN);
    eg_wr32(hw, R600_BUS_CNTL, bus & ~R600_BIOS_ROM_DIS);
    eg_wr32(hw, AVIVO_D1VGA_CONTROL, d1 & ~(AVIVO_DVGA_CONTROL_MODE_ENABLE |
                                            AVIVO_DVGA_CONTROL_TIMING_SELECT));
    eg_wr32(hw, AVIVO_D2VGA_CONTROL, d2 & ~(AVIVO_DVGA_CONTROL_MODE_ENABLE |
                                            AVIVO_DVGA_CONTROL_TIMING_SELECT));
    eg_wr32(hw, AVIVO_VGA_RENDER_CONTROL, vga & ~AVIVO_VGA_VSTATUS_CNTL_MASK);
    eg_wr32(hw, R600_ROM_CNTL, romc | R600_SCK_OVERWRITE);

    len = CopyRom(hw, buf, size);

    eg_wr32(hw, RADEON_VIPH_CONTROL, viph);
    eg_wr32(hw, R600_BUS_CNTL, bus);
    eg_wr32(hw, AVIVO_D1VGA_CONTROL, d1);
    eg_wr32(hw, AVIVO_D2VGA_CONTROL, d2);
    eg_wr32(hw, AVIVO_VGA_RENDER_CONTROL, vga);
    eg_wr32(hw, R600_ROM_CNTL, romc);
    if (len)
        eg_log(hw, "rom: %lu bytes with the ROM enabled by hand\n",
               (unsigned long)len);
    return len;
}

BOOL eg_rom_check(struct EgHw *hw, const UBYTE *b, ULONG len)
{
    ULONG pcir, hdr, i;
    UBYTE sum = 0;

    if (len < 0x200 || b[0] != 0x55 || b[1] != 0xaa) {
        eg_log(hw, "rom: no 55AA signature\n");
        return FALSE;
    }
    for (i = 0; i < len; ++i)
        sum += b[i];
    pcir = eg_bios16(b, 0x18);
    if (pcir + 0x18 > len || b[pcir] != 'P' || b[pcir + 1] != 'C' ||
        b[pcir + 2] != 'I' || b[pcir + 3] != 'R') {
        eg_log(hw, "rom: no PCIR structure\n");
        return FALSE;
    }
    eg_log(hw, "rom: PCIR vendor %04lx device %04lx code type %lu, "
           "checksum %s\n", (unsigned long)eg_bios16(b, pcir + 4),
           (unsigned long)eg_bios16(b, pcir + 6), (unsigned long)b[pcir + 0x14],
           sum ? "BAD" : "ok");
    hdr = eg_bios16(b, 0x48);
    if (hdr + 8 > len || b[hdr + 4] != 'A' || b[hdr + 5] != 'T' ||
        b[hdr + 6] != 'O' || b[hdr + 7] != 'M') {
        eg_log(hw, "rom: not an ATOM BIOS\n");
        return FALSE;
    }
    if (sum)
        return FALSE;
    return TRUE;
}
