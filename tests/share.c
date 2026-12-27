/* Two Direct3D 11 devices share a texture through an NT handle, as browsers' and Qt's web panels do.
   Device 1 paints it, device 2 reads it. Appends one line per kind to W:\share.txt */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <stdio.h>
static ID3D11Device *d1, *d2; static ID3D11DeviceContext *c1, *c2;
static void try(FILE *f, const char *name, UINT misc, DXGI_FORMAT fmt, unsigned want) {
    D3D11_TEXTURE2D_DESC t = {64, 64, 1, 1, fmt, {1, 0}, 0, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, misc};
    ID3D11Texture2D *a = 0, *b = 0, *s = 0; ID3D11RenderTargetView *v; HANDLE h = 0; HRESULT r; IDXGIResource1 *res; IDXGIKeyedMutex *k1 = 0, *k2 = 0;
    if (FAILED(r = ID3D11Device_CreateTexture2D(d1, &t, 0, &a))) { fprintf(f, "%s: create %08lx\n", name, r); return; }
    ID3D11Texture2D_QueryInterface(a, &IID_IDXGIResource1, (void **)&res);
    if (FAILED(r = IDXGIResource1_CreateSharedHandle(res, 0, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, 0, &h))) { fprintf(f, "%s: share %08lx\n", name, r); return; }
    ID3D11Device1 *d; ID3D11Device_QueryInterface(d2, &IID_ID3D11Device1, (void **)&d);
    if (FAILED(r = ID3D11Device1_OpenSharedResource1(d, h, &IID_ID3D11Texture2D, (void **)&b))) { fprintf(f, "%s: OPEN FAILED %08lx\n", name, r); return; }
    ID3D11Texture2D_QueryInterface(a, &IID_IDXGIKeyedMutex, (void **)&k1); ID3D11Texture2D_QueryInterface(b, &IID_IDXGIKeyedMutex, (void **)&k2);
    if (k1) IDXGIKeyedMutex_AcquireSync(k1, 0, 1000);
    float col[4] = {1, 1, 1, 1}; ID3D11Device_CreateRenderTargetView(d1, (ID3D11Resource *)a, 0, &v);
    ID3D11DeviceContext_ClearRenderTargetView(c1, v, col); ID3D11DeviceContext_Flush(c1);
    if (k1) IDXGIKeyedMutex_ReleaseSync(k1, 1); else Sleep(100);
    HRESULT kr = k2 ? IDXGIKeyedMutex_AcquireSync(k2, 1, 1000) : 0;
    t.Usage = D3D11_USAGE_STAGING; t.BindFlags = 0; t.MiscFlags = 0; t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Device_CreateTexture2D(d2, &t, 0, &s); ID3D11DeviceContext_CopyResource(c2, (ID3D11Resource *)s, (ID3D11Resource *)b);
    D3D11_MAPPED_SUBRESOURCE m = {0}; ID3D11DeviceContext_Map(c2, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m);
    unsigned got = m.pData ? *(unsigned *)m.pData & want : 0;
    fprintf(f, "%s: %s (pixel %x, mutex %08lx)\n", name, got == want ? "ok" : "WRONG PICTURE", got, kr);
}
int main(void) {
    FILE *f = fopen("W:\\share.txt", "w");
    D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0, D3D11_SDK_VERSION, &d1, 0, &c1);
    D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0, D3D11_SDK_VERSION, &d2, 0, &c2);
    UINT nt = D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    try(f, "NT+keyed BGRA", nt | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, DXGI_FORMAT_B8G8R8A8_UNORM, 0xffffffff);
    try(f, "NT+keyed RGBA", nt | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, DXGI_FORMAT_R8G8B8A8_UNORM, 0xffffffff);
    try(f, "NT+keyed R8 (glyph mask)", nt | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, DXGI_FORMAT_R8_UNORM, 0xff);
    try(f, "NT+shared BGRA", nt | D3D11_RESOURCE_MISC_SHARED, DXGI_FORMAT_B8G8R8A8_UNORM, 0xffffffff);
    fclose(f); return 0;
}
