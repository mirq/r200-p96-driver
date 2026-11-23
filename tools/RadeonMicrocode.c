/*
 * RadeonMicrocode - extracts the Radeon 9200 CP microcode with the MPEG-2
 * iDCT handler from YOUR OWN copy of Mac OS X's ATIRadeon8500 driver, for
 * Radeon9200.chip (DEVS:Radeon9200.microcode).
 *
 *   RadeonMicrocode <ATIRadeon8500> [<output>]
 *
 * <ATIRadeon8500> is the driver binary of Mac OS X 10.4.11 (PowerPC):
 * /System/Library/Extensions/ATIRadeon8500.kext/Contents/MacOS/ATIRadeon8500
 * The default output is DEVS:Radeon9200.microcode on the Amiga and
 * Radeon9200.microcode elsewhere.
 *
 * The microcode belongs to Apple/ATI and is not distributed with the
 * driver: this program only finds the table in a file you own (by its
 * CRC-32) and copies it out. Builds with any C compiler (AmigaOS, Linux,
 * macOS).
 *
 * Copyright (C) 2026 the Radeon9200.chip authors. MIT licence.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TABLE_BYTES 2048UL

/* microcodes known to run the MPEG-2 packet: CRC-32 of the 2048 bytes and
 * the first 8 bytes, to find candidates quickly */
static const struct
{
    unsigned long crc;
    unsigned char head[8];
    const char *what;
} known[] = {
    { 0x51034AC9UL, { 0x21, 0x00, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00 },
      "Mac OS X 10.4.11" },
};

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

int main(int argc, char **argv)
{
#ifdef __amigaos__
    const char *out = argc > 2 ? argv[2] : "DEVS:Radeon9200.microcode";
#else
    const char *out = argc > 2 ? argv[2] : "Radeon9200.microcode";
#endif
    unsigned char *buf;
    long size;
    unsigned long off, k;
    FILE *f;

    if (argc < 2)
    {
        fprintf(stderr, "usage: RadeonMicrocode <ATIRadeon8500> [<output>]\n"
                "  <ATIRadeon8500>: Mac OS X 10.4.11 (PowerPC)\n"
                "  System/Library/Extensions/ATIRadeon8500.kext/Contents/MacOS/ATIRadeon8500\n");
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

    for (off = 0; off + TABLE_BYTES <= (unsigned long)size; off += 4)
        for (k = 0; k < sizeof(known) / sizeof(known[0]); k++)
            if (!memcmp(buf + off, known[k].head, 8)
             && crc32(buf + off, TABLE_BYTES) == known[k].crc)
            {
                f = fopen(out, "wb");
                if (f == NULL || fwrite(buf + off, 1, TABLE_BYTES, f) != TABLE_BYTES)
                {
                    fprintf(stderr, "cannot write %s\n", out);
                    if (f)
                        fclose(f);
                    return 10;
                }
                fclose(f);
                printf("%s: the %s microcode (offset 0x%lX) -> %s\n"
                       "Reboot: Radeon9200.chip loads it at start-up.\n",
                       argv[1], known[k].what, off, out);
                free(buf);
                return 0;
            }
    fprintf(stderr, "%s: no known Radeon microcode in it (wanted: Mac OS X 10.4.11's\n"
            "ATIRadeon8500.kext/Contents/MacOS/ATIRadeon8500)\n", argv[1]);
    free(buf);
    return 5;
}
