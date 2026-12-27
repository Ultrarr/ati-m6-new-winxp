/* D3BENCH's DirectX 8 part: d3d8.h does not go with d3d.h in one file. */
#define COBJMACROS
#include <windows.h>
#include <d3d8.h>

#define W 640
#define H 480
#define NTEX 8
#define TEXSIZE 64
struct vtx { float x, y, z, rhw; DWORD c, s; float u, v; };
#define FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1)
struct vtx2 { struct vtx v; float u2, v2; };
#define FVF2 (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2)
#define NVERTS (17 * 17)
#define NINDICES (16 * 16 * 6)

static IDirect3D8 *d3d;
static IDirect3DDevice8 *dev;
static IDirect3DTexture8 *tex[NTEX];
static IDirect3DSurface8 *back;

HRESULT open8(HWND w)
{
    IDirect3D8 *(WINAPI *create)(UINT);
    D3DPRESENT_PARAMETERS pp;
    HMODULE m = LoadLibraryA("D3D8.DLL");
    HRESULT hr;
    create = m ? (void *)GetProcAddress(m, "Direct3DCreate8") : NULL;
    if (!create || !(d3d = create(D3D_SDK_VERSION)))
        return E_NOTIMPL;
    ZeroMemory(&pp, sizeof pp);
    pp.BackBufferWidth = W;
    pp.BackBufferHeight = H;
    pp.BackBufferFormat = D3DFMT_R5G6B5;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_FLIP;
    pp.hDeviceWindow = w;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    hr = IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    for (int i = 0; i < NTEX && SUCCEEDED(hr); i++)
        hr = IDirect3DDevice8_CreateTexture(dev, TEXSIZE, TEXSIZE, 1, 0, D3DFMT_R5G6B5, D3DPOOL_MANAGED, &tex[i]);
    return hr;
}

void close8(void)
{
    if (dev)
        IDirect3DDevice8_SetTexture(dev, 0, NULL);
    for (int i = 0; i < NTEX; i++)
        if (tex[i]) {
            IDirect3DTexture8_Release(tex[i]);
            tex[i] = NULL;
        }
    if (dev)
        IDirect3DDevice8_Release(dev);
    if (d3d)
        IDirect3D8_Release(d3d);
    dev = NULL;
    d3d = NULL;
}

HRESULT clear8(void) { return IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x204060, 1, 0); }
HRESULT begin8(void) { return IDirect3DDevice8_BeginScene(dev); }
HRESULT end8(void) { return IDirect3DDevice8_EndScene(dev); }
HRESULT show8(void) { return IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL); }
HRESULT texture8(int n) { return IDirect3DDevice8_SetTexture(dev, 0, n < 0 ? NULL : (IDirect3DBaseTexture8 *)tex[n]); }
HRESULT draw8(const struct vtx *v, DWORD n) { return IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, n, v, sizeof *v); }

HRESULT mesh8(const struct vtx2 *v, WORD *x)
{
    IDirect3DDevice8_SetVertexShader(dev, FVF2);
    return IDirect3DDevice8_DrawIndexedPrimitiveUP(dev, D3DPT_TRIANGLELIST, 0, NVERTS, NINDICES / 3, x, D3DFMT_INDEX16, v, sizeof *v);
}

HRESULT mode8(int z, int blend)
{
    static const DWORD fixed[][2] = {
        { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_LIGHTING, FALSE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
        { D3DRS_SRCBLEND, D3DBLEND_SRCALPHA }, { D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA },
    };
    static const DWORD stage[][2] = {
        { D3DTSS_COLOROP, D3DTOP_MODULATE }, { D3DTSS_COLORARG1, D3DTA_TEXTURE }, { D3DTSS_COLORARG2, D3DTA_DIFFUSE },
        { D3DTSS_ALPHAOP, D3DTOP_SELECTARG2 }, { D3DTSS_ALPHAARG2, D3DTA_DIFFUSE },
        { D3DTSS_MAGFILTER, D3DTEXF_LINEAR }, { D3DTSS_MINFILTER, D3DTEXF_LINEAR },
    };
    for (unsigned i = 0; i < sizeof fixed / sizeof *fixed; i++)
        IDirect3DDevice8_SetRenderState(dev, fixed[i][0], fixed[i][1]);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZENABLE, z);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZWRITEENABLE, z);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, blend);
    for (unsigned i = 0; i < sizeof stage / sizeof *stage; i++)
        IDirect3DDevice8_SetTextureStageState(dev, 0, stage[i][0], stage[i][1]);
    return IDirect3DDevice8_SetVertexShader(dev, FVF);
}

HRESULT lock8(int n, void **p, LONG *pitch)
{
    D3DLOCKED_RECT r;
    HRESULT hr;
    if (n >= 0)
        hr = IDirect3DTexture8_LockRect(tex[n], 0, &r, NULL, 0);
    else {
        hr = IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &back);
        if (SUCCEEDED(hr) && FAILED(hr = IDirect3DSurface8_LockRect(back, &r, NULL, D3DLOCK_READONLY)))
            IDirect3DSurface8_Release(back);
    }
    if (SUCCEEDED(hr)) {
        *p = r.pBits;
        *pitch = r.Pitch;
    }
    return hr;
}

HRESULT unlock8(int n)
{
    if (n >= 0)
        return IDirect3DTexture8_UnlockRect(tex[n], 0);
    HRESULT hr = IDirect3DSurface8_UnlockRect(back);
    IDirect3DSurface8_Release(back);
    return hr;
}
