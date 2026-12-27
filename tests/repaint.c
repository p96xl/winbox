/* Changes what it shows once per step without any mouse input, so a screenshot can tell
   whether each change really reached the screen. Whole window = one colour per step. */
#include <windows.h>
#include <stdio.h>
static int step = 0; static HWND top, pop, kid;
static const COLORREF col[] = {RGB(255,0,0), RGB(0,255,0), RGB(0,0,255), RGB(255,255,0), RGB(255,0,255), RGB(0,255,255), RGB(255,128,0), RGB(128,0,255)};
#define N 17
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_PAINT) {
        PAINTSTRUCT p; RECT r; HDC d = BeginPaint(w, &p); GetClientRect(w, &r);
        HBRUSH h = CreateSolidBrush(w == pop ? RGB(255,255,255) : w == kid ? col[(step + 4) % 8] : col[step % 8]);
        FillRect(d, &r, h); DeleteObject(h); EndPaint(w, &p); return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_TIMER) {
        if (++step >= N) { DestroyWindow(top); PostQuitMessage(0); return 0; }
        if (step % 4 == 1) pop = CreateWindowExA(WS_EX_TOOLWINDOW, "t", "", WS_POPUP | WS_VISIBLE, 200, 200, 150, 100, top, 0, 0, 0);
        if (step % 4 == 2) { DestroyWindow(pop); pop = 0; }
        if (step % 4 == 3) SetWindowPos(top, 0, 0, 0, step % 8 == 3 ? 560 : 500, step % 8 == 3 ? 440 : 400, SWP_NOMOVE | SWP_NOZORDER);
        InvalidateRect(top, 0, 0); InvalidateRect(kid, 0, 0);
        char t[32]; sprintf(t, "repaint-%d", step); SetWindowTextA(top, t);
    }
    return DefWindowProcA(w, m, a, b);
}
int main(void) {
    WNDCLASSA c = {0}; c.lpfnWndProc = proc; c.lpszClassName = "t"; c.hCursor = LoadCursor(0, IDC_ARROW); RegisterClassA(&c);
    top = CreateWindowA("t", "repaint-0", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, 100, 100, 500, 400, 0, 0, 0, 0);
    kid = CreateWindowA("t", "", WS_CHILD | WS_VISIBLE, 20, 20, 100, 80, top, 0, 0, 0);
    SetTimer(top, 1, 450, 0);
    MSG m; while (GetMessageA(&m, 0, 0, 0)) DispatchMessageA(&m);
    return 0;
}
