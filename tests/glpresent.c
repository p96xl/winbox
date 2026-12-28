/* present.c's twin for OpenGL: exactly ONE frame per change. args: swap interval (0|1), top|child
   build: x86_64-w64-mingw32-gcc glpresent.c -lopengl32 -lgdi32 */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>
static const float col[8][3] = {{1,0,0},{0,1,0},{0,0,1},{1,1,0},{1,0,1},{0,1,1},{1,128/255.f,0},{128/255.f,0,1}};
static int step; static HWND top, view; static HDC dc;
static void draw(void) {
    const float *c = col[step % 8]; RECT r; GetClientRect(view, &r); glViewport(0, 0, r.right, r.bottom);
    glClearColor(c[0], c[1], c[2], 1); glClear(GL_COLOR_BUFFER_BIT); SwapBuffers(dc);
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_TIMER) {
        if (++step >= 17) { PostQuitMessage(0); return 0; }
        if (step % 4 == 3) {
            int big = step % 8 == 3; RECT r;
            SetWindowPos(top, 0, 0, 0, big ? 560 : 500, big ? 440 : 400, SWP_NOMOVE | SWP_NOZORDER);
            GetClientRect(top, &r); if (view != top) SetWindowPos(view, 0, 0, 0, r.right, r.bottom, SWP_NOZORDER);
        }
        draw(); char t[32]; sprintf(t, "repaint-%d", step); SetWindowTextA(top, t);
    }
    return DefWindowProcA(w, m, a, b);
}
int main(int n, char **v) {
    WNDCLASSA c = {0}; c.style = CS_OWNDC; c.lpfnWndProc = proc; c.lpszClassName = "t"; RegisterClassA(&c);
    top = view = CreateWindowA("t", "repaint-0", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, 100, 100, 500, 400, 0, 0, 0, 0);
    RECT r; GetClientRect(top, &r);
    if (n > 2 && !strcmp(v[2], "child")) view = CreateWindowA("t", "", WS_CHILD | WS_VISIBLE, 0, 0, r.right, r.bottom, top, 0, 0, 0);
    dc = GetDC(view); PIXELFORMATDESCRIPTOR p = {sizeof p, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &p), &p) || !wglMakeCurrent(dc, wglCreateContext(dc))) return 2;
    BOOL (WINAPI *interval)(int) = (void *)wglGetProcAddress("wglSwapIntervalEXT"); if (interval) interval(n > 1 ? atoi(v[1]) : 1);
    FILE *f = fopen("W:\\gl.txt", "w"); if (f) { fprintf(f, "%s", glGetString(GL_RENDERER)); fclose(f); }
    draw(); SetTimer(top, 1, 450, 0);
    MSG m; while (GetMessageA(&m, 0, 0, 0)) DispatchMessageA(&m);
    return 0;
}
