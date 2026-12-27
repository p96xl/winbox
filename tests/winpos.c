/* Run inside a box: lists a window's children as Windows sees them, then logs each position change
   relative to the top-level window. usage: winpos.exe TITLE_PART SECONDS */
#include <windows.h>
#include <stdio.h>
#include <string.h>
static HWND top, kid[400]; static int n; static RECT last[400]; static const char *want;
static BOOL CALLBACK find(HWND h, LPARAM l) { char t[300]; if (IsWindowVisible(h) && !GetWindow(h, GW_OWNER) && GetWindowTextA(h, t, 300) && strstr(t, want)) { top = h; return FALSE; } return TRUE; }
static BOOL CALLBACK add(HWND h, LPARAM l) { if (n < 400 && IsWindowVisible(h)) kid[n++] = h; return TRUE; }
int main(int c, char **v)
{
    LARGE_INTEGER f, a, b; int i, moves = 0; want = v[1];
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    EnumWindows(find, 0); if (!top) { puts("not found"); return 1; }
    kid[n++] = top; EnumChildWindows(top, add, 0);
    for (i = 0; i < n; i++) {
        char cl[100], t[60] = ""; RECT r, m; GetClassNameA(kid[i], cl, 100); GetWindowRect(kid[i], &r); GetWindowRect(top, &m); last[i] = r;
        InternalGetWindowText(kid[i], (WCHAR *)t, 25);
        printf("%d hwnd %p parent %p %s '%ls' %ldx%ld at %ld,%ld style %08lx ex %08lx\n", i, kid[i], GetAncestor(kid[i], GA_PARENT), cl, (WCHAR *)t,
               r.right - r.left, r.bottom - r.top, r.left - m.left, r.top - m.top, GetWindowLongA(kid[i], GWL_STYLE), GetWindowLongA(kid[i], GWL_EXSTYLE));
    }
    puts("READY"); fflush(stdout); QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    do {
        RECT m, r; GetWindowRect(top, &m);
        for (i = 1; i < n; i++) {
            POINT p = {0, 0}; HWND par = GetAncestor(kid[i], GA_PARENT); GetWindowRect(kid[i], &r); MapWindowPoints(par, 0, &p, 1);
            r.left -= p.x; r.top -= p.y;      /* relative to the parent, both read a moment apart */
            if (!moves++) for (int k = 1; k < n; k++) last[k].left = last[k].top = -99999;
            if (r.left != last[i].left || r.top != last[i].top) {
                QueryPerformanceCounter(&b); printf("%.1f ms  #%d now %ld,%ld in parent (top at %ld)\n", (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart, i, r.left, r.top, m.left);
                last[i] = r;
            }
        }
        Sleep(2); QueryPerformanceCounter(&b);
    } while ((b.QuadPart - a.QuadPart) / f.QuadPart < atoi(v[2]));
    return 0;
}
