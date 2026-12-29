/* ATIM6OGL.DLL, the same on Windows XP: all comes from the display driver, by
 * ExtEscape (m6glesc.h, xp/gl.c). The video memory is in the program's address
 * space, so that textures are written directly.
 * SPDX-License-Identifier: MIT */
#include "dev.h"
#include <winioctl.h>
#include "../m6glesc.h"

struct SURF {
    DWORD number;                       /* 0: a level below the first, or another side */
    BYTE *at;
    int pitch;                          /* also of compressed ones: from one row of blocks to the next */
};
static HDC display;
static DWORD epoch;                     /* of the surfaces that there are */
static BOOL lost;
static BYTE *memory;

static HRESULT call(M6GLCALL *t, DWORD op)
{
    for (int i = 0; i < 2; i++) {       /* a DC of an old mode may not reach the driver */
        t->op = op;
        t->version = M6GL_CALLS;
        t->result = DD_OK;
        if (!display)
            display = CreateDCA("DISPLAY", NULL, NULL, NULL);
        if (display && ExtEscape(display, M6GL_ESCAPE, sizeof *t, (LPCSTR)t, sizeof *t, (LPSTR)t) > 0) {
            if (t->epoch != epoch)
                lost = TRUE;
            return t->result;
        }
        if (display)
            DeleteDC(display);
        display = NULL;
    }
    lost = TRUE;
    return DDERR_SURFACELOST;
}

BOOL dev_start(void)
{
    M6GLCALL t = { 0 };
    if (memory)
        return TRUE;
    if (FAILED(call(&t, GLK_START)))
        return FALSE;
    memory = (BYTE *)t.memory;
    dev_restore();
    return memory != NULL;
}
void dev_end(void)
{
    if (display)
        DeleteDC(display);
    display = NULL;
    memory = NULL;
}

BOOL dev_lost(void) { return lost; }
void dev_restore(void)
{
    M6GLCALL t = { 0 };
    if (SUCCEEDED(call(&t, GLK_START))) {
        epoch = t.epoch;
        lost = FALSE;
    }
}

/* ---------------------------------------------------------- surfaces */

static int create(SURF **to, M6GLCALL *t, int count)
{
    SURF *s = get((DWORD)count * sizeof *s);
    HRESULT hr;
    if (!s)
        return -1;
    hr = lost ? DDERR_SURFACELOST : call(t, GLK_CREATE);
    if (FAILED(hr) || lost) {
        drop(s);
        return hr == DDERR_OUTOFVIDEOMEMORY ? -1 : 0;
    }
    s->number = t->surface;
    for (int i = 0; i < count; i++) {
        s[i].at = memory + t->offset[i];
        s[i].pitch = (int)t->pitch[i];
        to[i] = &s[i];
    }
    return count;
}

int dev_texture(SURF **to, int format, int w, int h, int levels, BOOL cube)
{
    M6GLCALL t = { .kind = cube ? GLK_CUBE : GLK_TEXTURE, .width = (DWORD)w, .height = (DWORD)h, .levels = (DWORD)levels };
    describe_format(&t.format, format);
    return create(to, &t, cube ? 6 : levels);
}

SURF *dev_plain(int w, int h, int zbits)
{
    M6GLCALL t = { .kind = zbits ? GLK_DEPTH : GLK_TARGET, .width = (DWORD)w, .height = (DWORD)h, .levels = 1 };
    SURF *s;
    if (zbits) {
        t.format.dwSize = sizeof t.format;
        t.format.dwFlags = DDPF_ZBUFFER | (zbits == 24 ? DDPF_STENCILBUFFER : 0);
        t.format.dwZBufferBitDepth = zbits == 24 ? 32 : 16;
        t.format.dwZBitMask = zbits == 24 ? 0xFFFFFF : 0xFFFF;
        if (zbits == 24) {
            t.format.dwStencilBitDepth = 8;
            t.format.dwStencilBitMask = 0xFF000000;
        }
    }
    return create(&s, &t, 1) > 0 ? s : NULL;
}

DWORD dev_handle(SURF *s) { return s->number; }

void dev_free(SURF *s)
{
    M6GLCALL t = { .surface = s->number };
    if (!s->number)
        return;
    call(&t, GLK_FREE);
    drop(s);
}

BYTE *dev_lock(SURF *s, int *pitch, BOOL texture, DWORD block_row)
{
    M6GLCALL t = { .surface = texture };
    if (FAILED(call(&t, GLK_LOCK)) || lost)
        return NULL;
    *pitch = s->pitch;
    return s->at;
}
void dev_unlock(SURF *s) { }

/* ----------------------------------------------------------- drawing */

DWORD dev_context(SURF *back, SURF *z)
{
    M6GLCALL t = { .surface = back->number, .depth = z ? z->number : 0 };
    return SUCCEEDED(call(&t, GLK_CONTEXT)) && !lost ? t.context : 0;
}
void dev_context_free(DWORD context)
{
    M6GLCALL t = { .context = context };
    call(&t, GLK_CONTEXT_FREE);
}

HRESULT dev_draw(DWORD context, DWORD fvf, const BYTE *commands, DWORD bytes, const BYTE *vertices, DWORD stride)
{
    M6GLCALL t = { .context = context, .fvf = fvf, .commands = (DWORD)commands, .bytes = bytes,
                   .vertices = (DWORD)vertices, .count = VB_SIZE, .stride = stride };
    HRESULT hr = call(&t, GLK_DRAW);
    return lost ? DDERR_SURFACELOST : hr;
}

void dev_wait(void)
{
    M6GLCALL t = { 0 };
    call(&t, GLK_LOCK);
}
void dev_vblank(void)
{
    M6GLCALL t = { 0 };
    call(&t, GLK_VBLANK);
}

HRESULT dev_show(WIN *w)
{
    M6GLCALL t = { .surface = w->back->number, .window = (DWORD)w->wnd, .width = (DWORD)w->w, .height = (DWORD)w->h };
    HRESULT hr;

    while ((hr = call(&t, GLK_SHOW)) == DDERR_WASSTILLDRAWING && !lost)
        ;
    if (hr == DDERR_INVALIDPARAMS) {    /* the driver does not know the window yet */
        M6GLWINDOW n = { M6GL_WINDOW, (DWORD)w->wnd };
        HDC dc = GetDC(w->wnd);
        if (ExtEscape(dc, WNDOBJ_SETUP, sizeof n, (LPCSTR)&n, 0, NULL) > 0)
            while ((hr = call(&t, GLK_SHOW)) == DDERR_WASSTILLDRAWING && !lost)
                ;
        else
            lacks("this window: the system does not give its visible parts");
        ReleaseDC(w->wnd, dc);
    }
    return lost ? DDERR_SURFACELOST : hr;
}
