/* What ATIM6DD.DLL gives to the OpenGL driver ATIM6GL.DLL: the calls that it
 * makes for Direct3D's runtime, for use without it. Call them with the Win16
 * lock held.
 * SPDX-License-Identifier: MIT */
#ifndef M6GLHAL_H
#define M6GLHAL_H
#define M6GLHAL_VERSION 1
typedef struct {
    DWORD (WINAPI *ContextCreate)(LPD3DHAL_CONTEXTCREATEDATA d);
    DWORD (WINAPI *ContextDestroy)(LPD3DHAL_CONTEXTDESTROYDATA d);
    DWORD (WINAPI *DrawPrimitives2)(LPD3DHAL_DRAWPRIMITIVES2DATA d);
    DWORD (WINAPI *CreateSurfaceEx)(LPDDHAL_CREATESURFACEEXDATA d);
    void (WINAPI *Wait)(void);          /* until the chip has finished */
} M6GLHAL;
/* D3DTSS_COLOROP and D3DTSS_ALPHAOP of OpenGL, which has more than Direct3D's
 * operations: argument 1 is the whole of PP_TXCBLEND or PP_TXABLEND, and the
 * colour's argument 2 the constant colour, which each unit has its own of. */
#define OP_REGISTER             0x4C474F        /* "OGL"; ATIM6DD has 0x100 for itself */
/* Render states as DirectX 9 has them: a depth is moved by the first times
 * its slope, and by the second; floats. Triangles alone. */
#define SLOPE_SCALE_BIAS        175
#define DEPTH_BIAS              195
#define COLOR_WRITES            168     /* DirectX 8: red 1, green 2, blue 4, alpha 8 */
/* exported as OpenGLCalls; NULL: another version, or no mode is set */
typedef const M6GLHAL *(WINAPI *M6GLHAL_GET)(DWORD version);
#endif
