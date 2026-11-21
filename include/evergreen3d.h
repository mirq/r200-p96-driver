#ifndef EVERGREEN3D_H
#define EVERGREEN3D_H

/*
 * Evergreen.chip 3D hand-off API (docs/03-3d-handoff.md).
 *
 * Open the chip by its resident name after Picasso96 has loaded it:
 *     Eg3DBase = OpenLibrary("Evergreen.chip", 1);
 * Command buffers are indirect buffers in VRAM, written by the 68k as
 * plain longs (the CP fetches them with a 32-bit swap). Bulk data (vertices,
 * textures, render targets) is 68k-native with the GPU's ENDIAN_SWAP fields
 * set; shader programs and ALU constant buffers are little-endian only.
 */

#include <exec/types.h>

#define EG3D_VERSION 1

struct Eg3DInfo {
    ULONG Version;          /* EG3D_VERSION */
    ULONG StructSize;
    APTR Aperture;          /* CPU address of VRAM offset 0 (no MOVE16!) */
    ULONG ApertureSize;     /* CPU-visible VRAM bytes */
    ULONG VramSize;         /* all VRAM */
    ULONG VramGpuBase;      /* GPU address of VRAM offset 0 */
    ULONG ScratchOffset;    /* 2 MB CPU-visible, owned by the 3D client: */
    ULONG ScratchSize;      /*   IBs, vertices, shaders, small textures */
    ULONG ReserveOffset;    /* RESERVEVRAM=<MB> block, CPU-visible */
    ULONG ReserveSize;
    ULONG GpuOnlyOffset;    /* VRAM the CPU cannot see: depth buffers, */
    ULONG GpuOnlySize;      /*   render targets, uploaded textures */
    APTR Registers;         /* MMIO (little-endian registers) */
    ULONG RegistersSize;
    UWORD DeviceId;
    UWORD Pad;
};

#if defined(__GNUC__) && !defined(EG3D_NO_INLINES)
#include <inline/macros.h>
/* LVO -48 */
#define Eg3DGetInfo(info) \
    LP1(0x30, BOOL, Eg3DGetInfo, struct Eg3DInfo *, info, a0, , Eg3DBase)
/* -54: take the engine; 2D drawing goes to the CPU meanwhile */
#define Eg3DLock() \
    LP0(0x36, BOOL, Eg3DLock, , Eg3DBase)
/* -60: give it back; the 2D state is re-emitted on its next use */
#define Eg3DUnlock() \
    LP0NR(0x3c, Eg3DUnlock, , Eg3DBase)
/* -66: run an IB (VRAM offset, dwords) and fence it; returns the fence
 * (0 = failed). Only while locked. */
#define Eg3DSubmit(offset, dwords) \
    LP2(0x42, ULONG, Eg3DSubmit, ULONG, offset, d0, ULONG, dwords, d1, , Eg3DBase)
/* -72: wait for a fence (bounded, ~2 s without progress) */
#define Eg3DWait(fence) \
    LP1(0x48, BOOL, Eg3DWait, ULONG, fence, d0, , Eg3DBase)
/* -78: has the fence passed? */
#define Eg3DDone(fence) \
    LP1(0x4e, BOOL, Eg3DDone, ULONG, fence, d0, , Eg3DBase)
#endif

#endif
