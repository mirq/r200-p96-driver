#include "eg_hw.h"

void eg_log(struct EgHw *hw, const char *format, ...)
{
    va_list args;

    if (!hw || !hw->Log)
        return;
    va_start(args, format);
    hw->Log(hw, format, args);
    va_end(args);
}

static void TraceAccess(struct EgHw *hw, char kind, ULONG reg, ULONG value)
{
    ULONG crc = hw->TraceCrc ^ 0xffffffffUL, word[3];
    int i, b;

    /* CRC-32 over (kind, reg, value) as three big-endian longs: the same on
     * both hosts regardless of their byte order */
    word[0] = (ULONG)(UBYTE)kind;
    word[1] = reg;
    word[2] = value;
    for (i = 0; i < 3; ++i)
        for (b = 24; b >= 0; b -= 8) {
            int k;
            crc ^= (word[i] >> b) & 0xff;
            for (k = 0; k < 8; ++k)
                crc = (crc >> 1) ^ (0xedb88320UL & (0UL - (crc & 1)));
        }
    hw->TraceCrc = crc ^ 0xffffffffUL;
    hw->TraceCount++;
    if (hw->Trace)
        hw->Trace(hw, kind, reg, value);
}

void eg_delay(struct EgHw *hw, ULONG microseconds)
{
    if (!hw)
        return;
    if (hw->DryRun) {
        hw->VirtualUs += microseconds;
        TraceAccess(hw, 'D', 0, microseconds);
        return;
    }
    if (hw->Delay)
        hw->Delay(hw, microseconds);
}

ULONG eg_millis(struct EgHw *hw)
{
    if (hw->DryRun)
        return hw->VirtualUs / 1000UL;
    return hw->Millis ? hw->Millis(hw) : 0;
}

#ifndef EG_HOST
static ULONG RawRd(struct EgHw *hw, ULONG reg)
{
    return eg_swap32(*(volatile ULONG *)(hw->Mmio + reg));
}
static void RawWr(struct EgHw *hw, ULONG reg, ULONG value)
{
    *(volatile ULONG *)(hw->Mmio + reg) = eg_swap32(value);
}
#else
#define RawRd eghost_fast_rd32
#define RawWr eghost_fast_wr32
#endif

ULONG eg_rd32(struct EgHw *hw, ULONG reg)
{
    ULONG v;

    reg &= ~3UL;
    if (hw->DryRun) {
        hw->VirtualUs += 1000;
        v = (hw->Shadow && reg < hw->MmioSize) ? hw->Shadow[reg >> 2] : 0;
        TraceAccess(hw, 'R', reg, v);
        return v;
    }
    if (reg < hw->MmioSize)
        v = RawRd(hw, reg);
    else {
        RawWr(hw, EG_MM_INDEX, reg);
        v = RawRd(hw, EG_MM_DATA);
    }
    if (hw->Trace)
        TraceAccess(hw, 'R', reg, v);
    return v;
}

void eg_wr32(struct EgHw *hw, ULONG reg, ULONG value)
{
    reg &= ~3UL;
    if (hw->DryRun) {
        if (hw->Shadow && reg < hw->MmioSize)
            hw->Shadow[reg >> 2] = value;
        TraceAccess(hw, 'W', reg, value);
        return;
    }
    if (hw->Trace)
        TraceAccess(hw, 'W', reg, value);
    if (reg < hw->MmioSize)
        RawWr(hw, reg, value);
    else {
        RawWr(hw, EG_MM_INDEX, reg);
        RawWr(hw, EG_MM_DATA, value);
    }
}

ULONG eg_mask32(struct EgHw *hw, ULONG reg, ULONG clear, ULONG set)
{
    ULONG old = eg_rd32(hw, reg);
    eg_wr32(hw, reg, (old & ~clear) | set);
    return old;
}
