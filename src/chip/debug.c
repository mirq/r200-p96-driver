/*
 * Chip services: logging and the AtomBIOS interpreter's allocator.
 *
 * DEBUG builds send eg_log()/atom output to the serial port through exec's
 * RawPutChar (the TF4060's fake serial port, recorded by the TF Pi). The
 * formatter is our own, with C semantics (int is 32-bit here), so format
 * strings from the ported Linux code need no 'l' modifiers. Release builds
 * log nothing.
 */
#include <exec/execbase.h>
#include <exec/memory.h>
#include <inline/macros.h>
#include <proto/exec.h>

#include "chip.h"
#include "eg_atom.h"

#define SYSBASE (*(struct ExecBase **)4UL)

void *eg_atom_alloc(unsigned long size)
{
    struct ExecBase *SysBase = SYSBASE;
    return AllocVec(size ? size : 1, MEMF_PUBLIC | MEMF_CLEAR);
}

void eg_atom_free(void *p)
{
    struct ExecBase *SysBase = SYSBASE;
    if (p)
        FreeVec(p);
}

#ifdef DEBUG

#define RawPutChar(c) \
    LP1NR(0x204, RawPutChar, UBYTE, c, d0, , SysBase)

static void Out(char c)
{
    struct ExecBase *SysBase = SYSBASE;
    RawPutChar((UBYTE)c);
}

static void Num(unsigned long v, int base, int upper, int width, char pad,
                int neg, int left)
{
    char buf[12];
    int n = 0, len;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    do {
        buf[n++] = digits[v % base];
        v /= base;
    } while (v && n < 11);
    len = n + (neg ? 1 : 0);
    if (!left && pad == ' ')
        while (width-- > len)
            Out(' ');
    if (neg)
        Out('-');
    if (!left && pad == '0')
        while (width-- > len)
            Out('0');
    while (n)
        Out(buf[--n]);
    if (left)
        while (width-- > len)
            Out(' ');
}

static void VFormat(const char *f, va_list ap)
{
    for (; *f; ++f) {
        int width = 0, left = 0;
        char pad = ' ';
        if (*f != '%') {
            if (*f == '\n')
                Out('\r');
            Out(*f);
            continue;
        }
        ++f;
        if (*f == '-') { left = 1; ++f; }
        if (*f == '0') { pad = '0'; ++f; }
        while (*f >= '0' && *f <= '9')
            width = width * 10 + (*f++ - '0');
        while (*f == 'l' || *f == 'h' || *f == 'z')
            ++f;
        switch (*f) {
        case 'd': case 'i': {
            long v = va_arg(ap, long);
            Num(v < 0 ? (unsigned long)-v : (unsigned long)v, 10, 0, width, pad, v < 0, left);
            break;
        }
        case 'u': Num(va_arg(ap, unsigned long), 10, 0, width, pad, 0, left); break;
        case 'x': Num(va_arg(ap, unsigned long), 16, 0, width, pad, 0, left); break;
        case 'X': Num(va_arg(ap, unsigned long), 16, 1, width, pad, 0, left); break;
        case 'p': Num(va_arg(ap, unsigned long), 16, 0, 8, '0', 0, 0); break;
        case 'c': Out((char)va_arg(ap, int)); break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            int n = 0;
            if (!s) s = "(null)";
            while (s[n]) ++n;
            if (!left) while (width-- > n) Out(' ');
            while (*s) Out(*s++);
            if (left) while (width-- > n) Out(' ');
            break;
        }
        case '%': Out('%'); break;
        default: Out('%'); if (*f) Out(*f); else --f; break;
        }
    }
}

static void ChipLog(struct EgHw *hw, const char *format, va_list args)
{
    (void)hw;
    VFormat(format, args);
}

EgLogFunc EgLogFunc_(void)
{
    return ChipLog;
}

void eg_atom_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    VFormat(fmt, ap);
    va_end(ap);
}

#else

EgLogFunc EgLogFunc_(void)
{
    return NULL;
}

void eg_atom_log(const char *fmt, ...)
{
    (void)fmt;
}

#endif

void EgChipLogInit(void)
{
}
