/* A floating layered panel that is empty at first and gets its picture 6 seconds later, as Fusion's browser panel does. */
#include <windows.h>
static HWND top, pan;
static void fill(int on) {
    HDC s = GetDC(0), m = CreateCompatibleDC(s); BITMAPINFO b = {{sizeof b.bmiHeader, 300, -500, 1, 32}}; DWORD *p; HBITMAP h = CreateDIBSection(m, &b, 0, (void **)&p, 0, 0);
    SelectObject(m, h); for (int i = 0; i < 300 * 500; i++) p[i] = on && i / 300 % 24 < 20 && i % 300 < 200 ? 0xff3b4453 : 0;
    POINT o = {0, 0}, at = {130, 160}; SIZE z = {300, 500}; BLENDFUNCTION f = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(pan, s, &at, &z, m, &o, 0, &f, ULW_ALPHA); DeleteDC(m); DeleteObject(h); ReleaseDC(0, s);
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) { if (m == WM_TIMER) { KillTimer(w, 1); fill(1); SetWindowTextA(top, "layered filled"); } if (m == WM_DESTROY && w == top) PostQuitMessage(0); return DefWindowProcA(w, m, a, b); }
int main(void) {
    WNDCLASSA c = {0}; c.lpfnWndProc = proc; c.lpszClassName = "t"; c.hbrBackground = (HBRUSH)6; RegisterClassA(&c);
    top = CreateWindowA("t", "layered empty", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 800, 650, 0, 0, 0, 0);
    pan = CreateWindowExA(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, "t", "panel", WS_POPUP, 130, 160, 300, 500, top, 0, 0, 0);
    fill(0); ShowWindow(pan, SW_SHOWNOACTIVATE); SetTimer(top, 1, 6000, 0);
    MSG m; while (GetMessageA(&m, 0, 0, 0)) DispatchMessageA(&m); return 0;
}
