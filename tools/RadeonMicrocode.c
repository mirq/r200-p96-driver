/*
 * RadeonMicrocode - makes the Radeon 9200 CP microcode that runs the MPEG-2
 * iDCT/motion-compensation packet (PACKET3 0x31), for Radeon9200.chip
 * (DEVS:Radeon9200.microcode).
 *
 *   RadeonMicrocode <file> [<output>]
 *
 * <file> is either
 *  - R200_cp.bin from linux-firmware (radeon/R200_cp.bin, AMD's microcode,
 *    the one the driver has built in): it is patched here (see below), or
 *  - the ATIRadeon8500 driver binary of Mac OS X 10.4.11 (PowerPC),
 *    System/Library/Extensions/ATIRadeon8500.kext/Contents/MacOS/ATIRadeon8500,
 *    whose microcode is copied out.
 * The default output is DEVS:Radeon9200.microcode on the Amiga and
 * Radeon9200.microcode elsewhere. Builds with any C compiler (AmigaOS,
 * Linux, macOS).
 *
 * The patch. The Linux microcode has the 0x31 handler, but the CP stalls on
 * the first macroblock. What makes it run is a write of CP register index
 * 0x679 (MMIO 0x19E4) at four places in the texture/motion-compensation
 * code, before the coefficients are sent. The patch inserts that 2-word
 * instruction pair at those four places, moves the following code down and
 * corrects every address the move touches: the opcode dispatch table, 60
 * branch targets and 3 packed address words. To make room, the handlers of
 * PACKET3 0x28 (3D_DRAW_VBUF) and 0x2E, which Radeon9200.chip never sends,
 * go to the "unimplemented" stub. The result (CRC-32 0xAC992B66) is checked
 * before it is written, and the driver loads only the microcodes it knows.
 * The microcode stays AMD's: this program does not contain it and only
 * changes the user's own copy of the file.
 *
 * Copyright (C) 2026 the Radeon9200.chip authors. MIT licence.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TABLE_BYTES 2048UL
#define ENTRIES     256

/* microcodes extracted as they are: CRC-32 of the 2048 bytes and the first
 * 8 bytes, to find candidates quickly */
static const struct
{
    unsigned long crc;
    unsigned char head[8];
    const char *what;
} known[] = {
    { 0x51034AC9UL, { 0x21, 0x00, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00 },
      "Mac OS X 10.4.11" },
};

#define LINUX_CRC   0xF8F7C7C3UL    /* linux-firmware radeon/R200_cp.bin */
#define PATCHED_CRC 0xAC992B66UL    /* its patched form, this program's output */

/* Linux entries the 0x679 write goes in front of */
static const int insert_at[4] = { 51, 59, 64, 73 };
static const unsigned long insert_pair[2][2] = {
    { 0x00038011UL, 2 }, { 0x04002679UL, 2 }
};
/* entries whose low byte is a branch target */
static const unsigned char branch_at[60] = {
    16, 23, 26, 29, 31, 32, 34, 45, 47, 55, 62, 65, 69, 74, 75, 77, 78, 84,
    92, 97, 98, 100, 103, 105, 106, 107, 109, 112, 113, 116, 120, 121, 131,
    134, 135, 141, 144, 147, 155, 158, 159, 160, 161, 162, 163, 165, 181, 183,
    189, 200, 201, 202, 204, 206, 208, 214, 216, 220, 234, 238
};
/* entries that are four packed entry addresses */
static const unsigned char packed_at[3] = { 15, 18, 20 };
#define DISPATCH_FIRST 4             /* entries 4..13: one byte per opcode */
#define DISPATCH_WORDS 10
#define DISPATCH_OP0   0x10          /* opcode of the first byte */
#define STUB           0x5d          /* the "unimplemented" handler (Linux) */
#define CODE_FIRST     14
#define CODE_END       240           /* the 0x28/0x2E handlers follow */

static unsigned long crc32(const unsigned char *p, unsigned long n)
{
    unsigned long crc = 0xFFFFFFFFUL;
    while (n--)
    {
        int bit;
        crc ^= *p++;
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
    }
    return ~crc & 0xFFFFFFFFUL;
}

static unsigned long get32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16)
         | ((unsigned long)p[2] << 8) | p[3];
}

static void put32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

/* where Linux entry i ends up */
static unsigned new_index(unsigned i)
{
    unsigned k, n = i;
    if (i < CODE_FIRST)
        return i;
    for (k = 0; k < 4; k++)
        if (i >= (unsigned)insert_at[k])
            n += 2;
    return n;
}

static int listed(const unsigned char *list, int n, int v)
{
    int k;
    for (k = 0; k < n; k++)
        if (list[k] == v)
            return 1;
    return 0;
}

/* src: the R200_cp.bin bytes ({DATAH, DATAL} pairs); out: the driver's
 * file ({DATAL, DATAH} pairs). Returns 0 when the result checks. */
static int patch_linux(const unsigned char *src, unsigned char *out)
{
    static unsigned long in[ENTRIES][2], res[ENTRIES][2];
    unsigned char table[DISPATCH_WORDS * 4];
    unsigned i, k;

    for (i = 0; i < ENTRIES; i++)
    {
        in[i][0] = get32(src + 8 * i + 4);      /* DATAL */
        in[i][1] = get32(src + 8 * i);          /* DATAH */
    }
    memset(res, 0, sizeof(res));
    for (i = 0; i < 2; i++)
    {
        res[i][0] = in[i][0];
        res[i][1] = in[i][1];
    }
    for (i = 2; i < 4; i++)                     /* two entry addresses */
    {
        res[i][0] = new_index(in[i][0]);
        res[i][1] = in[i][1];
    }
    for (k = 0; k < DISPATCH_WORDS; k++)
        put32(table + 4 * k, in[DISPATCH_FIRST + k][0]);
    for (k = 0; k < sizeof(table); k++)
    {
        unsigned op = DISPATCH_OP0 + k;
        unsigned v = (op == 0x28 || op == 0x2E) ? STUB : table[k];
        v = new_index(v);
        if (v > 255)
            return -1;
        table[k] = (unsigned char)v;
    }
    for (k = 0; k < DISPATCH_WORDS; k++)
    {
        res[DISPATCH_FIRST + k][0] = get32(table + 4 * k);
        res[DISPATCH_FIRST + k][1] = in[DISPATCH_FIRST + k][1];
    }
    for (i = CODE_FIRST; i < CODE_END; i++)
    {
        unsigned long a = in[i][0];
        if (listed(branch_at, sizeof(branch_at), (int)i))
            a = (a & ~0xffUL) | new_index(a & 0xff);
        if (listed(packed_at, sizeof(packed_at), (int)i))
        {
            unsigned char b[4];
            put32(b, a);
            for (k = 0; k < 4; k++)
                b[k] = (unsigned char)new_index(b[k]);
            a = get32(b);
        }
        res[new_index(i)][0] = a;
        res[new_index(i)][1] = in[i][1];
    }
    for (k = 0; k < 4; k++)
    {
        unsigned j = new_index((unsigned)insert_at[k]) - 2;
        res[j][0] = insert_pair[0][0]; res[j][1] = insert_pair[0][1];
        res[j + 1][0] = insert_pair[1][0]; res[j + 1][1] = insert_pair[1][1];
    }
    for (i = 0; i < ENTRIES; i++)
    {
        put32(out + 8 * i, res[i][0]);
        put32(out + 8 * i + 4, res[i][1]);
    }
    return crc32(out, TABLE_BYTES) == PATCHED_CRC ? 0 : -1;
}

static int write_file(const char *out, const unsigned char *p)
{
    FILE *f = fopen(out, "wb");
    if (f == NULL || fwrite(p, 1, TABLE_BYTES, f) != TABLE_BYTES)
    {
        fprintf(stderr, "cannot write %s\n", out);
        if (f)
            fclose(f);
        return 10;
    }
    if (fclose(f) != 0)
    {
        fprintf(stderr, "cannot write %s\n", out);
        return 10;
    }
    return 0;
}

int main(int argc, char **argv)
{
#ifdef __amigaos__
    const char *out = argc > 2 ? argv[2] : "DEVS:Radeon9200.microcode";
#else
    const char *out = argc > 2 ? argv[2] : "Radeon9200.microcode";
#endif
    static unsigned char patched[TABLE_BYTES];
    unsigned char *buf;
    long size;
    unsigned long off, k;
    int rc;
    FILE *f;

    if (argc < 2)
    {
        fprintf(stderr, "usage: RadeonMicrocode <file> [<output>]\n"
                "  <file>: R200_cp.bin from linux-firmware (patched), or\n"
                "  Mac OS X 10.4.11's ATIRadeon8500.kext/Contents/MacOS/ATIRadeon8500\n");
        return 10;
    }
    f = fopen(argv[1], "rb");
    if (f == NULL)
    {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 10;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < (long)TABLE_BYTES || (buf = malloc(size)) == NULL
     || fread(buf, 1, size, f) != (size_t)size)
    {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        fclose(f);
        return 10;
    }
    fclose(f);

    if (size == (long)TABLE_BYTES && crc32(buf, TABLE_BYTES) == LINUX_CRC)
    {
        if (patch_linux(buf, patched) != 0)
        {
            fprintf(stderr, "%s: the patched microcode does not check\n", argv[1]);
            free(buf);
            return 20;
        }
        rc = write_file(out, patched);
        if (rc == 0)
            printf("%s: Linux R200 microcode, patched for MPEG-2 -> %s\n"
                   "Reboot: Radeon9200.chip loads it at start-up.\n", argv[1], out);
        free(buf);
        return rc;
    }
    if (size == (long)TABLE_BYTES && crc32(buf, TABLE_BYTES) == PATCHED_CRC)
    {
        rc = write_file(out, buf);
        if (rc == 0)
            printf("%s: already the patched microcode -> %s\n", argv[1], out);
        free(buf);
        return rc;
    }

    for (off = 0; off + TABLE_BYTES <= (unsigned long)size; off += 4)
        for (k = 0; k < sizeof(known) / sizeof(known[0]); k++)
            if (!memcmp(buf + off, known[k].head, 8)
             && crc32(buf + off, TABLE_BYTES) == known[k].crc)
            {
                rc = write_file(out, buf + off);
                if (rc == 0)
                    printf("%s: the %s microcode (offset 0x%lX) -> %s\n"
                           "Reboot: Radeon9200.chip loads it at start-up.\n",
                           argv[1], known[k].what, off, out);
                free(buf);
                return rc;
            }
    fprintf(stderr, "%s: neither linux-firmware's R200_cp.bin (CRC-32 %08lX)\n"
            "nor a known Mac OS X ATIRadeon8500 driver\n", argv[1], LINUX_CRC);
    free(buf);
    return 5;
}
