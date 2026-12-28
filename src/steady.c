/* Loaded into every program in a box, in front of the X11 library.
   While someone drags a main window, windows.cpp (outside the box) keeps its floating panels in place.
   A slow program meanwhile keeps asking for places that are already out of date, and each such move
   would be on screen for a moment. Here those moves are dropped, and the program is told where its
   window really is, as a window manager does when it refuses a move.
   The program is also spared the in-between positions of the main window: many redraw everything for each,
   fall behind and paint with old and new positions mixed. windows.cpp reports the position once it rests.
   Last, a program in the background may not pull itself to the front, the same rule Windows has. Everything else goes through untouched. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>

typedef unsigned long XID;
typedef struct { int x, y, width, height, border; XID sibling; int stack; } Changes;
typedef struct { int type; unsigned long serial; int send; void *display; XID event, window; int x, y, width, height, border; XID above; int override; } Notify;
typedef struct { int x, y, width, height, border, depth; long rest[32]; } Attr;    /* start of XWindowAttributes, with room to spare */

struct slot { uint64_t win; double until; uint64_t asked; int32_t width, height; };   /* width 0: a panel, else a main window; same layout in windows.cpp */
#define SLOTS 64
struct front { double alive, allow; int32_t active; };      /* after the slots: is one of the box's windows in use? */

static struct slot *slots(void)
{
    static struct slot *table; static int tried;
    if (!tried) {
        struct stat st; int fd = open("/home/winbox/.winbox/steady", O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            void *m = fstat(fd, &st) || st.st_size < 4096 ? MAP_FAILED
                      : mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (m != MAP_FAILED) table = m;
            close(fd);
        }
        tried = 1;
    }
    return table;
}

/* The X11 library may have been opened privately, where RTLD_NEXT cannot see it. */
static void *real(const char *name)
{
    void *f = dlsym(RTLD_NEXT, name), *lib;
    if (!f && (lib = dlopen("libX11.so.6", RTLD_LAZY))) f = dlsym(lib, name);
    return f;
}
#define REAL(name) static __typeof__(&name) next; if (!next) next = real(#name)

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

/* Main windows the program has lately moved by itself: it waits for the answers, so those must get through. */
static struct { XID win; double when; } own[16];
static void moves_itself(XID w)
{
    static unsigned next; int i;
    for (i = 0; i < 16; i++) if (own[i].win == w) { own[i].when = now(); return; }
    i = __sync_fetch_and_add(&next, 1) % 16; own[i].when = now(); own[i].win = w;
}

static struct slot *held(XID w, int main)
{
    struct slot *s = slots(); int i;
    if (!s) return 0;
    for (i = 0; i < SLOTS; i++)
        if (s[i].win == w && !s[i].width == !main) return now() < s[i].until ? s + i : 0;
    return 0;
}

/* Count the move, and tell the program (only it) where its window really is. */
static void refuse(void *d, XID w, struct slot *s)
{
    static int (*attributes)(void *, XID, Attr *), (*send)(void *, XID, int, long, void *);
    union { Notify n; long pad[24]; } e; Attr a;
    if (!attributes) attributes = real("XGetWindowAttributes");
    if (!send) send = real("XSendEvent");
    __sync_fetch_and_add(&s->asked, 1);
    memset(&e, 0, sizeof(e)); memset(&a, 0, sizeof(a));
    if (!attributes(d, w, &a)) return;
    e.n.type = 22; e.n.display = d; e.n.event = e.n.window = w; e.n.x = a.x; e.n.y = a.y;
    e.n.width = a.width; e.n.height = a.height; e.n.border = a.border; e.n.override = 1;
    send(d, w, 0, 0, &e);
}

/* Is another program than ours in use, and did no window of ours just close? */
static int in_background(void)
{
    struct slot *s = slots(); struct front *f = (struct front *)(s + SLOTS); double t = now();
    return s && !f->active && t > f->allow && t - f->alive < 5;
}

/* "Put me above everything" (a stacking change that names no neighbour) has to wait until we are in use. */
#define NOT_NOW(mask, c) (((mask) & 0x60) == 0x40 && (c)->stack == 0 && in_background())

int XConfigureWindow(void *d, XID w, unsigned mask, Changes *c)
{
    if (NOT_NOW(mask, c)) mask &= ~0x40u;
    if (!mask) return 1;
    REAL(XConfigureWindow); struct slot *s = (mask & 3) == 3 ? held(w, 0) : 0; int r = 1;
    if (!s) { if (mask & 3) moves_itself(w); return next(d, w, mask, c); }
    if (mask & ~3u) r = next(d, w, mask & ~3u, c);
    refuse(d, w, s);
    return r;
}

int XReconfigureWMWindow(void *d, XID w, int screen, unsigned mask, Changes *c)
{
    if (NOT_NOW(mask, c)) mask &= ~0x40u;
    if (!mask) return 1;
    REAL(XReconfigureWMWindow); struct slot *s = (mask & 3) == 3 ? held(w, 0) : 0; int r = 1;
    if (!s) { if (mask & 3) moves_itself(w); return next(d, w, screen, mask, c); }
    if (mask & ~3u) r = next(d, w, screen, mask & ~3u, c);
    refuse(d, w, s);
    return r;
}

int XMoveResizeWindow(void *d, XID w, int x, int y, unsigned width, unsigned height)
{
    REAL(XMoveResizeWindow); Changes c = {x, y, (int)width, (int)height, 0, 0, 0};
    if (held(w, 0)) return XConfigureWindow(d, w, 15, &c);
    moves_itself(w);
    return next(d, w, x, y, width, height);
}

int XMoveWindow(void *d, XID w, int x, int y)
{
    REAL(XMoveWindow); struct slot *s = held(w, 0);
    if (!s) { moves_itself(w); return next(d, w, x, y); }
    refuse(d, w, s);
    return 1;
}

static int in_between(Notify *n)
{
    struct slot *s; int i;
    if (n->type != 22 || !(s = held(n->window, 1)) || n->width != s->width || n->height != s->height) return 0;
    for (i = 0; i < 16; i++) if (own[i].win == n->window && now() - own[i].when < 1) return 0;
    return 1;
}

/* The mouse's back and forward buttons in Wine's open/save window. Windows has them there; Wine's window has the
   same two arrows but does not listen to the mouse, so press its arrows. */
typedef struct { int type; unsigned long serial; int send; void *display; XID window, root, sub; unsigned long time; int x, y, rx, ry; unsigned state, button; } Button;
struct wide { uint16_t len, max; uint16_t *text; };       /* UNICODE_STRING */
static int find_win32u(struct dl_phdr_info *i, size_t size, void *lib)
{
    const char *end = strrchr(i->dlpi_name, '/'); (void)size;
    return end && !strcmp(end, "/win32u.so") && (*(void **)lib = dlopen(i->dlpi_name, RTLD_LAZY | RTLD_NOLOAD));
}
static void back_button(unsigned button)
{
    static int tried; static void *(*front)(void); static int (*name)(void *, int, struct wide *);
    static void *(*child)(void *, void *, struct wide *, struct wide *, unsigned); static int (*post)(void *, unsigned, uintptr_t, intptr_t);
    static uint16_t bar[] = u"ToolbarWindow32", got[32]; struct wide n = { 0, sizeof(got), got }, b = { sizeof(bar) - 2, sizeof(bar), bar }, any = { 0, 0, 0 };
    if (button != 8 && button != 9) return;
    if (!tried) {
        void *lib = 0;
        dl_iterate_phdr(find_win32u, &lib);
        if (lib) { front = dlsym(lib, "NtUserGetForegroundWindow"); name = dlsym(lib, "NtUserGetClassName"); child = dlsym(lib, "NtUserFindWindowEx"); post = dlsym(lib, "NtUserPostMessage"); }
        tried = 1;
    }
    if (!front || !name || !child || !post) return;
    void *w = front();
    if (!w || name(w, 0, &n) != 6 || memcmp(got, u"#32770", 12) || !child(w, 0, &b, &any, 0)) return;     /* a dialog with arrows */
    post(w, 0x111, button == 8 ? 201 : 202, 0);      /* WM_COMMAND, back or forward */
}

int XCheckIfEvent(void *d, void *event, int (*want)(void *, void *, char *), char *arg)
{
    REAL(XCheckIfEvent); int r;
    while ((r = next(d, event, want, arg)) && in_between(event));
    if (r && *(int *)event == 4) back_button(((Button *)event)->button);
    return r;
}

/* A window that opens while another program is in use must not take over either. User time 0 is the standard way
   to tell the window manager "show it, but leave the focus where it is". */
int XMapWindow(void *d, XID w)
{
    REAL(XMapWindow); unsigned long zero = 0, prop;
    static unsigned long (*atom)(void *, const char *, int); static int (*set)(void *, XID, unsigned long, unsigned long, int, int, void *, int);
    if (in_background() && (atom || (atom = real("XInternAtom"))) && (set || (set = real("XChangeProperty")))) {
        prop = atom(d, "_NET_WM_USER_TIME", 0); set(d, w, prop, 6, 32, 0, &zero, 1);     /* 6: CARDINAL */
    }
    return next(d, w);
}

/* Wine asks for the front in a way that says "the user picked this in a taskbar", which window managers obey.
   From the background, ask as an ordinary program with an old time stamp: the taskbar entry gets highlighted. */
typedef struct { int type; unsigned long serial; int send; void *display; XID window; unsigned long what; int format; long l[5]; } Message;
int XSendEvent(void *d, XID w, int propagate, long mask, void *event)
{
    REAL(XSendEvent); static unsigned long (*atom)(void *, const char *, int); static unsigned long front_atom;
    Message *m = event; union { Message m; long pad[24]; } e;
    if (m->type == 33 && m->window != w && in_background()) {
        if (!front_atom && (atom || (atom = real("XInternAtom")))) front_atom = atom(d, "_NET_ACTIVE_WINDOW", 0);
        if (m->what == front_atom) {
            memset(&e, 0, sizeof(e)); e.m = *m; e.m.l[0] = 1; e.m.l[1] = 1;
            return next(d, w, propagate, mask, &e);
        }
    }
    return next(d, w, propagate, mask, event);
}

/* Uploads. Windows programs send zero bytes to ask "tell me when there is room to send again"; Windows then answers
   "would block" if there is none, and gives the signal later. Linux always answers "sent", so Wine never gives the
   signal and the program sleeps up to a second after every 64 KB (curl, and all that is built on it). */
ssize_t sendmsg(int fd, const struct msghdr *m, int flags)
{
    static __typeof__(&sendmsg) next; size_t i, n = 0; int type = 0; socklen_t len = sizeof(type);
    if (!next) next = dlsym(RTLD_NEXT, "sendmsg");
    for (i = 0; i < m->msg_iovlen; i++) n += m->msg_iov[i].iov_len;
    if (!n && !m->msg_controllen && !m->msg_name && !getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) && type == SOCK_STREAM) {
        struct pollfd p = { fd, POLLOUT, 0 };
        if (poll(&p, 1, 0) == 0) { errno = EAGAIN; return -1; }
    }
    return next(fd, m, flags);
}

/* Drive Z: is the sandbox's own root, which is in memory, so it seems to have half the computer's memory free. Installers that
   look at it (Autodesk's does) then refuse to go on. Answer with the disk that the sandbox is really on. */
int fstatfs(int fd, struct statfs *out)
{
    static __typeof__(&fstatfs) next; struct stat root, here; struct statfs disk; int r;
    if (!next) next = dlsym(RTLD_NEXT, "fstatfs");
    r = next(fd, out);
    if (!r && out->f_type == 0x01021994 /* tmpfs */ && !stat("/", &root) && !fstat(fd, &here) && root.st_dev == here.st_dev
        && !statfs("/home/winbox/.winbox", &disk)) {
        out->f_bsize = disk.f_bsize; out->f_frsize = disk.f_frsize;
        out->f_blocks = disk.f_blocks; out->f_bfree = disk.f_bfree; out->f_bavail = disk.f_bavail;
    }
    return r;
}
