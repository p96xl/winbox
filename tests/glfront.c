/* Draws a highlight straight into the front buffer, as CAD programs may. args: top|child, single|double
   Every step: blue picture (swapped), then a red square into GL_FRONT + glFlush. The title says which step. */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>
static HWND top, view; static HDC dc; static int step, dbl = 1;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_TIMER) {
        RECT r; GetClientRect(view, &r); glViewport(0, 0, r.right, r.bottom); char t[32];
        if (++step > 6) { PostQuitMessage(0); return 0; }
        if (step % 2) { glDrawBuffer(dbl ? GL_BACK : GL_FRONT); glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT); if (dbl) SwapBuffers(dc); else glFlush(); }
        else { glDrawBuffer(GL_FRONT); glEnable(GL_SCISSOR_TEST); glScissor(100, 100, 100, 100); glClearColor(1, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glDisable(GL_SCISSOR_TEST); glFlush(); }
        sprintf(t, "%s-%d", step % 2 ? "plain" : "highlight", step); SetWindowTextA(top, t);
    }
    return DefWindowProcA(w, m, a, b);
}
int main(int n, char **v) {
    dbl = !(n > 2 && !strcmp(v[2], "single"));
    WNDCLASSA c = {0}; c.style = CS_OWNDC; c.lpfnWndProc = proc; c.lpszClassName = "t"; RegisterClassA(&c);
    top = view = CreateWindowA("t", "start", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, 100, 100, 500, 400, 0, 0, 0, 0);
    RECT r; GetClientRect(top, &r);
    if (n > 1 && !strcmp(v[1], "child")) view = CreateWindowA("t", "", WS_CHILD | WS_VISIBLE, 0, 0, r.right, r.bottom, top, 0, 0, 0);
    dc = GetDC(view); PIXELFORMATDESCRIPTOR p = {sizeof p, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | (dbl ? PFD_DOUBLEBUFFER : 0), PFD_TYPE_RGBA, 32};
    if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &p), &p) || !wglMakeCurrent(dc, wglCreateContext(dc))) return 2;
    SetTimer(top, 1, 700, 0);
    MSG m; while (GetMessageA(&m, 0, 0, 0)) DispatchMessageA(&m);
    return 0;
}
