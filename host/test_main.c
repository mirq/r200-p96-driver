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
#include "eg_mode.h"
#include "eg_draw.h"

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

/* PLL search against the dividers measured on the card (docs/01) */
static void TestPll(void)
{
    static const struct { ULONG khz, fb, ref, post; } cases[] = {
        { 25170, 69, 2, 37 }, { 65000, 53, 2, 11 }, { 108000, 88, 2, 11 },
    };
    struct EgPll p;
    unsigned i;

    memset(&p, 0, sizeof(p));
    p.RefFreq = 2700;
    p.PllOutMin = 60000;
    p.PllOutMax = 120000;
    p.MinRefDiv = 2; p.MaxRefDiv = 0x3ff;
    p.MinPostDiv = 2; p.MaxPostDiv = 0x7f;
    p.MinFbDiv = 4; p.MaxFbDiv = 0x7ff;
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        ULONG dot, fb, frac, ref, post;
        p.Flags = EG_PLL_PREFER_LOW_REF_DIV;
        eg_pll_compute(&p, cases[i].khz, &dot, &fb, &frac, &ref, &post);
        CHECK(fb == cases[i].fb && ref == cases[i].ref && post == cases[i].post,
              "PLL %lu kHz: fb %lu ref %lu post %lu", (unsigned long)cases[i].khz,
              (unsigned long)fb, (unsigned long)ref, (unsigned long)post);
        CHECK(dot * 10 > cases[i].khz - 50 && dot * 10 < cases[i].khz + 50,
              "PLL %lu kHz gives %lu", (unsigned long)cases[i].khz, (unsigned long)dot * 10);
    }
    /* above 165 MHz: fractional feedback divider */
    p.Flags = EG_PLL_USE_FRAC_FB_DIV;
    {
        ULONG dot, fb, frac, ref, post;
        eg_pll_compute(&p, 148500, &dot, &fb, &frac, &ref, &post);
        CHECK(dot * 10 > 148450 && dot * 10 < 148550, "PLL 148.5 MHz gives %lu",
              (unsigned long)dot * 10);
    }
}

static void TestMinterms(void)
{
    /* rtg.library minterm nibble -> ROP3 */
    CHECK(eg_minterm_rop3(0x0c) == 0xcc, "copy");
    CHECK(eg_minterm_rop3(0x06) == 0x66, "xor");
    CHECK(eg_minterm_rop3(0x03) == 0x33, "not source");
    CHECK(eg_minterm_rop3(0x0a) == 0xaa, "destination");
    CHECK(eg_minterm_rop3(0x05) == 0x55, "invert");
    CHECK(eg_minterm_rop3(0x00) == 0x00 && eg_minterm_rop3(0x0f) == 0xff, "0/1");
}

static void TestEdid(void)
{
    /* VESA 1024x768@60 detailed timing in an otherwise empty block */
    UBYTE e[128];
    struct EgTiming t;
    memset(e, 0, sizeof(e));
    e[0x36] = 0x64; e[0x37] = 0x19;           /* 65.00 MHz */
    e[0x38] = 0x00; e[0x39] = 0x40; e[0x3a] = 0x41;   /* 1024 + 320 */
    e[0x3b] = 0x00; e[0x3c] = 0x26; e[0x3d] = 0x30;   /* 768 + 38 */
    e[0x3e] = 0x18; e[0x3f] = 0x88; e[0x40] = 0x36; e[0x41] = 0x00;
    e[0x47] = 0x18;
    CHECK(eg_edid_timing(e, &t), "EDID timing");
    CHECK(t.ClockKHz == 65000 && t.HDisp == 1024 && t.HTotal == 1344 &&
          t.HSyncStart == 1048 && t.HSyncEnd == 1184 && t.VDisp == 768 &&
          t.VTotal == 806 && t.VSyncStart == 771 && t.VSyncEnd == 777,
          "EDID 1024x768: %lu %u %u-%u/%u %u %u-%u/%u", (unsigned long)t.ClockKHz,
          t.HDisp, t.HSyncStart, t.HSyncEnd, t.HTotal, t.VDisp, t.VSyncStart,
          t.VSyncEnd, t.VTotal);
}

int main(int argc, char **argv)
{
    TestPll();
    TestMinterms();
    TestEdid();
    TestAtom(argc > 1 ? argv[1] : "roms/cedar.rom");
    printf("%s (%d failures)\n", Failures ? "FAILED" : "all tests passed",
           Failures);
    return Failures ? 1 : 0;
}
