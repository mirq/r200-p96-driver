# Big-endian pipeline: measured (Gate 4, 2026-11-21)

The 68060 writes everything in its own byte order; the GPU's swappers do
the rest. Measured on the HD 5450 with `egcp`, `eg2d` and `egmode`.

| Path | 68k writes | GPU setting | Result |
|---|---|---|---|
| Registers | `rol.w/swap/rol.w` per access | — | used everywhere |
| Scanout 8/16/32-bit | native bytes, words, longs | `GRPH_SWAP_CONTROL` none / 8IN16 / 8IN32 | photographed, colours correct |
| Command ring | plain longs | `CP_RB_CNTL` `BUF_SWAP_32BIT` | ring test, 20000 packets |
| Indirect buffers | plain longs | IB address bits 1:0 = 2 | IB test |
| Fences (EOP into VRAM) | — | GPU writes little-endian | read with one swap |
| Vertices (float bit patterns) | native longs | vertex fetch 8IN32 (resource + shader) | fills and copies land exactly |
| Fill colour buffer | pen = native pixel bits | `CB_COLOR0_INFO.ENDIAN` 8IN16 / 8IN32 | exact at 8/16/32-bit |
| Copy (texture to colour buffer) | — | no swap on either side: bits round-trip | exact at 8/16/32-bit, odd x, overlap |
| ROP3 (`CB_COLOR_CONTROL`) | — | — | invert, xor exact |
| ALU constants | 4 longs swapped per fill | none (little-endian only) | exact |
| Shader programs | words swapped once at init | none (little-endian only) | — |
| Microcode | register writes | — | — |

`eg2d`: 24 of 24 readback checks (fill with distinct-byte pens, fill
outside untouched, invert, fill at odd x, copy, copy at odd x, overlapping
copy through the GPU-only temporary surface, copy with minterm 0x60) at
8, 16 and 32-bit. 20000 16x16 fills through the ring: 5.2 s (258 us each,
every operation re-emits all engine state; to be cached).

So no bulk data is ever byte-swapped by the 68k: per operation the CPU
swaps at most the four constant longs of a fill.

## 1-bit textures (FMT_1), measured 2026-11-21

`eg2d MONO`: a 1-bit texture (`FMT_1`, linear, no endian swap) expanded by
`evergreen_expand_ps` gives exact foreground/background/transparent pixels at
8, 16 and 32-bit. The texture unit reads each byte **LSB first** (texel 0 =
bit 0); bytes stay in address order. Amiga bitmaps are MSB first, so rows
are uploaded through a bit-reverse table (`eg_bitrev`). Row pitch must be a
multiple of **512 bits (64 bytes)**: 512, 1024, 1536, 2048 work; 32-256 and
768 read the wrong rows.
