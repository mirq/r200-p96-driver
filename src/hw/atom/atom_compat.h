/*
 * Kernel-API stand-ins for the Linux AtomBIOS interpreter (atom.c), so it
 * builds unchanged in logic for the chip, the CLI tools and the host tests.
 *
 * Byte order: atom.c reads the BIOS image byte-wise (get_u8/get_u16/
 * get_u32 in atom.h) and keeps the parameter space little-endian through
 * le32_to_cpu/cpu_to_le32, exactly as on Linux/PowerPC. The helpers below
 * provide those conversions for a big-endian 68k and for the x86 host.
 */
#ifndef ATOM_COMPAT_H
#define ATOM_COMPAT_H

#include "eg_types.h"

#ifdef EG_HOST
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#else
#include <stdint.h>
#include <stdbool.h>
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;

struct card_info;

/* ---- environment services (eg_atom.c on top of struct EgHw) ---------- */
void *eg_atom_alloc(unsigned long size);          /* zeroed */
void eg_atom_free(void *p);
void eg_atom_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void eg_atom_udelay(struct card_info *card, unsigned long us);
unsigned long eg_atom_ms(struct card_info *card);

#define GFP_KERNEL 0
#define kzalloc(size, flags) eg_atom_alloc(size)
#define kcalloc(n, size, flags) eg_atom_alloc((unsigned long)(n) * (size))
#define kfree(p) eg_atom_free(p)
#define drm_can_sleep() 0

#define KERN_DEBUG ""
#define printk(...) eg_atom_log(__VA_ARGS__)
#define pr_info(...) eg_atom_log(__VA_ARGS__)
#define DRM_ERROR(...) eg_atom_log("atom: " __VA_ARGS__)
#define DRM_DEBUG(...) do { } while (0)
#define str_yes_no(b) ((b) ? "yes" : "no")

struct mutex { int unused; };
#define mutex_init(m) do { } while (0)
#define mutex_lock(m) do { } while (0)
#define mutex_unlock(m) do { } while (0)

#define EINVAL 22
#define ENOMEM 12

/* ---- byte order ------------------------------------------------------ */
static __inline__ uint32_t eg_le32(uint32_t v)
{
#if defined(EG_HOST)
    return v; /* x86 host: little-endian already */
#else
    return (v >> 24) | ((v >> 8) & 0x0000ff00UL) | ((v << 8) & 0x00ff0000UL) |
           (v << 24);
#endif
}

static __inline__ uint16_t eg_le16(uint16_t v)
{
#if defined(EG_HOST)
    return v;
#else
    return (uint16_t)((v >> 8) | (v << 8));
#endif
}

#define le32_to_cpu(v) eg_le32((uint32_t)(v))
#define cpu_to_le32(v) eg_le32((uint32_t)(v))
#define le16_to_cpu(v) eg_le16((uint16_t)(v))
#define cpu_to_le16(v) eg_le16((uint16_t)(v))

static __inline__ uint32_t get_unaligned_le32(const void *p)
{
    const uint8_t *b = (const uint8_t *)p;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
           ((uint32_t)b[3] << 24);
}

/* ---- freestanding string helpers (the chip has no C library) --------- */
#ifndef EG_HOST
void *memset(void *s, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
#endif
static __inline__ size_t eg_strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        ++n;
    return n;
}
static __inline__ int eg_strncmp(const char *a, const char *b, size_t n)
{
    for (; n; --n, ++a, ++b) {
        if (*a != *b)
            return (unsigned char)*a - (unsigned char)*b;
        if (!*a)
            break;
    }
    return 0;
}
#define strlen eg_strlen
#define strncmp eg_strncmp

#endif
