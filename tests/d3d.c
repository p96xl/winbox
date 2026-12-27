/* Draws off-screen with Direct3D 11 and reads the pixel back. Prints the graphics card. */
#define COBJMACROS
#include <initguid.h>
#include <d3d11.h>
#include <dxgi.h>
#include <stdio.h>
int main(void) {
    ID3D11Device *d; ID3D11DeviceContext *c; D3D_FEATURE_LEVEL fl;
    HRESULT h = D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0, D3D11_SDK_VERSION, &d, &fl, &c);
    FILE *f = fopen("W:\\d3d.txt", "w");
    if (FAILED(h)) { fprintf(f, "failed %08lx\n", h); return 1; }
    IDXGIDevice *xd; IDXGIAdapter *a; DXGI_ADAPTER_DESC ad;
    ID3D11Device_QueryInterface(d, &IID_IDXGIDevice, (void **)&xd);
    IDXGIDevice_GetAdapter(xd, &a); IDXGIAdapter_GetDesc(a, &ad);
    D3D11_TEXTURE2D_DESC t = {64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, 0, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *rt, *st; ID3D11RenderTargetView *v; D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Device_CreateTexture2D(d, &t, 0, &rt);
    t.Usage = D3D11_USAGE_STAGING; t.BindFlags = 0; t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Device_CreateTexture2D(d, &t, 0, &st);
    ID3D11Device_CreateRenderTargetView(d, (ID3D11Resource *)rt, 0, &v);
    float col[4] = {1, 0, 1, 1};
    ID3D11DeviceContext_ClearRenderTargetView(c, v, col);
    ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)st, (ID3D11Resource *)rt);
    ID3D11DeviceContext_Map(c, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &m);
    fprintf(f, "%ls level %x pixel %08x\n", ad.Description, fl, *(unsigned *)m.pData);
    fclose(f);
    return 0;
}
