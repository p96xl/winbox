/* Pulls itself to the front 0.4 s after losing the focus, as Fusion does. Also opens a dialog on request:
   front.exe 0..5   another way of doing it, see below
   front.exe dialog  shows a message box for 2 s; when it closes, the main window must be active again. */
#include <windows.h>
#include <string.h>
static HWND top; static int how;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    if (m == WM_ACTIVATE && !LOWORD(a)) SetTimer(w, 1, 400, 0);
    if (m == WM_TIMER && a == 1) { KillTimer(w, 1);
        if (how == 0) SetForegroundWindow(w);
        if (how == 1) SetActiveWindow(w);
        if (how == 2) BringWindowToTop(w);
        if (how == 3) SetFocus(w);
        if (how == 4) { SetForegroundWindow(GetDesktopWindow()); SetForegroundWindow(w); }
        if (how == 5) SetWindowPos(w, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE); }
    if (m == WM_TIMER && a == 2) { HWND d = FindWindowA(0, "front-dialog"); KillTimer(w, 2); if (d) PostMessageA(d, WM_CLOSE, 0, 0); }
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcA(w, m, a, b);
}
int main(int c, char **v)
{
    WNDCLASSA k = {0}; MSG m; k.lpfnWndProc = proc; k.lpszClassName = "front"; k.hbrBackground = GetStockObject(GRAY_BRUSH); RegisterClassA(&k);
    top = CreateWindowA("front", "front-main", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 900, 300, 500, 300, 0, 0, 0, 0);
    if (c > 1 && v[1][0] != 'd') how = v[1][0] - '0';
    else if (c > 1) { SetTimer(top, 2, 2500, 0); MessageBoxA(top, "hello", "front-dialog", MB_OK); }
    while (GetMessageA(&m, 0, 0, 0)) DispatchMessageA(&m);
    return 0;
}
