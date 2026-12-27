/* A window that notes, in W:\moves.txt, how many moves it is told about and where it thinks it is.
   usage: moves.exe SECONDS [self]     self: it also moves itself, 60 steps, and times them */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
static int n; static HWND top;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) { if (m == WM_MOVE) n++; return DefWindowProcA(w, m, a, b); }
static void pump(int ms) { MSG m; DWORD e = GetTickCount() + ms; do { while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageA(&m); MsgWaitForMultipleObjects(0, 0, 0, 20, QS_ALLINPUT); } while ((int)(e - GetTickCount()) > 0); }
int main(int c, char **v)
{
    WNDCLASSA k = {0}; FILE *f = fopen("W:\\moves.txt", "w"); int i, last = -1; POINT p;
    k.lpfnWndProc = proc; k.lpszClassName = "moves"; k.hbrBackground = GetStockObject(GRAY_BRUSH); RegisterClassA(&k);
    top = CreateWindowA("moves", "moves-main", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, 500, 300, 0, 0, 0, 0); pump(1500);
    if (c > 2) for (i = 0; i <= 60; i++) { SetWindowPos(top, 0, 200 + 5 * i, 200, 0, 0, SWP_NOSIZE | SWP_NOZORDER); pump(10); }
    for (i = 0; i < atoi(v[1]) * 10; i++) { pump(100); p.x = p.y = 0; ClientToScreen(top, &p); if (n != last) { fprintf(f, "%d moves, at %ld,%ld\n", n, p.x, p.y); fflush(f); last = n; } }
    return 0;
}
