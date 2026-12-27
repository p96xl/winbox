/* nest: like d3d, plus a second 3D window stacked on the lower part of the child (as in Fusion);
   nestgdi: the child itself is drawn with GDI under that 3D window.
   Does a child window's picture stay in place while the main window is dragged?
   Red main window; blue child at x=20 with a white bar at child x=100, redrawn all the time.
   usage: inner.exe gdi|own|d3d|nest|nestgdi [ms of work per redraw]     measured by inner_shift.py */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <string.h>
#include <stdlib.h>
#define W 700
#define H 300
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{ if (m == WM_DESTROY) PostQuitMessage(0); if (m == WM_ERASEBKGND && GetParent(h)) return 1; return DefWindowProcA(h, m, w, l); }
int main(int c, char **v)
{
    int nest = !strncmp(v[1], "nest", 4), d3d = !strcmp(v[1], "d3d") || !strcmp(v[1], "nest"), own = !strcmp(v[1], "own"), work = c > 2 ? atoi(v[2]) : 0; DWORD end = GetTickCount() + 14000;
    WNDCLASSA a = {0}, b = {0}; HWND top, kid; HDC dc = 0; MSG m; RECT all = {0, 0, W, H}, bar = {100, 0, 110, H};
    ID3D11Device *dev = 0; ID3D11DeviceContext *cx = 0; ID3D11DeviceContext1 *cx1 = 0; IDXGISwapChain *sc = 0, *sc2 = 0; HWND sub = 0;
    a.lpfnWndProc = b.lpfnWndProc = proc; a.lpszClassName = "top"; b.lpszClassName = "kid"; a.hbrBackground = CreateSolidBrush(RGB(255, 0, 0));
    if (own) b.style = CS_OWNDC;
    RegisterClassA(&a); RegisterClassA(&b);
    top = CreateWindowA("top", "inner-main", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE, 200, 200, W + 60, H + 80, 0, 0, 0, 0);
    kid = CreateWindowA("kid", "", WS_CHILD | WS_VISIBLE, 20, 20, W, H, top, 0, 0, 0);
    if (own) dc = GetDC(kid);
    if (nest) sub = CreateWindowA("kid", "", WS_CHILD | WS_VISIBLE, 0, 200, W, 100, kid, 0, 0, 0);
    if (d3d || nest) {
        DXGI_SWAP_CHAIN_DESC d = {{W, H, {0, 0}, DXGI_FORMAT_B8G8R8A8_UNORM}, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, d3d ? kid : top, TRUE, DXGI_SWAP_EFFECT_FLIP_DISCARD, 0};
        if (FAILED(D3D11CreateDeviceAndSwapChain(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0, D3D11_SDK_VERSION, &d, &sc, &dev, 0, &cx))) return 5;
        ID3D11DeviceContext_QueryInterface(cx, &IID_ID3D11DeviceContext1, (void **)&cx1);
    }
    if (nest) {
        IDXGIDevice *xd; IDXGIAdapter *ad; IDXGIFactory *fa;
        DXGI_SWAP_CHAIN_DESC d = {{W, 100, {0, 0}, DXGI_FORMAT_B8G8R8A8_UNORM}, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, sub, TRUE, DXGI_SWAP_EFFECT_FLIP_DISCARD, 0};
        ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&xd); IDXGIDevice_GetAdapter(xd, &ad);
        IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory, (void **)&fa);
        if (FAILED(IDXGIFactory_CreateSwapChain(fa, (IUnknown *)dev, &d, &sc2))) return 6;
    }
    while (GetTickCount() < end) {
        while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) return 0; DispatchMessageA(&m); }
        if (work) Sleep(work);
        if (nest) {
            const FLOAT green[4] = {0, 1, 0, 1}; ID3D11Texture2D *t; ID3D11RenderTargetView *r;
            IDXGISwapChain_GetBuffer(sc2, 0, &IID_ID3D11Texture2D, (void **)&t); ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)t, 0, &r);
            ID3D11DeviceContext_ClearRenderTargetView(cx, r, green); IDXGISwapChain_Present(sc2, 0, 0); ID3D11RenderTargetView_Release(r); ID3D11Texture2D_Release(t);
        }
        if (d3d) {
            const FLOAT blue[4] = {0, 0, 1, 1}, white[4] = {1, 1, 1, 1}; ID3D11Texture2D *t; ID3D11RenderTargetView *r;
            IDXGISwapChain_GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&t); ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)t, 0, &r);
            ID3D11DeviceContext_ClearRenderTargetView(cx, r, blue); ID3D11DeviceContext1_ClearView(cx1, (ID3D11View *)r, white, &bar, 1);
            IDXGISwapChain_Present(sc, 0, 0); ID3D11RenderTargetView_Release(r); ID3D11Texture2D_Release(t); Sleep(4);
        } else {
            HDC h = own ? dc : GetDC(kid); HBRUSH bl = CreateSolidBrush(RGB(0, 0, 255)); RECT l = {0, 0, 100, H}, r = {110, 0, W, H};
            FillRect(h, &l, bl); FillRect(h, &r, bl); FillRect(h, &bar, GetStockObject(WHITE_BRUSH)); GdiFlush(); DeleteObject(bl);
            if (!own) ReleaseDC(kid, h); Sleep(4);
        }
    }
    return 0;
}
