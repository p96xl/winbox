/* Opens Wine's modern open window at C:\windows, goes up to C:\, and writes the folder it shows once a second. Used by hand to check the mouse's back button. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <shobjidl.h>
#include <stdio.h>
static IFileOpenDialog *d; static FILE *f;
static void go(const wchar_t *p) { IShellItem *i; if (!SHCreateItemFromParsingName(p, 0, &IID_IShellItem, (void **)&i)) IFileOpenDialog_SetFolder(d, i); }
static void CALLBACK tick(HWND h, UINT m, UINT_PTR id, DWORD t)
{
    static int n; IShellItem *i; wchar_t *s; (void)h; (void)m; (void)id; (void)t;
    if (++n == 3) PostMessageW(FindWindowW(L"#32770", 0), WM_COMMAND, 203, 0);     /* its Up arrow */
    if (!IFileOpenDialog_GetFolder(d, &i) && !IShellItem_GetDisplayName(i, SIGDN_FILESYSPATH, &s)) { fprintf(f, "%d %ls\n", n, s); fflush(f); }
    if (n == 16) ExitProcess(0);
}
int main(void)
{
    f = fopen("W:\\dialog.txt", "w"); CoInitialize(0);
    if (CoCreateInstance(&CLSID_FileOpenDialog, 0, CLSCTX_ALL, &IID_IFileOpenDialog, (void **)&d)) return 1;
    go(L"C:\\windows"); SetTimer(0, 0, 1000, tick); IFileOpenDialog_Show(d, 0); return 0;
}
