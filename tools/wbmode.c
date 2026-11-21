/*
 * wbmode - put the Workbench on a GeForce (Prometheus) RTG mode for testing.
 *
 *   wbmode <width> <height> <depth>      e.g. wbmode 1024 768 16
 *   wbmode LIST [ALL]       board modes (0x50xxxxxx), ALL: every mode
 *
 * Writes ENV:Sys/screenmode.prefs exactly as ScreenMode's "Use" does; IPrefs
 * notices and reopens the Workbench on that mode. Only ENV: (RAM) changes:
 * ENVARC: is not touched, so a reboot restores the previous Workbench mode.
 */
#include <exec/types.h>
#include <dos/dos.h>
#include <graphics/displayinfo.h>
#include <graphics/modeid.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct GfxBase *GfxBase;

static BOOL ModeOf(ULONG id, UWORD *w, UWORD *h, UWORD *d, char *name)
{
    struct DimensionInfo dim;
    struct NameInfo nm;

    if (!GetDisplayInfoData(NULL, (UBYTE *)&dim, sizeof(dim), DTAG_DIMS, id) ||
        !GetDisplayInfoData(NULL, (UBYTE *)&nm, sizeof(nm), DTAG_NAME, id))
        return FALSE;
    *w = (UWORD)(dim.Nominal.MaxX - dim.Nominal.MinX + 1);
    *h = (UWORD)(dim.Nominal.MaxY - dim.Nominal.MinY + 1);
    *d = dim.MaxDepth;
    strncpy(name, (const char *)nm.Name, DISPLAYNAMELEN);
    name[DISPLAYNAMELEN] = 0;
    return TRUE;
}

static void Put32(UBYTE *p, ULONG v)
{
    p[0] = (UBYTE)(v >> 24); p[1] = (UBYTE)(v >> 16);
    p[2] = (UBYTE)(v >> 8);  p[3] = (UBYTE)v;
}

static void Put16(UBYTE *p, UWORD v)
{
    p[0] = (UBYTE)(v >> 8); p[1] = (UBYTE)v;
}

int main(int argc, char **argv)
{
    ULONG id = INVALID_ID, found = INVALID_ID;
    UWORD w, h, d, ww = 0, wh = 0, wd = 0;
    char name[DISPLAYNAMELEN + 1];
    BOOL list = argc > 1 && !strcasecmp(argv[1], "LIST");
    UBYTE prefs[62];
    BPTR fh;
    int rc = RETURN_OK;

    if (!list && argc < 4) {
        printf("usage: wbmode <width> <height> <depth> | LIST\n");
        return RETURN_ERROR;
    }
    if (!list) {
        ww = (UWORD)atoi(argv[1]);
        wh = (UWORD)atoi(argv[2]);
        wd = (UWORD)atoi(argv[3]);
    }
    GfxBase = (struct GfxBase *)OpenLibrary((CONST_STRPTR)"graphics.library", 39);
    if (!GfxBase)
        return RETURN_FAIL;
    while ((id = NextDisplayInfo(id)) != (ULONG)INVALID_ID) {
        if (!ModeOf(id, &w, &h, &d, name) || (list && argc > 2 ? 0 : (id & 0xff000000UL) != 0x50000000UL))
            continue;
        if (list)
            printf("%08lx %lux%lux%lu %s\n", (unsigned long)id, (unsigned long)w,
                   (unsigned long)h, (unsigned long)d, name);
        else if (w == ww && h == wh && d == wd)
            found = id;
    }
    if (list)
        goto out;
    if (found == (ULONG)INVALID_ID) {
        printf("no Prometheus mode %lux%lux%lu (try wbmode LIST)\n",
               (unsigned long)ww, (unsigned long)wh, (unsigned long)wd);
        rc = RETURN_WARN;
        goto out;
    }

    /* FORM PREF { PRHD(6) SCRM(28) } */
    memset(prefs, 0, sizeof(prefs));
    memcpy(prefs, "FORM", 4);
    Put32(prefs + 4, 4 + 8 + 6 + 8 + 28);
    memcpy(prefs + 8, "PREF", 4);
    memcpy(prefs + 12, "PRHD", 4);
    Put32(prefs + 16, 6);                 /* version 0, type 0, flags 0 */
    memcpy(prefs + 26, "SCRM", 4);
    Put32(prefs + 30, 28);
    Put32(prefs + 34 + 16, found);        /* after 4 reserved longs */
    Put16(prefs + 34 + 20, ww);
    Put16(prefs + 34 + 22, wh);
    Put16(prefs + 34 + 24, wd);
    Put16(prefs + 34 + 26, 1);            /* SMF_AUTOSCROLL */

    fh = Open((CONST_STRPTR)"ENV:Sys/screenmode.prefs", MODE_NEWFILE);
    if (!fh || Write(fh, prefs, 62) != 62) {
        printf("cannot write ENV:Sys/screenmode.prefs\n");
        rc = RETURN_ERROR;
    } else {
        printf("Workbench mode %08lx %lux%lux%lu written to ENV: (reboot restores)\n",
               (unsigned long)found, (unsigned long)ww, (unsigned long)wh, (unsigned long)wd);
    }
    if (fh)
        Close(fh);
out:
    CloseLibrary((struct Library *)GfxBase);
    return rc;
}
