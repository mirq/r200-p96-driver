#ifndef EG_LAYOUT_H
#define EG_LAYOUT_H

/*
 * CPU-visible VRAM layout (offsets from the bottom of the aperture), fixed
 * so the chip, the tools and Prometheus.card agree:
 *
 *   [ Picasso96 | RESERVEVRAM (3D) | private 4 MB | early DMA arena 2 MB ]
 *                                                   ^ ApertureLimit - 2 MB
 * VRAM above the aperture (CPU-invisible, here 2048 - 256 MB) is GPU-only:
 * temporary copy surface, later depth buffers and textures.
 */
#define EG_DMA_ARENA_SIZE   0x00200000UL
#define EG_PRIV_SIZE        0x00400000UL
#define EG_PRIV_BASE(lim)   ((lim) - EG_DMA_ARENA_SIZE - EG_PRIV_SIZE)

/* inside the private block */
#define EG_PRIV_RING        0x00000000UL   /* 64 KB command ring */
#define EG_RING_SIZE        0x00010000UL
#define EG_PRIV_FENCE       0x00010000UL   /* 4 KB: fence dwords, rptr dummy */
#define EG_PRIV_CURSOR      0x00011000UL   /* 16 KB: 64x64 ARGB cursor */
#define EG_PRIV_SHADERS     0x00020000UL   /* 64 KB shader programs */
#define EG_PRIV_IB          0x00040000UL   /* 256 KB indirect buffers */
#define EG_PRIV_STREAM      0x00080000UL   /* 1.5 MB vertices/constants ring */
#define EG_STREAM_SIZE      0x00180000UL
#define EG_PRIV_UPLOAD      0x00200000UL   /* 2 MB host-data upload (templates) */
#define EG_UPLOAD_SIZE      0x00200000UL

/* GPU-only scratch above the aperture: temporary surface for overlapping
 * copies (big enough for 4096 x 2048 x 32-bit) */
#define EG_GPU_TEMP(apsize)  (apsize)
#define EG_GPU_TEMP_SIZE     0x02000000UL

#endif
