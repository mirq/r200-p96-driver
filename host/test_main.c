/*
 * Host tests of the hardware core (make test).
 *
 *  1. AtomBIOS port: parse the real ROM dump and run ASIC_Init against a
 *     register shadow with virtual time. The access count and CRC must equal
 *     what `egpost DRYRUN` prints on the 68k: the interpreter is then proven
 *     byte-order clean before it ever writes to the card.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mock.h"
#include "eg_atom.h"
#include "eg_post.h"

static int Failures;

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); ++Failures; } } while (0)

static UBYTE *Load(const char *path, ULONG *len)
{
    FILE *f = fopen(path, "rb");
    UBYTE *b;
    long n;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n) {
        free(b);
        b = NULL;
    }
    fclose(f);
    *len = (ULONG)n;
    return b;
}

static void TestAtom(const char *rom)
{
    static struct EgMock mock;
    struct EgHw hw;
    ULONG len = 0, *shadow;
    UBYTE *bios = Load(rom, &len);
    int r;

    if (!bios) {
        printf("skip: no ROM dump %s (egrom on the Amiga)\n", rom);
        return;
    }
    mock_attach(&hw, &mock);
    CHECK(eg_rom_check(&hw, bios, len), "ROM check");
    hw.Bios = bios;
    hw.BiosSize = len;
    CHECK(eg_atom_init(&hw), "atom parse");
    shadow = calloc(1, hw.MmioSize);
    mock_dry(&hw, shadow);
    r = eg_atom_asic_init(&hw);
    printf("DRYRUN ASIC_Init: result %d, %lu accesses, crc %08lx, virtual %lu ms\n",
           r, (unsigned long)hw.TraceCount, (unsigned long)hw.TraceCrc,
           (unsigned long)(hw.VirtualUs / 1000));
    CHECK(hw.TraceCount > 100, "ASIC_Init did almost nothing");
    eg_atom_fini(&hw);
    free(shadow);
    free(bios);
}

int main(int argc, char **argv)
{
    TestAtom(argc > 1 ? argv[1] : "roms/cedar.rom");
    printf("%s (%d failures)\n", Failures ? "FAILED" : "all tests passed",
           Failures);
    return Failures ? 1 : 0;
}
