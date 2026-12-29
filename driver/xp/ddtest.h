/* What bench/xpdd.c and bench/xpd3d.h ask xp/ddtest.c, the way into the
 * DirectDraw and Direct3D parts of a test build of ATIM6XP.DLL:
 * ExtEscape(DDT_ESCAPE) with a DDT, or DDT_ESCAPE3D with a DDT3D, which come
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

#define DDT_ESCAPE3D 0x6D37
#define DDT_SURFACES3D 12000            /* counted for themselves; the handles are 1 more */
#define DDT_LEVELS  12

enum {
    /* after DDT_START; out: the texture formats, operations of DirectX 7 and of DirectX 8, how many formats DirectX 8
     * is told of, bits of what failed */
    DDT3D_START,
    DDT3D_CREATE,   /* a: number of the largest level, the others follow; memory: its address in system memory, or 0;
                     * out: where each level is, pitch: their pitches */
    DDT3D_DESTROY,  /* a: number of the largest level; levels */
    DDT3D_LOCK, DDT3D_UNLOCK,   /* a: number */
    DDT3D_FILL,     /* a: number; r, color; flags: DDBLT_* */
    DDT3D_KEY,      /* a: number; color: the key */
    DDT3D_OPEN,     /* a: the target; b: the depth buffer; flags: the version of DirectX, 3 for 7; out: the context */
    DDT3D_CLOSE,    /* a: the context */
    DDT3D_DRAW,     /* a: the context; b: the number of the commands' surface; bytes, vertices, count, fvf, states */
};

typedef struct {
    DWORD op, a, b, flags;
    DWORD levels, caps, caps2, width, height;
    DDPIXELFORMAT format;
    DWORD memory, pitch[DDT_LEVELS];    /* pitch: also what the program has chosen in system memory */
    RECTL r;
    DWORD color;
    DWORD bytes, vertices, count, fvf, states;
    DWORD handled;
    HRESULT result;
    DWORD out[DDT_LEVELS];
} DDT3D;

#endif
