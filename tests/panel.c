/* A main window with an owned borderless panel that the program itself keeps in place, the way
   CAD programs, Photoshop-likes and Qt tool windows do. Optional arg: ms of work per move. */
#include <windows.h>
#include <stdlib.h>
static HWND top, pan; static int work;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_PAINT) { PAINTSTRUCT p; RECT r; HDC d = BeginPaint(w, &p); GetClientRect(w, &r);
        HBRUSH h = CreateSolidBrush(w == pan ? RGB(255,128,0) : RGB(40,60,90)); FillRect(d, &r, h); DeleteObject(h); EndPaint(w, &p); return 0; }
    if (m == WM_WINDOWPOSCHANGED && w == top && pan) { POINT p = {40, 40}; ClientToScreen(top, &p); if (work) Sleep(work);
        SetWindowPos(pan, 0, p.x, p.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE); }
    if (m == WM_DESTROY && w == top) PostQuitMessage(0);
    return DefWindowProcA(w, m, a, b);
}
int main(int n, char **v) {
    work = n > 1 ? atoi(v[1]) : 0;
    WNDCLASSA c = {0}; c.lpfnWndProc = proc; c.lpszClassName = "panel"; c.hCursor = LoadCursor(0, IDC_ARROW); RegisterClassA(&c);
    top = CreateWindowA("panel", "panel-main", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, 700, 450, 0, 0, 0, 0);
    POINT p = {40, 40}; ClientToScreen(top, &p);
    pan = CreateWindowExA(WS_EX_TOOLWINDOW, "panel", "panel-tool", WS_POPUP | WS_VISIBLE, p.x, p.y, 180, 250, top, 0, 0, 0);
    MSG m; while (GetMessageA(&m, 0, 0, 0)) { TranslateMessage(&m); DispatchMessageA(&m); }
    return 0;
}
