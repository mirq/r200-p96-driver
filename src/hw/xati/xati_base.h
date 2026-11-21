/* Minimal stand-ins for the X server / radeon DDX types used by the copied
 * xf86-video-ati Evergreen acceleration code. */
#ifndef XATI_BASE_H
#define XATI_BASE_H

#include "eg_types.h"
#include <stdint.h>
#include <stdbool.h>

#define X_LITTLE_ENDIAN 1234
#define X_BIG_ENDIAN    4321
#ifdef EG_HOST
#define X_BYTE_ORDER X_LITTLE_ENDIAN
#else
#define X_BYTE_ORDER X_BIG_ENDIAN
#endif

typedef int Bool;
typedef unsigned long Pixel;

typedef enum {
    CHIP_FAMILY_UNKNOW = 0,
    CHIP_FAMILY_CEDAR = 100,
    CHIP_FAMILY_REDWOOD, CHIP_FAMILY_JUNIPER, CHIP_FAMILY_CYPRESS,
    CHIP_FAMILY_HEMLOCK, CHIP_FAMILY_PALM, CHIP_FAMILY_SUMO,
    CHIP_FAMILY_SUMO2, CHIP_FAMILY_BARTS, CHIP_FAMILY_TURKS,
    CHIP_FAMILY_CAICOS, CHIP_FAMILY_CAYMAN, CHIP_FAMILY_ARUBA
} RADEONChipFamily;

/* GPU words as the GPU reads them: on the 68k, a long holding the
 * byte-swapped value lands in memory in little-endian order */
#ifdef EG_HOST
#define cpu_to_le32(x) (x)
#else
#define cpu_to_le32(x) ((uint32_t)((((uint32_t)(x)) >> 24) | ((((uint32_t)(x)) >> 8) & 0xff00) | \
                        ((((uint32_t)(x)) << 8) & 0xff0000) | (((uint32_t)(x)) << 24)))
#endif

#endif
