/* ATIM6GL.DLL: what OPENGL32.DLL calls. It finds the driver by the display
 * driver's answer to an escape (drv/control.c) and gets one table of all
 * functions for each context.
 * SPDX-License-Identifier: MIT */
#include "gl.h"

GC *gc, *contexts;
HINSTANCE self;

/* ----------------------------------------------------------- helpers */

void *get(DWORD bytes) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes); }
void *regrow(void *p, DWORD bytes) { return p ? HeapReAlloc(GetProcessHeap(), 0, p, bytes) : HeapAlloc(GetProcessHeap(), 0, bytes); }
void drop(void *p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

void *memcpy(void *to, const void *from, size_t n)
{
    void *d = to;
    size_t w = n >> 2;
    n &= 3;
    __asm__ volatile("cld; rep movsl; movl %3, %%ecx; rep movsb" : "+D"(d), "+S"(from), "+c"(w) : "r"(n) : "memory", "cc");
    return to;
}
void *memset(void *to, int c, size_t n)
{
    void *d = to;
    size_t w = n >> 2;
    n &= 3;
    __asm__ volatile("cld; rep stosl; movl %2, %%ecx; rep stosb" : "+D"(d), "+c"(w) : "r"(n), "a"((c & 255) * 0x1010101) : "memory", "cc");
    return to;
}
void *memmove(void *to, const void *from, size_t n)
{
    if ((BYTE *)to <= (const BYTE *)from || (BYTE *)to >= (const BYTE *)from + n)
        return memcpy(to, from, n);
    while (n--)
        ((BYTE *)to)[n] = ((const BYTE *)from)[n];
    return to;
}

void error(GLenum e)
{
    if (!gc->error)
        gc->error = e;
}
void lacks(const char *what)
{
    static const char *said[32];
    char s[160];
    for (int i = 0; i < COUNT(said); i++) {
        if (said[i] == what)
            return;
        if (!said[i]) {
            said[i] = what;
            wsprintfA(s, "ATIM6GL: the chip lacks %s\r\n", what);
            OutputDebugStringA(s);
            return;
        }
    }
}

/* ----------------------------------------------------- pixel formats */

static const PIXELFORMATDESCRIPTOR common = {
    .nSize = sizeof common, .nVersion = 1, .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL,
    .iPixelType = PFD_TYPE_RGBA, .iLayerType = PFD_MAIN_PLANE };
/* With and without a second buffer, each with three kinds of depths: first
 * what goes with the pixels' size, for programs that take what comes. */
#define FORMATS 6

static int formats(void) { int b = chip_bpp(); return b == 16 || b == 32 ? FORMATS : 0; }

int WINAPI DrvDescribePixelFormat(HDC dc, int n, UINT size, PIXELFORMATDESCRIPTOR *p)
{
    int all = formats(), kind = (n - 1) / 2;
    BOOL deep = chip_bpp() == 32;
    PIXELFORMATDESCRIPTOR d = common;
    if (!p || !all)
        return all;
    if (n < 1 || n > all || size < sizeof d)
        return 0;
    if (n & 1)
        d.dwFlags |= PFD_DOUBLEBUFFER | PFD_SWAP_COPY;
    d.cDepthBits = kind == 2 ? 0 : (kind == 0) == deep ? 24 : 16;
    d.cStencilBits = d.cDepthBits == 24 ? 8 : 0;
    d.cColorBits = deep ? 32 : 16;
    d.cRedBits = d.cBlueBits = deep ? 8 : 5;
    d.cGreenBits = deep ? 8 : 6;
    d.cRedShift = deep ? 16 : 11;
    d.cGreenShift = deep ? 8 : 5;
    CopyMemory(p, &d, sizeof d);
    return all;
}
BOOL WINAPI DrvSetPixelFormat(HDC dc, int n)
{
    HWND w = WindowFromDC(dc);
    return n >= 1 && n <= formats() && w;
}

/* ---------------------------------------------------------- contexts */

static struct { int n; PROC f[CALLS]; } exec_copy, save_copy;
static void (WINAPI *set_table)(const void *table);

void switch_table(BOOL compile)
{
    now_table = compile ? save_table : exec_table;
    if (set_table)
        set_table(compile ? &save_copy : &exec_copy);
}

static void free_context(GC *c)
{
    for (GC **p = &contexts; *p; p = &(*p)->link)
        if (*p == c) {
            *p = c->link;
            break;
        }
    if (c->lists && !--c->lists->refs) {
        free_lists(c->lists);
        free_textures(c->lists);
        drop(c->lists);
    }
    for (int i = 0; i < TEX_KINDS; i++)
        if (c->none[i])
            unref_tex(c->none[i]);
    free_maps(c);
    drop(c->stack);
    drop(c);
}

GC *WINAPI DrvCreateLayerContext(HDC dc, int layer)
{
    GC *c;
    if (layer || !formats() || !chip_start() || !(c = get(sizeof *c)))
        return NULL;
    c->link = contexts;
    contexts = c;
    c->lists = get(sizeof *c->lists);
    if (c->lists)
        c->lists->refs = 1;
    for (int i = 0; i < TEX_KINDS; i++) {
        if (!(c->none[i] = new_tex(0))) {
            free_context(c);
            return NULL;
        }
        c->none[i]->target = i;
    }
    if (!c->lists || !new_state(c)) {
        free_context(c);
        return NULL;
    }
    return c;
}
GC *WINAPI DrvCreateContext(HDC dc) { return DrvCreateLayerContext(dc, 0); }

BOOL WINAPI DrvReleaseContext(GC *c)
{
    if (gc && gc == c) {
        chip_flush();
        gc = NULL;
    }
    return TRUE;
}
BOOL WINAPI DrvDeleteContext(GC *c)
{
    if (!c)
        return FALSE;
    DrvReleaseContext(c);
    free_context(c);
    return TRUE;
}

const void *WINAPI DrvSetContext(HDC dc, GC *c, void (WINAPI *set)(const void *))
{
    HWND w = WindowFromDC(dc);
    WIN *win;
    if (!c || !w || !chip_start())
        return NULL;
    if (gc)
        chip_flush();
    if (!exec_copy.n) {
        CopyMemory(exec_copy.f, exec_table, sizeof exec_copy.f);
        CopyMemory(save_copy.f, save_table, sizeof save_copy.f);
        exec_copy.n = save_copy.n = CALLS;
    }
    gc = c;
    vertex_init();
    if (!(win = chip_window(w))) {
        gc = NULL;
        return NULL;
    }
    if (!c->dc) {                       /* the first time */
        c->s.view.w = c->s.scissor.w = win->w;
        c->s.view.h = c->s.scissor.h = win->h;
    }
    c->dc = dc;
    c->win = win;
    c->dirty = D_ALL;
    set_table = set;
    now_table = c->list ? save_table : exec_table;
    return c->list ? &save_copy : &exec_copy;
}

BOOL WINAPI DrvCopyContext(GC *from, GC *to, UINT mask)
{
    GC *had = gc;
    if (!from || !to || from == to || to == gc)
        return FALSE;
    gc = from;
    current_out();
    gc = to;
    current_out();
    copy_groups(&to->s, &from->s, mask);
    if (mask & GL_CURRENT_BIT)
        current_in();
    for (int u = 0; u < UNITS; u++)     /* textures 0 belong to a context */
        for (int k = 0; k < TEX_KINDS; k++)
            if (to->lists != from->lists || !to->s.tex.unit[u].bound[k]->name)
                to->s.tex.unit[u].bound[k] = to->none[k];
    to->dirty = D_ALL;
    gc = had;
    return TRUE;
}
BOOL WINAPI DrvShareLists(GC *a, GC *b)
{
    if (!a || !b)
        return FALSE;
    if (a->lists == b->lists)
        return TRUE;
    for (int i = 0; i < 256; i++)
        if (b->lists->tex[i] || b->lists->list[i])
            return FALSE;
    if (!--b->lists->refs)
        drop(b->lists);
    b->lists = a->lists;
    a->lists->refs++;
    return TRUE;
}

BOOL WINAPI DrvSwapBuffers(HDC dc)
{
    HWND w = WindowFromDC(dc);
    WIN *win;
    if (!w || !chip_start() || !(win = chip_window(w)))
        return FALSE;
    return chip_swap(win);
}
BOOL WINAPI DrvSwapLayerBuffers(HDC dc, UINT planes) { return planes & WGL_SWAP_MAIN_PLANE ? DrvSwapBuffers(dc) : TRUE; }

/* there are no layers and no palettes */
BOOL WINAPI DrvDescribeLayerPlane(HDC dc, int f, int plane, UINT size, void *p) { return FALSE; }
int WINAPI DrvSetLayerPaletteEntries(HDC dc, int plane, int from, int n, const COLORREF *c) { return 0; }
int WINAPI DrvGetLayerPaletteEntries(HDC dc, int plane, int from, int n, COLORREF *c) { return 0; }
BOOL WINAPI DrvRealizeLayerPalette(HDC dc, int plane, BOOL realize) { return FALSE; }
BOOL WINAPI DrvValidateVersion(DWORD version) { return TRUE; }

/* -------------------------------------------------------- extensions */

static BOOL WINAPI SwapIntervalEXT(int n)
{
    if (n < 0 || !gc || !gc->win)
        return FALSE;
    gc->win->interval = n;
    return TRUE;
}
static int WINAPI GetSwapIntervalEXT(void) { return gc && gc->win ? gc->win->interval : 0; }
static const char *WINAPI GetExtensionsStringEXT(void) { return "WGL_EXT_extensions_string WGL_EXT_swap_control"; }

PROC WINAPI DrvGetProcAddress(LPCSTR name)
{
    if (!lstrcmpA(name, "wglSwapIntervalEXT"))
        return (PROC)SwapIntervalEXT;
    if (!lstrcmpA(name, "wglGetSwapIntervalEXT"))
        return (PROC)GetSwapIntervalEXT;
    if (!lstrcmpA(name, "wglGetExtensionsStringEXT"))
        return (PROC)GetExtensionsStringEXT;
    return extension(name);
}

static const GLubyte *extensions(void)
{
    /* Not GL_SGIS_multitexture: with it Half-Life leaves out the doubling of
     * its light maps. Not GL_EXT_point_parameters: with it Quake II draws its
     * sparks as squares. The functions of both are there. */
    static const struct { BYTE needs; const char *names; } part[] = {
        { 0, "GL_ARB_multitexture GL_ARB_texture_border_clamp GL_ARB_texture_env_add GL_ARB_texture_env_combine "
             "GL_ARB_texture_env_crossbar GL_ARB_texture_env_dot3 GL_ARB_texture_mirrored_repeat " },
        { CAN_CUBE, "GL_ARB_texture_cube_map GL_EXT_texture_cube_map " },
        { CAN_DXT, "GL_ARB_texture_compression GL_EXT_texture_compression_s3tc " },
        { 0, "GL_ATI_texture_env_combine3 " },
        { 0, "GL_EXT_abgr GL_EXT_bgra GL_EXT_compiled_vertex_array GL_EXT_copy_texture GL_EXT_draw_range_elements "
             "GL_EXT_packed_pixels GL_EXT_paletted_texture GL_EXT_rescale_normal "
             "GL_EXT_separate_specular_color GL_EXT_shared_texture_palette GL_EXT_stencil_wrap GL_EXT_subtexture GL_EXT_texture "
             "GL_EXT_texture_edge_clamp GL_EXT_texture_env_add GL_EXT_texture_env_combine GL_EXT_texture_env_dot3 "
             "GL_EXT_texture_filter_anisotropic GL_EXT_texture_lod_bias GL_EXT_texture_object GL_EXT_vertex_array "
             "GL_NV_blend_square GL_NV_texgen_reflection GL_SGIS_texture_edge_clamp GL_WIN_swap_hint "
             "WGL_EXT_swap_control " } };
    static char all[1500];
    if (!all[0])
        for (int i = 0; i < COUNT(part); i++)
            if ((chip.can & part[i].needs) == part[i].needs)
                lstrcatA(all, part[i].names);
    return (const GLubyte *)all;
}

API(const GLubyte *, GetString)(GLenum name)
{
    OUT_OF_PRIM(NULL);
    switch (name) {
    case GL_VENDOR: return (const GLubyte *)"ati-m6-new-winxp";
    case GL_RENDERER: return (const GLubyte *)"ATIM6GL Mobility Radeon M6";
    case GL_VERSION: return (const GLubyte *)"1.1.0";
    case GL_EXTENSIONS:
        return extensions();
    }
    error(GL_INVALID_ENUM);
    return NULL;
}

/* ------------------------------------------------- glFlush, glFinish */

/* Drawing to the front buffer goes to the back one, and here to the window. */
static void to_front(void)
{
    PIXELFORMATDESCRIPTOR d;
    int n;
    if (!gc->win)
        return;
    if (gc->s.buf.draw != GL_FRONT && gc->s.buf.draw != GL_FRONT_LEFT && gc->s.buf.draw != GL_FRONT_AND_BACK) {
        n = GetPixelFormat(gc->dc);
        if (!n || !DrvDescribePixelFormat(gc->dc, n, sizeof d, &d) || d.dwFlags & PFD_DOUBLEBUFFER)
            return;
    }
    n = gc->win->interval;
    gc->win->interval = 0;
    chip_swap(gc->win);
    gc->win->interval = n;
}
API(void, Flush)(void)
{
    OUT_OF_PRIM();
    chip_flush();
    to_front();
}
API(void, Finish)(void)
{
    static DWORD from, to;
    DWORD caller = (DWORD)__builtin_return_address(0);
    OUT_OF_PRIM();
    chip_flush();
    if (!from) {
        const BYTE *m = (const BYTE *)GetModuleHandleA("OPENGL32.DLL");
        from = to = 1;
        if (m) {
            from = (DWORD)m;
            to = from + ((const IMAGE_NT_HEADERS *)(m + ((const IMAGE_DOS_HEADER *)m)->e_lfanew))->OptionalHeader.SizeOfImage;
        }
    }
    /* OPENGL32's own call before SwapBuffers: the copy waits by itself */
    if (caller >= from && caller < to)
        return;
    to_front();
    chip_wait();
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID gone)
{
    if (why == DLL_PROCESS_ATTACH) {
        self = h;
        DisableThreadLibraryCalls(h);
    } else if (why == DLL_PROCESS_DETACH && !gone)
        chip_end();
    return TRUE;
}
