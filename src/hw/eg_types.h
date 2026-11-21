#ifndef EG_TYPES_H
#define EG_TYPES_H

/* Basic types for the OS-free hardware core. On the Amiga they come from
 * exec/types.h; the host build (EG_HOST) provides fixed-width equivalents so
 * the same sources run in the unit tests. */

#ifdef EG_HOST
#include <stddef.h>
#include <stdint.h>
typedef uint8_t UBYTE;
typedef int8_t BYTE;
typedef uint16_t UWORD;
typedef int16_t WORD;
typedef uint32_t ULONG;
typedef int32_t LONG;
typedef void *APTR;
typedef int16_t BOOL;
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#else
#include <stddef.h>
#include <exec/types.h>
#endif

#include <stdarg.h>

#endif
