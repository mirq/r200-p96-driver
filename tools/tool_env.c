#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <devices/timer.h>
#include <exec/io.h>
#include <prometheus.h>
#include <proto/exec.h>
#include <proto/prometheus.h>
#include <proto/timer.h>

#include "tool_env.h"
#include "eg_atom.h"

struct Library *PrometheusBase;
struct Device *TimerBase;
static struct timerequest TimerRequest;
static BOOL TimerOpen;
static struct ToolEnv *Env;

static void ToolLog(struct EgHw *hw, const char *format, va_list args)
{
    (void)hw;
    vprintf(format, args);
    fflush(stdout);
}

ULONG tool_ticks(void)
{
    struct EClockVal ev;
    ReadEClock(&ev);
    return ev.ev_lo;
}

ULONG tool_ticks_to_us(struct ToolEnv *env, ULONG ticks)
{
    ULONG whole = ticks / env->EClockHz;
    ULONG rest = ticks % env->EClockHz;
    return whole * 1000000UL + (rest * 1000UL) / (env->EClockHz / 1000UL);
}

static void ToolDelay(struct EgHw *hw, ULONG microseconds)
{
    struct ToolEnv *env = (struct ToolEnv *)hw->User;
    ULONG start = tool_ticks();
    ULONG need = (microseconds / 1000UL) * (env->EClockHz / 1000UL) +
                 ((microseconds % 1000UL) * (env->EClockHz / 1000UL)) / 1000UL +
                 1;
    while (tool_ticks() - start < need)
        ;
}

static ULONG ToolMillis(struct EgHw *hw)
{
    struct ToolEnv *env = (struct ToolEnv *)hw->User;
    struct EClockVal ev;
    ReadEClock(&ev);
    /* 64-bit EClock value / (hz/1000), good for ~49 days of uptime */
    {
        ULONG k = env->EClockHz / 1000UL;
        ULONG hi = ev.ev_hi % k, lo = ev.ev_lo;
        ULONG q = 0;
        int i;
        for (i = 31; i >= 0; --i) {
            hi = (hi << 1) | (lo >> 31);
            lo <<= 1;
            q <<= 1;
            if (hi >= k) {
                hi -= k;
                q |= 1;
            }
        }
        return q;
    }
}

/* ---- AtomBIOS environment ---------------------------------------------- */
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

BOOL tool_arg(int argc, char **argv, const char *name)
{
    int i;
    for (i = 1; i < argc; ++i)
        if (!stricmp(argv[i], name))
            return TRUE;
    return FALSE;
}

const char *tool_opt(int argc, char **argv, const char *name)
{
    size_t n = strlen(name);
    int i;
    for (i = 1; i < argc; ++i)
        if (!strnicmp(argv[i], name, n) && argv[i][n] == '=')
            return argv[i] + n + 1;
    return NULL;
}

UBYTE *tool_load(const char *path, ULONG *size)
{
    FILE *f = fopen(path, "rb");
    UBYTE *buf;
    long len;

    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc(len > 0 ? len : 1);
    if (buf && fread(buf, 1, len, f) != (size_t)len) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    if (buf && size)
        *size = (ULONG)len;
    return buf;
}

BOOL tool_save(const char *path, const UBYTE *data, ULONG size)
{
    FILE *f = fopen(path, "wb");
    BOOL ok;
    if (!f)
        return FALSE;
    ok = fwrite(data, 1, size, f) == size;
    fclose(f);
    return ok;
}

BOOL tool_open(struct ToolEnv *env)
{
    struct EgHw *hw = &env->Hw;
    PCIBoard *board = NULL;
    ULONG i;

    memset(env, 0, sizeof(*env));
    Env = env;
    hw->Log = ToolLog;
    hw->Delay = ToolDelay;
    hw->Millis = ToolMillis;
    hw->User = env;

    if (OpenDevice((CONST_STRPTR)"timer.device", UNIT_MICROHZ,
                   (struct IORequest *)&TimerRequest, 0) != 0) {
        printf("cannot open timer.device\n");
        return FALSE;
    }
    TimerOpen = TRUE;
    TimerBase = TimerRequest.tr_node.io_Device;
    {
        struct EClockVal ev;
        env->EClockHz = ReadEClock(&ev);
    }

    PrometheusBase = OpenLibrary((CONST_STRPTR)"prometheus.library", 2);
    if (!PrometheusBase) {
        printf("cannot open prometheus.library V2+\n");
        return FALSE;
    }
    if (PrometheusBase->lib_Version == 4 && PrometheusBase->lib_Revision < 7)
        printf("warning: prometheus.library %d.%d; 4.7 is needed (bridge BAR)\n",
               PrometheusBase->lib_Version, PrometheusBase->lib_Revision);
    hw->PrometheusBase = PrometheusBase;

    while ((board = Prm_FindBoardTags(board, PRM_Vendor, 0x1002, TAG_END))) {
        ULONG cls = 0;
        Prm_GetBoardAttrsTags(board, PRM_Class, (ULONG)&cls, TAG_END);
        if (cls == 3)
            break;
    }
    if (!board) {
        printf("no ATI display device found\n");
        return FALSE;
    }
    hw->Gpu = board;
    for (i = 0; i < EG_MAX_BARS; ++i)
        Prm_GetBoardAttrsTags(board, PRM_MemoryAddr0 + i,
                              (ULONG)&env->GpuCpuBar[i], PRM_MemorySize0 + i,
                              (ULONG)&hw->Bar[i].Size, TAG_END);
    hw->Bridge = eg_pci_find_bridge(hw);
    if (!eg_pci_scan(hw)) {
        printf("GPU BAR scan failed\n");
        return FALSE;
    }
    hw->CpuBase = env->GpuCpuBar[0] - hw->Bar[0].PciAddr;
    if (!eg_pci_map(hw)) {
        printf("GPU BAR layout not usable\n");
        return FALSE;
    }
    if (!eg_pci_check(hw)) {
        printf("PCI set-up not safe; nothing touched\n");
        return FALSE;
    }
    return TRUE;
}

void tool_close(struct ToolEnv *env)
{
    if (env->Hw.Atom)
        eg_atom_fini(&env->Hw);
    if (PrometheusBase) {
        CloseLibrary(PrometheusBase);
        PrometheusBase = NULL;
    }
    if (TimerOpen) {
        CloseDevice((struct IORequest *)&TimerRequest);
        TimerOpen = FALSE;
    }
}
