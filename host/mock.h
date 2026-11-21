#ifndef EG_MOCK_H
#define EG_MOCK_H

#include "eg_hw.h"

/* Host stand-in for the card: a register file the fast accessors read and
 * write, and PCI config space for one GPU and its bridge. */
struct EgMock {
    ULONG Regs[0x20000 / 4];
    UBYTE GpuCfg[256];
    UBYTE BridgeCfg[256];
    ULONG Writes;
};

void mock_attach(struct EgHw *hw, struct EgMock *mock);
void mock_dry(struct EgHw *hw, ULONG *shadow);

#endif
