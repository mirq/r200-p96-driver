#define __NOLIBBASE__

#include <exec/execbase.h>
#include <exec/libraries.h>
#include <exec/resident.h>
#include <proto/exec.h>

#include "chip.h"

#define LIB_VERSION 1
#define LIB_REVISION 1

#define USED __attribute__((used))

static const char LibName[] = EG_CHIP_NAME;
static const char LibIdString[] = "Evergreen.chip 1.1 (22.11.2026)\r\n";
static const char VerTag[] USED = "\0$VER: Evergreen.chip 1.1 (22.11.2026)";

static struct EgChipBase *LibOpen(__REGA6(struct EgChipBase *base));
static LONG LibClose(__REGA6(struct EgChipBase *base));
static APTR LibExpunge(__REGA6(struct EgChipBase *base));
static LONG LibReserved(void);
static struct EgChipBase *LibInit(__REGD0(struct EgChipBase *base),
                                  __REGA0(APTR segList),
                                  __REGA6(struct ExecBase *sysBase));

/* LVO -30 InitChip, -36 InitEvergreenChipFeatures, -42 EgEarlyInit (called
 * by Prometheus.card 7.604+); -48..-78 the 3D API (include/evergreen3d.h) */
static APTR FunctionTable[] USED = {
    (APTR)LibOpen,
    (APTR)LibClose,
    (APTR)LibExpunge,
    (APTR)LibReserved,
    (APTR)InitChip,
    (APTR)InitEvergreenChipFeatures,
    (APTR)EgEarlyInit,
    (APTR)Eg3DGetInfo,
    (APTR)Eg3DLock,
    (APTR)Eg3DUnlock,
    (APTR)Eg3DSubmit,
    (APTR)Eg3DWait,
    (APTR)Eg3DDone,
    (APTR)-1
};

struct EgInitTable {
    ULONG BaseSize;
    APTR *Functions;
    APTR DataTable;
    APTR InitFunction;
};

static const struct EgInitTable InitTable USED = {
    sizeof(struct EgChipBase),
    FunctionTable,
    NULL,
    (APTR)LibInit
};

static const struct Resident RomTag USED = {
    RTC_MATCHWORD,
    (struct Resident *)&RomTag,
    (APTR)(&RomTag + 1),
    RTF_AUTOINIT,
    LIB_VERSION,
    NT_LIBRARY,
    0,
    (char *)LibName,
    (char *)LibIdString,
    (APTR)&InitTable
};

static struct EgChipBase *LibInit(__REGD0(struct EgChipBase *base),
                                  __REGA0(APTR segList),
                                  __REGA6(struct ExecBase *sysBase))
{
    struct ExecBase *SysBase = sysBase;

    if (!(SysBase->AttnFlags & AFF_68020)) {
        FreeMem((UBYTE *)base - base->Library.lib_NegSize,
                (ULONG)base->Library.lib_NegSize +
                    (ULONG)base->Library.lib_PosSize);
        return NULL;
    }
    base->Library.lib_Node.ln_Type = NT_LIBRARY;
    base->Library.lib_Node.ln_Pri = -50;
    base->Library.lib_Node.ln_Name = (char *)LibName;
    base->Library.lib_Flags = LIBF_CHANGED | LIBF_SUMUSED;
    base->Library.lib_Version = LIB_VERSION;
    base->Library.lib_Revision = LIB_REVISION;
    base->Library.lib_IdString = (char *)LibIdString;
    base->Flags = 0;
    base->Pad = 0;
    base->ExecBase = SysBase;
    base->SegList = segList;
    base->PrometheusBase = NULL;
    base->BoardInfo = NULL;
    InitSemaphore(&base->Lock);
    EgChipLogInit();
    return base;
}

static struct EgChipBase *LibOpen(__REGA6(struct EgChipBase *base))
{
    struct ExecBase *SysBase = base->ExecBase;

    if (!base->PrometheusBase) {
        base->PrometheusBase =
            OpenLibrary((CONST_STRPTR)"prometheus.library", 2);
        if (!base->PrometheusBase)
            return NULL;
    }
    ++base->Library.lib_OpenCnt;
    base->Library.lib_Flags &= (UBYTE)~LIBF_DELEXP;
    return base;
}

static LONG LibClose(__REGA6(struct EgChipBase *base))
{
    struct ExecBase *SysBase = base->ExecBase;

    if (base->Library.lib_OpenCnt == 0)
        return 0;
    if (--base->Library.lib_OpenCnt == 0) {
        EgReleaseBoard(base);
        if (base->PrometheusBase) {
            CloseLibrary(base->PrometheusBase);
            base->PrometheusBase = NULL;
        }
        if (base->Library.lib_Flags & LIBF_DELEXP)
            return (LONG)LibExpunge(base);
    }
    return 0;
}

static APTR LibExpunge(__REGA6(struct EgChipBase *base))
{
    struct ExecBase *SysBase = base->ExecBase;
    APTR segList;
    ULONG size;

    if (base->Library.lib_OpenCnt) {
        base->Library.lib_Flags |= LIBF_DELEXP;
        return NULL;
    }
    EgReleaseBoard(base);
    segList = base->SegList;
    size = (ULONG)base->Library.lib_NegSize + (ULONG)base->Library.lib_PosSize;
    Remove((struct Node *)base);
    FreeMem((UBYTE *)base - base->Library.lib_NegSize, size);
    return segList;
}

static LONG LibReserved(void)
{
    return 0;
}
