/* Like repaint.c, but draws with Direct3D 11 and presents exactly ONE frame per change,
   the way CAD programs and browsers do. args: flip|blt  top|child */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <stdio.h>
#include <string.h>
static const float col[8][4] = {{1,0,0,1},{0,1,0,1},{0,0,1,1},{1,1,0,1},{1,0,1,1},{0,1,1,1},{1,128/255.f,0,1},{128/255.f,0,1,1}};
static int step, flip; static HWND top, view; static ID3D11Device *dev; static ID3D11DeviceContext *ctx; static IDXGISwapChain1 *sc;
static void draw(void) {
    ID3D11Texture2D *t; ID3D11RenderTargetView *v;
    IDXGISwapChain1_GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&t);
    ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)t, 0, &v);
    ID3D11DeviceContext_ClearRenderTargetView(ctx, v, col[step % 8]);
    ID3D11RenderTargetView_Release(v); ID3D11Texture2D_Release(t);
    IDXGISwapChain1_Present(sc, 1, 0);
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_TIMER) {
        if (++step >= 17) { PostQuitMessage(0); return 0; }
        if (step % 4 == 3) {
            int big = step % 8 == 3; RECT r;
            SetWindowPos(top, 0, 0, 0, big ? 560 : 500, big ? 440 : 400, SWP_NOMOVE | SWP_NOZORDER);
            GetClientRect(top, &r);
            if (view != top) SetWindowPos(view, 0, 0, 0, r.right, r.bottom, SWP_NOZORDER);
            ID3D11DeviceContext_ClearState(ctx);
            IDXGISwapChain1_ResizeBuffers(sc, 0, r.right, r.bottom, DXGI_FORMAT_UNKNOWN, 0);
        }
        draw();
        char t[32]; sprintf(t, "repaint-%d", step); SetWindowTextA(top, t);
    }
    return DefWindowProcA(w, m, a, b);
}
int main(int n, char **v) {
    int child = n > 2 && !strcmp(v[2], "child"); flip = n > 1 && !strcmp(v[1], "flip");
    WNDCLASSA c = {0}; c.lpfnWndProc = proc; c.lpszClassName = "t"; RegisterClassA(&c);
    top = view = CreateWindowA("t", "repaint-0", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, 100, 100, 500, 400, 0, 0, 0, 0);
    RECT r; GetClientRect(top, &r);
    if (child) view = CreateWindowA("t", "", WS_CHILD | WS_VISIBLE, 0, 0, r.right, r.bottom, top, 0, 0, 0);
    if (FAILED(D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0, D3D11_SDK_VERSION, &dev, 0, &ctx))) return 2;
    IDXGIFactory2 *f; if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory2, (void **)&f))) return 3;
    DXGI_SWAP_CHAIN_DESC1 d = {r.right, r.bottom, DXGI_FORMAT_B8G8R8A8_UNORM, 0, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, flip ? 2 : 1, 0,
        flip ? DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL : DXGI_SWAP_EFFECT_DISCARD, 0, 0};
    if (FAILED(IDXGIFactory2_CreateSwapChainForHwnd(f, (IUnknown *)dev, view, &d, 0, 0, &sc))) return 4;
    draw(); SetTimer(top, 1, 450, 0);
    MSG m; while (GetMessageA(&m, 0, 0, 0)) DispatchMessageA(&m);
    return 0;
}
