/* Windows XP: what the OpenGL driver ATIM6OGL.DLL asks the display driver
 * ATIM6XP.DLL (xp/gl.c). On Windows 98 it calls DirectDraw and ATIM6DD.DLL
 * for this. ExtEscape(M6GL_ESCAPE) with an M6GLCALL, which comes back changed.
 * SPDX-License-Identifier: MIT */
#ifndef M6GLESC_H
#define M6GLESC_H

#define M6GL_ESCAPE     0x6D38
#define M6GL_CALLS      1               /* the version of all this */
#define M6GL_LEVELS     12              /* 2048 to 1 */
#define M6GL_SURFACES   16384           /* of a process */

enum {
    GLK_START,          /* out: memory, width, height, bpp; count: surfaces of all processes */
    GLK_CREATE,         /* kind, width, height, format, levels; out: surface, offset, pitch */
    GLK_FREE,           /* surface */
    GLK_LOCK,           /* waits for the chip; surface: 0, or a texture that is about to change */
    GLK_CONTEXT,        /* surface: the target; depth: 0, or the depth buffer; out: context */
    GLK_CONTEXT_FREE,   /* context */
    GLK_DRAW,           /* context, commands, bytes, vertices, count, stride, fvf */
    GLK_VBLANK,         /* waits until a vertical blank begins */
    GLK_SHOW,           /* surface, width, height: that much of it, to the window */
};
enum { GLK_TARGET, GLK_DEPTH, GLK_TEXTURE, GLK_CUBE };

typedef struct {
    DWORD op;
    DWORD version;      /* in: M6GL_CALLS */
    DWORD epoch;        /* out: another number: the surfaces and contexts are gone */
    HRESULT result;     /* DDERR_WASSTILLDRAWING: once more, DDERR_SURFACELOST: they are gone */
    DWORD surface, depth, context;      /* numbers from GLK_CREATE and GLK_CONTEXT */
    DWORD kind, width, height, levels, bpp, count;
    DWORD memory;       /* where the program sees the video memory */
    DWORD window;       /* HWND */
    DWORD commands, bytes, vertices, stride, fvf;
    DDPIXELFORMAT format;
    DWORD offset[M6GL_LEVELS], pitch[M6GL_LEVELS];      /* of the levels, or of a cube map's faces; of rows of blocks */
} M6GLCALL;

/* Before GLK_SHOW the driver has to know the window: ExtEscape(WNDOBJ_SETUP)
 * with this. The system lets it ask for the visible parts only there. */
#define M6GL_WINDOW     0x57364D41      /* "AM6W" */
#ifndef WNDOBJ_SETUP
#define WNDOBJ_SETUP    4354
#endif
typedef struct { DWORD magic, window; } M6GLWINDOW;

#endif
