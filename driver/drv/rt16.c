/* The two functions of the C runtime that the 16-bit driver needs, so
 * that it links without Open Watcom's clibs.lib. Small model, near calls. */
#include <stddef.h>

#pragma function(_fmemcpy, _fmemset)
#undef _fmemcpy
#undef _fmemset

void copy_far(void __far *d, const void __far *s, size_t n);
#pragma aux copy_far = \
    "push ds"          \
    "mov  ds, dx"      \
    "mov  dx, cx"      \
    "shr  cx, 1"       \
    "shr  cx, 1"       \
    "cld"              \
    "rep  movsd"       \
    "mov  cx, dx"      \
    "and  cx, 3"       \
    "rep  movsb"       \
    "pop  ds"          \
    parm [es di] [dx si] [cx] modify [cx dx si di];

void fill_far(void __far *d, unsigned char c, size_t n);
#pragma aux fill_far = "cld" "rep stosb" parm [es di] [al] [cx] modify [cx di];

void __far *_fmemcpy(void __far *d, const void __far *s, size_t n)
{
    copy_far(d, s, n);
    return d;
}

void __far *_fmemset(void __far *d, int c, size_t n)
{
    fill_far(d, (unsigned char)c, n);
    return d;
}
