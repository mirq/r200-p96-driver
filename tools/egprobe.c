/* egprobe - read-only PCI survey through prometheus.library: every board,
 * its tags and its first 64 config bytes. Writes nothing. */
#include <stdio.h>
#include <exec/types.h>
#include <prometheus.h>
#include <proto/exec.h>
#include <proto/prometheus.h>

struct Library *PrometheusBase;

int main(void)
{
    PCIBoard *b = NULL;
    int n = 0;

    PrometheusBase = OpenLibrary((CONST_STRPTR)"prometheus.library", 2);
    if (!PrometheusBase) { printf("no prometheus.library\n"); return 20; }
    printf("prometheus.library %ld.%ld\n", (long)PrometheusBase->lib_Version,
           (long)PrometheusBase->lib_Revision);
    while ((b = Prm_FindBoardTags(b, TAG_END)) != NULL) {
        ULONG ven = 0, dev = 0, cls = 0, sub = 0, bus = 0, slot = 0, fn = 0;
        ULONG rom = 0, romsz = 0, i;
        Prm_GetBoardAttrsTags(b, PRM_Vendor, (ULONG)&ven, PRM_Device,
            (ULONG)&dev, PRM_Class, (ULONG)&cls, PRM_SubClass, (ULONG)&sub,
            PRM_BusNumber, (ULONG)&bus, PRM_SlotNumber, (ULONG)&slot,
            PRM_FunctionNumber, (ULONG)&fn, PRM_ROM_Address, (ULONG)&rom,
            PRM_ROM_Size, (ULONG)&romsz, TAG_END);
        printf("\n#%d %04lx:%04lx class %02lx/%02lx bus %ld slot %ld fn %ld\n",
               n++, ven, dev, cls, sub, bus, slot, fn);
        for (i = 0; i < 6; ++i) {
            ULONG a = 0, s = 0;
            Prm_GetBoardAttrsTags(b, PRM_MemoryAddr0 + i, (ULONG)&a,
                                  PRM_MemorySize0 + i, (ULONG)&s, TAG_END);
            if (a || s) printf("  BAR%ld cpu %08lx size %08lx\n", i, a, s);
        }
        if (rom || romsz) printf("  ROM  cpu %08lx size %08lx\n", rom, romsz);
        for (i = 0; i < 64; i += 4) {
            if (!(i & 15)) printf("  cfg %02lx:", i);
            printf(" %08lx", Prm_ReadConfigLong(b, (UBYTE)i));
            if ((i & 15) == 12) printf("\n");
        }
    }
    CloseLibrary(PrometheusBase);
    return 0;
}
