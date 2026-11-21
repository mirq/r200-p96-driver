# Hand-off to the MiniGL / OpenGL project

What a 3D driver for the HD 5450 can rely on, the API, and the next steps.
Everything here was measured on the reference machine unless marked as a plan.

## State the chip leaves behind

| Item | Value |
|---|---|
| Registers | BAR2, CPU `0x50000000`, 128 KB, little-endian: swap every access (`rol.w #8 / swap / rol.w #8`) |
| VRAM | 2048 MB; CPU window BAR0 at `0x40000000`, 256 MB, GPU address = VRAM offset (`MC_VM_FB_LOCATION` from 0) |
| GPU init | Linux `evergreen_gpu_init` for Cedar: 2 SIMDs, 1 render backend, `GB_ADDR_CONFIG` `0x02010001`, no vertex cache (vertex fetch goes through the texture cache) |
| CP | CEDAR PFP/ME microcode, 64 KB ring in VRAM with `BUF_SWAP_32BIT`, no read-pointer write-back, EOP fences into VRAM; no interrupts |
| Default state | Linux clear-state preamble at CP start, then the xf86-video-ati `evergreen_set_default_state` before the first 2D operation |
| Shaders loaded | X driver solid and copy VS/PS in the private block |
| Byte order | `docs/04-endianness.md`: ring/IB plain longs; vertices, textures, colour buffers 68k-native with the 8IN16/8IN32 swaps; shader words and ALU constants little-endian |

## VRAM layout

```
0                                        256 MB (CPU window)              2048 MB
| Picasso96 | RESERVEVRAM | private 4 MB | DMA arena 2 MB | temp 32 MB | GPU-only ...
```

`Eg3DGetInfo()` reports the offsets. The client owns:
- **Scratch** (2 MB CPU-visible, in the private block): IBs, vertices,
  shaders, small textures.
- **RESERVEVRAM=<MB>** (monitor ToolType): CPU-visible, kept from Picasso96.
- **GPU-only** (from 288 MB up, ~1.7 GB): depth buffers, back buffers, render
  targets, textures uploaded by the engine. The CPU cannot see it: copy there
  with the CP (`CP_DMA` packet, with SRC/DST swap) or a textured draw.

## API (`include/evergreen3d.h`)

Open the chip by its resident name once Picasso96 has loaded it:
`OpenLibrary("Evergreen.chip", 1)`.

| LVO | Call | Notes |
|---|---|---|
| -48 | `Eg3DGetInfo(info)` | layout, register base, device id |
| -54 | `Eg3DLock()` | takes the engine; Picasso96 draws in software meanwhile (its hooks never block) |
| -60 | `Eg3DUnlock()` | releases; the 2D path re-emits its whole state on its next use |
| -66 | `Eg3DSubmit(offset, dwords)` | runs an indirect buffer in VRAM and fences it; returns the fence (0 = failed). Only while locked. |
| -72 | `Eg3DWait(fence)` | bounded wait (~2 s without CP progress) |
| -78 | `Eg3DDone(fence)` | non-blocking test |

Rules:
1. Write IBs as plain 68k longs (`PACKET3` headers as numbers); the CP
   fetches them with a 32-bit swap. The driver flushes the host data path
   before every kick.
2. Set the ENDIAN_SWAP fields: `SQ_ENDIAN_8IN32` in vertex resources and
   vertex-fetch instructions (32-bit components), `SQ_ENDIAN_8IN16/8IN32` in
   texture resources, `ENDIAN_8IN16/8IN32` in `CB_COLORn_INFO`, index type swap
   in `INDEX_TYPE` (as Mesa does with `R600_BIG_ENDIAN`).
3. Shader words and ALU constant buffers: little-endian; write them swapped
   (`cpu_to_le32`).
4. Never MOVE16/CopyMemQuick into VRAM (the bridges corrupt line bursts).
5. Assume nothing about the engine state at Lock; set everything you use.
   Leave the ring idle (wait for your last fence) before Unlock if Picasso96
   must see your rendering.

## Proven (eg3ddemo, 2026-11-21)

`C/eg3ddemo` is a complete client: it builds its IB with the same
xf86-video-ati state code (an `EgCp` pointed at the IB memory), uploads a
68k-native checkerboard texture, two textured triangles (`DI_PT_TRILIST`,
float vertices as native longs), renders into a 640x480x32 Picasso96 screen
and checks 52 texels by readback: all right, background untouched. Picasso96's
test suite passes before and after; 2D and 3D interleave.

## Next steps for MiniGL (plan)

- Shaders: build with Mesa's r600 compiler on the host (`r600_shader.c`,
  `eg_asm.c`) or hand-written with the X driver's macros
  (`src/hw/xati/evergreen_shader.h`); a fixed-function emulation needs VS with
  a matrix in an ALU constant buffer, PS with texture * colour.
- Depth: DB registers (`DB_DEPTH_INFO`, `DB_Z_INFO`, `DB_DEPTH_CONTROL`) with
  a buffer in GPU-only VRAM; Z in the VS export.
- Vertex upload: 1.5 MB of the scratch area as a ring of vertex batches; the
  bus does ~6 MB/s, so keep vertex formats small (16-bit or packed where
  possible).
- Texture upload: CPU into scratch or RESERVEVRAM, then `CP_DMA` into
  GPU-only VRAM.
- VBlank sync for page flips: `EVERGREEN_CRTC_STATUS` bit 0 (polling; no
  interrupts are enabled).
