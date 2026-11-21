/*
 * egdma - early DMA arena check: allocate DMA memory through
 * prometheus.library before or after the monitor is loaded, write a
 * pattern, read it back.
 *
 *   egdma [SIZE=65536]
 *
 * Before the monitor is loaded this makes Prometheus.card call
 * Evergreen.chip's early init (POST) and put its 2 MB arena at the top of
 * the 256 MB window (expected CPU 0x4FE00000).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <exec/types.h>
#include <proto/exec.h>
#include <prometheus.h>
#include <proto/prometheus.h>

struct Library *PrometheusBase;

int main(int argc, char **argv)
{
    ULONG size = 65536, i, bad = 0;
    volatile ULONG *buf;
    APTR phys;

    if (argc > 1 && !strnicmp(argv[1], "SIZE=", 5))
        size = strtoul(argv[1] + 5, NULL, 0);
    PrometheusBase = OpenLibrary((CONST_STRPTR)"prometheus.library", 2);
    if (!PrometheusBase) {
        printf("no prometheus.library\n");
        return 20;
    }
    buf = (volatile ULONG *)Prm_AllocDMABuffer(size);
    if (!buf) {
        printf("AllocDMABuffer(%lu) failed\n", size);
        CloseLibrary(PrometheusBase);
        return 10;
    }
    phys = Prm_GetPhysicalAddress((APTR)buf);
    for (i = 0; i < size / 4; ++i)
        buf[i] = i * 0x9E3779B1UL ^ 0x5A5AA5A5UL;
    for (i = 0; i < size / 4; ++i)
        if (buf[i] != (i * 0x9E3779B1UL ^ 0x5A5AA5A5UL))
            ++bad;
    printf("DMA buffer %lu bytes at CPU %08lx (PCI %08lx): %s\n", size,
           (ULONG)buf, (ULONG)phys, bad ? "ERRORS" : "pattern ok");
    Prm_FreeDMABuffer((APTR)buf, size);
    CloseLibrary(PrometheusBase);
    return bad ? 10 : 0;
}
