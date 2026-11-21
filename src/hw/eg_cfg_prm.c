/* PCI configuration access through prometheus.library (V2+). The library
 * swaps config values in software, so these return plain numbers at real
 * register offsets. */
#include <exec/types.h>
#include <prometheus.h>
#include <proto/prometheus.h>

#include "eg_hw.h"

#define PRM_BASE struct Library *PrometheusBase = hw->PrometheusBase

ULONG eg_cfg_rd32(struct EgHw *hw, APTR board, UBYTE offset)
{
    PRM_BASE;
    return Prm_ReadConfigLong((PCIBoard *)board, offset);
}

UWORD eg_cfg_rd16(struct EgHw *hw, APTR board, UBYTE offset)
{
    PRM_BASE;
    return Prm_ReadConfigWord((PCIBoard *)board, offset);
}

UBYTE eg_cfg_rd08(struct EgHw *hw, APTR board, UBYTE offset)
{
    PRM_BASE;
    return Prm_ReadConfigByte((PCIBoard *)board, offset);
}

void eg_cfg_wr32(struct EgHw *hw, APTR board, UBYTE offset, ULONG value)
{
    PRM_BASE;
    Prm_WriteConfigLong((PCIBoard *)board, value, offset);
}

void eg_cfg_wr16(struct EgHw *hw, APTR board, UBYTE offset, UWORD value)
{
    PRM_BASE;
    Prm_WriteConfigWord((PCIBoard *)board, value, offset);
}

void eg_cfg_wr08(struct EgHw *hw, APTR board, UBYTE offset, UBYTE value)
{
    PRM_BASE;
    Prm_WriteConfigByte((PCIBoard *)board, value, offset);
}

/* The PCI-to-PCI bridge whose secondary..subordinate range holds the GPU's
 * bus, or NULL when the GPU sits directly on the Prometheus bus. */
APTR eg_pci_find_bridge(struct EgHw *hw)
{
    struct Library *PrometheusBase = hw->PrometheusBase;
    PCIBoard *board = NULL;
    ULONG bus = 0;

    Prm_GetBoardAttrsTags((PCIBoard *)hw->Gpu, PRM_BusNumber, (ULONG)&bus,
                          TAG_END);
    hw->GpuBus = (UBYTE)bus;
    if (!bus)
        return NULL;
    while ((board = Prm_FindBoardTags(board, TAG_END)) != NULL) {
        ULONG cls = 0, sub = 0;
        Prm_GetBoardAttrsTags(board, PRM_Class, (ULONG)&cls, PRM_SubClass,
                              (ULONG)&sub, TAG_END);
        if (cls == 6 && sub == 4) {
            UBYTE secondary = Prm_ReadConfigByte(board, 0x19);
            UBYTE subordinate = Prm_ReadConfigByte(board, 0x1a);
            if (bus >= secondary && bus <= subordinate)
                return board;
        }
    }
    return NULL;
}
