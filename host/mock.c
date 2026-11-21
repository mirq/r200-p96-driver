#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mock.h"
#include "eg_atom.h"

static struct EgMock *MockOf(struct EgHw *hw)
{
    return (struct EgMock *)hw->User;
}

ULONG eghost_fast_rd32(struct EgHw *hw, ULONG reg)
{
    struct EgMock *m = MockOf(hw);
    return reg < sizeof(m->Regs) ? m->Regs[reg >> 2] : 0xffffffffUL;
}

void eghost_fast_wr32(struct EgHw *hw, ULONG reg, ULONG value)
{
    struct EgMock *m = MockOf(hw);
    if (reg < sizeof(m->Regs))
        m->Regs[reg >> 2] = value;
    m->Writes++;
}

static UBYTE *Cfg(struct EgHw *hw, APTR board)
{
    struct EgMock *m = MockOf(hw);
    return board == (APTR)m->BridgeCfg ? m->BridgeCfg : m->GpuCfg;
}

ULONG eg_cfg_rd32(struct EgHw *hw, APTR board, UBYTE o)
{
    UBYTE *c = Cfg(hw, board);
    return c[o] | (c[o + 1] << 8) | (c[o + 2] << 16) | ((ULONG)c[o + 3] << 24);
}
UWORD eg_cfg_rd16(struct EgHw *hw, APTR board, UBYTE o)
{
    UBYTE *c = Cfg(hw, board);
    return (UWORD)(c[o] | (c[o + 1] << 8));
}
UBYTE eg_cfg_rd08(struct EgHw *hw, APTR board, UBYTE o)
{
    return Cfg(hw, board)[o];
}
void eg_cfg_wr32(struct EgHw *hw, APTR board, UBYTE o, ULONG v)
{
    UBYTE *c = Cfg(hw, board);
    c[o] = (UBYTE)v; c[o + 1] = (UBYTE)(v >> 8);
    c[o + 2] = (UBYTE)(v >> 16); c[o + 3] = (UBYTE)(v >> 24);
}
void eg_cfg_wr16(struct EgHw *hw, APTR board, UBYTE o, UWORD v)
{
    UBYTE *c = Cfg(hw, board);
    c[o] = (UBYTE)v; c[o + 1] = (UBYTE)(v >> 8);
}
void eg_cfg_wr08(struct EgHw *hw, APTR board, UBYTE o, UBYTE v)
{
    Cfg(hw, board)[o] = v;
}
APTR eg_pci_find_bridge(struct EgHw *hw)
{
    return MockOf(hw)->BridgeCfg;
}

static void MockLog(struct EgHw *hw, const char *format, va_list args)
{
    (void)hw;
    vprintf(format, args);
}

static void MockDelay(struct EgHw *hw, ULONG us)
{
    (void)hw;
    (void)us;
}

void mock_attach(struct EgHw *hw, struct EgMock *mock)
{
    memset(hw, 0, sizeof(*hw));
    memset(mock, 0, sizeof(*mock));
    hw->User = mock;
    hw->Log = MockLog;
    hw->Delay = MockDelay;
    hw->MmioSize = sizeof(mock->Regs);
    hw->Gpu = mock->GpuCfg;
    hw->Bridge = mock->BridgeCfg;
}

void mock_dry(struct EgHw *hw, ULONG *shadow)
{
    hw->DryRun = 1;
    hw->Shadow = shadow;
    hw->VirtualUs = 0;
    hw->TraceCount = 0;
    hw->TraceCrc = 0;
}

/* AtomBIOS environment */
void *eg_atom_alloc(unsigned long size)
{
    return calloc(1, size ? size : 1);
}
void eg_atom_free(void *p)
{
    free(p);
}
void eg_atom_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}
