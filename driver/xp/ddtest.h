/* What bench/xpdd.c asks xp/ddtest.c, the way into the DirectDraw part of a
 * test build of ATIM6XP.DLL: ExtEscape(DDT_ESCAPE) with a DDT, which comes
 * back changed.
 * SPDX-License-Identifier: MIT */
#ifndef DDTEST_H
#define DDTEST_H

#define DDT_ESCAPE  0x6D36
#define DDT_SURFACES 12                 /* number 0 is the screen */
#define DDT_NONE    0xFF

enum {
    DDT_START,      /* forgets the surfaces, asks for the card; out: heaps, heap's start, end, codes, caps, bits of what failed */
    DDT_MAP,        /* a: 1, or 0 with b: the address; out: the address */
    DDT_CREATE,     /* a: number; b: DDSCAPS; from: 0, 0, width, height; color: FourCC, or 0; key: bits, 0: the screen's; out: address, pitch */
    DDT_DESTROY,    /* a: number */
    DDT_BLT,        /* a: to; b: from */
    DDT_LOCK, DDT_UNLOCK,       /* a: number */
    DDT_FLIP,       /* a: from; b: to; key: 1: the pages exchange their addresses, 0: they do not */
    DDT_TO_GDI,
    DDT_BLT_STATUS, DDT_FLIP_STATUS,    /* a: number */
    DDT_VBLANK,     /* out: in it */
    DDT_OVERLAY,    /* a: the overlay; b: the surface under it */
    DDT_POSITION,   /* a: the overlay; to: left, top */
    DDT_KEY,        /* a: number */
    DDT_REGISTER,   /* a: which; out: its value */
};

typedef struct {
    DWORD op, a, b, flags;
    RECTL to, from;
    DWORD color, key, rop;
    DWORD handled;                      /* what the driver returned */
    HRESULT result;                     /* its ddRVal */
    DWORD out[8];
} DDT;

#endif
