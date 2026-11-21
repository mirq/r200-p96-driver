/* Build environment for the copied xf86-video-ati Evergreen acceleration
 * code (evergreen_accel.c, evergreen_shader.c): its batch macros write into
 * our command ring (struct EgCp), buffer objects carry absolute GPU
 * addresses so relocations are no-ops. */
#ifndef XATI_COMPAT_H
#define XATI_COMPAT_H

#include "xati_base.h"
#include "eg_hw.h"
#include "eg_cp.h"

#ifndef EG_HOST
void *memset(void *s, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
#else
#include <string.h>
#endif

struct radeon_bo { int unused; };
struct radeon_surface {
    struct { int mode, nblk_x, nblk_y, npix_x, npix_y; } level[1];
    int tile_split, mtilea, bankw, bankh, bo_size;
};
#define RADEON_SURF_MODE_1D 2
#define RADEON_SURF_MODE_2D 3
#define RADEON_GEM_DOMAIN_GTT  0x2
#define RADEON_GEM_DOMAIN_VRAM 0x4
#define RADEON_ALIGN(x, b) (((x) + ((b) - 1)) & ~((b) - 1))

struct radeon_vbo_object {
    ULONG vb_offset, vb_size, vb_total;
    LONG vb_start_op;
    struct radeon_bo *vb_bo;
};
struct r600_accel_object {
    struct radeon_bo *bo;
    ULONG domain;
};
struct radeon_accel_state {
    struct radeon_vbo_object vbo, cbuf;
    struct radeon_bo *shaders_bo;
    int XInited;
    int XInited3D;
    ULONG dst_size;
    int ib_reset_op;
    struct r600_accel_object dst_obj;
    int prim_type;          /* Evergreen.chip: 0 = DI_PT_RECTLIST */
};

typedef struct XatiInfo {
    struct EgCp *cs;
    struct radeon_accel_state *accel_state;
    RADEONChipFamily ChipFamily;
    int num_banks;
} RADEONInfoRec, *RADEONInfoPtr, *ScrnInfoPtr;
#define RADEONPTR(p) (p)

#define radeon_ddx_cs_start(p, n, f, fn, l) ((void)eg_cp_begin((p)->cs, (n)))
#define radeon_cs_end(cs, f, fn, l) do { } while (0)
#define radeon_cs_write_reloc(cs, bo, rd, wd, fl) ((void)(bo), 0)
#define radeon_cs_write_dword(cs, d) eg_cp_out((cs), (ULONG)(d))
#define radeon_ib_discard(p) do { } while (0)
#define radeon_cs_flush_indirect(p) do { } while (0)
#define ErrorF(...) do { } while (0)

#include "radeon_reg_rop.h"
#include "evergreen_shader.h"
#include "evergreen_reg.h"
#include "evergreen_state.h"

int evergreen_solid_vs(RADEONChipFamily ChipSet, uint32_t *shader);
int evergreen_solid_ps(RADEONChipFamily ChipSet, uint32_t *shader);
int evergreen_copy_vs(RADEONChipFamily ChipSet, uint32_t *shader);
int evergreen_copy_ps(RADEONChipFamily ChipSet, uint32_t *shader);
int evergreen_expand_ps(RADEONChipFamily ChipSet, uint32_t *shader);  /* local addition */


#endif
