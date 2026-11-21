/*
 * DDC: bit-banged I2C on the AtomBIOS GPIO pins (Linux radeon_i2c.c
 * pre_xfer, post_xfer, get_clock/data, set_clock/data; MIT) and EDID decoding.
 * Open-drain: a line is driven low by enabling its output (A = 0); it is
 * released by disabling the output.
 */
#include "eg_hw.h"
#include "eg_mode.h"

#define HALF_US 5     /* ~100 kHz */

static void Bit(struct EgHw *hw, ULONG reg, ULONG mask, BOOL set)
{
    ULONG v = eg_rd32(hw, reg);
    v = set ? (v | mask) : (v & ~mask);
    eg_wr32(hw, reg, v);
}

static void SetScl(struct EgHw *hw, const struct EgI2cBus *b, int high)
{
    Bit(hw, b->EnClkReg, b->EnClk, !high);
}
static void SetSda(struct EgHw *hw, const struct EgI2cBus *b, int high)
{
    Bit(hw, b->EnDataReg, b->EnData, !high);
}
static int GetScl(struct EgHw *hw, const struct EgI2cBus *b)
{
    return (eg_rd32(hw, b->YClkReg) & b->YClk) != 0;
}
static int GetSda(struct EgHw *hw, const struct EgI2cBus *b)
{
    return (eg_rd32(hw, b->YDataReg) & b->YData) != 0;
}

static BOOL SclHigh(struct EgHw *hw, const struct EgI2cBus *b)
{
    int i;
    SetScl(hw, b, 1);
    for (i = 0; i < 1000; ++i) {       /* clock stretching, bounded */
        if (GetScl(hw, b))
            return TRUE;
        eg_delay(hw, HALF_US);
    }
    return FALSE;
}

static void Start(struct EgHw *hw, const struct EgI2cBus *b)
{
    SetSda(hw, b, 1);
    SclHigh(hw, b);
    eg_delay(hw, HALF_US);
    SetSda(hw, b, 0);
    eg_delay(hw, HALF_US);
    SetScl(hw, b, 0);
    eg_delay(hw, HALF_US);
}

static void Stop(struct EgHw *hw, const struct EgI2cBus *b)
{
    SetSda(hw, b, 0);
    eg_delay(hw, HALF_US);
    SclHigh(hw, b);
    eg_delay(hw, HALF_US);
    SetSda(hw, b, 1);
    eg_delay(hw, HALF_US);
}

static BOOL WriteByte(struct EgHw *hw, const struct EgI2cBus *b, UBYTE v)
{
    int i;
    BOOL ack;
    for (i = 7; i >= 0; --i) {
        SetSda(hw, b, (v >> i) & 1);
        eg_delay(hw, HALF_US);
        if (!SclHigh(hw, b))
            return FALSE;
        eg_delay(hw, HALF_US);
        SetScl(hw, b, 0);
    }
    SetSda(hw, b, 1);
    eg_delay(hw, HALF_US);
    if (!SclHigh(hw, b))
        return FALSE;
    ack = !GetSda(hw, b);
    eg_delay(hw, HALF_US);
    SetScl(hw, b, 0);
    return ack;
}

static UBYTE ReadByte(struct EgHw *hw, const struct EgI2cBus *b, BOOL ack)
{
    UBYTE v = 0;
    int i;
    SetSda(hw, b, 1);
    for (i = 0; i < 8; ++i) {
        eg_delay(hw, HALF_US);
        SclHigh(hw, b);
        v = (UBYTE)((v << 1) | (GetSda(hw, b) ? 1 : 0));
        eg_delay(hw, HALF_US);
        SetScl(hw, b, 0);
    }
    SetSda(hw, b, ack ? 0 : 1);
    eg_delay(hw, HALF_US);
    SclHigh(hw, b);
    eg_delay(hw, HALF_US);
    SetScl(hw, b, 0);
    SetSda(hw, b, 1);
    return v;
}

static void PreXfer(struct EgHw *hw, const struct EgI2cBus *b)
{
    /* switch the pads to DDC mode (DCE3+, hardware-capable pins) */
    if (b->HwCapable)
        Bit(hw, b->MaskClkReg, 1UL << 16, FALSE);
    Bit(hw, b->AClkReg, b->AClk, FALSE);    /* output value 0 */
    Bit(hw, b->ADataReg, b->AData, FALSE);
    Bit(hw, b->EnClkReg, b->EnClk, FALSE);  /* inputs (released) */
    Bit(hw, b->EnDataReg, b->EnData, FALSE);
    Bit(hw, b->MaskClkReg, b->MaskClk, TRUE);   /* software owns the pins */
    Bit(hw, b->MaskDataReg, b->MaskData, TRUE);
}

static void PostXfer(struct EgHw *hw, const struct EgI2cBus *b)
{
    Bit(hw, b->MaskClkReg, b->MaskClk, FALSE);
    Bit(hw, b->MaskDataReg, b->MaskData, FALSE);
}

BOOL eg_ddc_read(struct EgHw *hw, const struct EgI2cBus *bus, UBYTE block,
                 UBYTE *edid)
{
    int i;
    UBYTE sum = 0;
    BOOL ok = FALSE;

    if (!bus || !bus->Valid)
        return FALSE;
    PreXfer(hw, bus);
    Start(hw, bus);
    if (WriteByte(hw, bus, 0xA0) && WriteByte(hw, bus, (UBYTE)(block * 128))) {
        Start(hw, bus);
        if (WriteByte(hw, bus, 0xA1)) {
            for (i = 0; i < 128; ++i)
                edid[i] = ReadByte(hw, bus, i < 127);
            ok = TRUE;
        }
    }
    Stop(hw, bus);
    PostXfer(hw, bus);
    if (!ok)
        return FALSE;
    for (i = 0; i < 128; ++i)
        sum += edid[i];
    if (sum)
        return FALSE;
    if (block == 0 && (edid[0] != 0 || edid[1] != 0xff || edid[7] != 0))
        return FALSE;
    return TRUE;
}

BOOL eg_edid_timing(const UBYTE *e, struct EgTiming *t)
{
    const UBYTE *d = e + 0x36;
    ULONG clk = (ULONG)(d[0] | (d[1] << 8)) * 10;   /* kHz */
    UWORD ha, hb, va, vb, hso, hsw, vso, vsw;

    if (!clk)
        return FALSE;
    ha = d[2] | ((d[4] & 0xf0) << 4);
    hb = d[3] | ((d[4] & 0x0f) << 8);
    va = d[5] | ((d[7] & 0xf0) << 4);
    vb = d[6] | ((d[7] & 0x0f) << 8);
    hso = d[8] | ((d[11] & 0xc0) << 2);
    hsw = d[9] | ((d[11] & 0x30) << 4);
    vso = (d[10] >> 4) | ((d[11] & 0x0c) << 2);
    vsw = (d[10] & 0x0f) | ((d[11] & 0x03) << 4);
    t->ClockKHz = clk;
    t->HDisp = ha;
    t->HSyncStart = ha + hso;
    t->HSyncEnd = ha + hso + hsw;
    t->HTotal = ha + hb;
    t->VDisp = va;
    t->VSyncStart = va + vso;
    t->VSyncEnd = va + vso + vsw;
    t->VTotal = va + vb;
    t->Flags = 0;
    if ((d[17] & 0x18) == 0x18) {   /* digital separate sync */
        if (!(d[17] & 0x02))
            t->Flags |= EG_SYNC_NH;
        if (!(d[17] & 0x04))
            t->Flags |= EG_SYNC_NV;
    }
    return TRUE;
}
