// Watches a running box's windows from the desktop side. Runs as its own process, because a lost X connection ends the process that has it.
//
// 1. Keeps floating panels with their main window during a drag. On Windows a program takes part in the drag, so its panels keep up. On X11
//    the window manager moves the main window without waiting, and the program moves its panels whenever it gets round to it. Here they are
//    moved right away. steady.c, inside the box, holds back the program's own late moves meanwhile, and spares the program the in-between
//    positions, which slow programs cannot keep up with.
// 2. Keeps those panels from showing over other windows. The window manager does not look after them, so they would stay in front of
//    everything: cut out what the windows in front of their main window cover.
// 3. Tells steady.c whether the box is in use, so a program in the background cannot pull itself to the front.
// 4. Counts the box's windows, so a box left with only background helpers can be closed.
#include "core.hpp"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XRes.h>
#include <X11/extensions/shape.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <set>
#include <sys/mman.h>
#include <sys/stat.h>

static const double REST = 0.1;                 // tell the program where its main window is once it has not moved this long
static const double SETTLE = 0.3;               // a drag is over this long after the last move
static const double QUIET = 0.15, LATEST = 3;   // after it, wait until the program has asked for nothing this long, but not for ever
static const int SLOTS = 64;

struct Page {       // shared with steady.c, same layout there. The box can write to it, so nothing in it is trusted.
    struct Slot { uint64_t win; double until; uint64_t asked; int32_t width, height; } slots[SLOTS];
    double alive, allow;
    int32_t active;
};

struct Area { int x1, y1, x2, y2; bool operator==(const Area &) const = default; };
using Shape = vector<Area>;

// What is left of some rectangles outside c.
static Shape minus(const Shape &from, const Area &c) {
    Shape out;
    for (auto &a : from) {
        int x1 = std::max(a.x1, c.x1), y1 = std::max(a.y1, c.y1), x2 = std::min(a.x2, c.x2), y2 = std::min(a.y2, c.y2);
        if (x1 >= x2 || y1 >= y2) { out.push_back(a); continue; }
        for (Area r : {Area{a.x1, a.y1, a.x2, y1}, {a.x1, y2, a.x2, a.y2}, {a.x1, y1, x1, y2}, {x2, y1, a.x2, y2}})
            if (r.x1 < r.x2 && r.y1 < r.y2) out.push_back(r);
    }
    return out;
}

static double steady_now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

struct Desk {
    Display *d;
    Window root;
    Desk() : d(XOpenDisplay(nullptr)) {
        if (!d) throw Error("no display");
        XSetErrorHandler([](Display *, XErrorEvent *) { return 0; });       // windows vanish all the time: ignore those errors
        root = DefaultRootWindow(d);
    }
    bool attr(Window w, XWindowAttributes &a) { return XGetWindowAttributes(d, w, &a); }
    vector<Window> children(Window w, Window *parent = nullptr) {
        Window r, p = 0, *k = nullptr;
        unsigned n = 0;
        vector<Window> out;
        if (XQueryTree(d, w, &r, &p, &k, &n)) out.assign(k, k + n);
        if (k) XFree(k);
        if (parent) *parent = p;
        return out;
    }
    Window frame(Window w) {        // the direct child of the root that holds w: the window manager's frame, or w itself
        for (Window p; w; w = p) { p = 0; children(w, &p); if (p == root) return w; }
        return 0;
    }
    Window transient_for(Window w) { Window o = 0; return XGetTransientForHint(d, w, &o) && o != root ? o : 0; }
    vector<unsigned long> prop(Window w, const char *name) {        // a property that is a list of numbers or windows
        static std::map<string, Atom> atoms;
        Atom &a = atoms[name], type;
        if (!a) a = XInternAtom(d, name, False);
        int format = 0;
        unsigned long n = 0, left;
        unsigned char *data = nullptr;
        vector<unsigned long> out;
        XGetWindowProperty(d, w, a, 0, 4096, False, AnyPropertyType, &type, &format, &n, &left, &data);
        if (data && format == 32) out.assign((unsigned long *)data, (unsigned long *)data + n);
        if (data) XFree(data);
        return out;
    }
    bool place(Window w, Area &out) {       // what a window visibly covers, title bar included, shadow not
        XWindowAttributes a;
        int x, y;
        Window c;
        if (!attr(w, a) || a.map_state != IsViewable) return false;
        XTranslateCoordinates(d, w, root, 0, 0, &x, &y, &c);
        auto f = prop(w, "_NET_FRAME_EXTENTS"), g = prop(w, "_GTK_FRAME_EXTENTS");
        f.resize(4); g.resize(4);           // left, right, top, bottom
        out = {x - int(f[0]) + int(g[0]), y - int(f[2]) + int(g[2]), x + a.width + int(f[1]) - int(g[1]), y + a.height + int(f[3]) - int(g[3])};
        return true;
    }
    int pid(Window w) {
        XResClientIdSpec spec{w, XRES_CLIENT_ID_PID_MASK};
        long n = 0;
        XResClientIdValue *v = nullptr;
        if (XResQueryClientIds(d, 1, &spec, &n, &v)) return 0;
        int pid = 0;
        for (long i = 0; i < n; i++) if (int p = XResGetClientPid(&v[i]); p > 0) pid = p;
        XResClientIdsDestroy(n, v);
        return pid;
    }
};

struct Seen { Window frame, win; XWindowAttributes a; };

struct Owner {      // which windows belong to the box
    Desk &k;
    int sup;
    std::map<int, bool> known;
    bool owns(Window w) {
        int pid = w ? k.pid(w) : 0;
        if (!pid) return false;
        if (auto i = known.find(pid); i != known.end()) return i->second;
        bool mine = false;
        for (int p = pid; p > 1 && !mine; ) {
            if (p == sup) mine = true;
            string s = read_file("/proc/" + std::to_string(p) + "/stat");
            size_t at = s.rfind(')');
            p = at == string::npos ? 0 : atoi(s.c_str() + at + 4);
        }
        return known[pid] = mine;
    }
    vector<Seen> visible() {        // the box's top-level windows that a person could see
        vector<Seen> out;
        for (Window f : k.children(k.root)) {
            XWindowAttributes a;
            if (!k.attr(f, a) || a.map_state != IsViewable || a.width < 8 || a.height < 8) continue;
            auto all = k.children(f);
            all.insert(all.begin(), f);
            for (Window w : all) if (owns(w)) { out.push_back({f, w, a}); break; }
        }
        return out;
    }
    int count() {
        known.clear();      // process numbers get reused
        int n = visible().size();
        // Minimized windows are unmapped but still listed by the window manager.
        for (Window w : k.prop(k.root, "_NET_CLIENT_LIST")) n += owns(w);
        return n;
    }
};

struct Follower {
    struct Frame { int x, y, w, h; double moved; };
    struct Panel { Window frame; int dx, dy; bool refused; int rx, ry, times; };
    struct Held { int slot; uint64_t asked; double last; };
    struct Cut { Shape own, left, now; };       // the program's own shape, what we left of it, and that as the X server lists it
    Owner &b;
    Desk &k;
    Page *page;
    fs::path launched;
    timespec started{};
    bool fresh = true;
    std::map<Window, Frame> frames;
    std::map<Window, Panel> panels, maybe;      // maybe: borderless owned windows the window manager looks after; not every program
                                                // keeps those in place, so follow one only after its program has
    std::map<Window, Window> clients;           // frame -> the program's own window in it
    std::map<Window, int> mains;                // main window held -> slot
    std::map<Window, Held> held;                // panel -> its slot
    std::map<Window, Cut> cut;                  // panels we have cut something out of
    std::map<Window, unsigned> age;             // when each of the box's windows last appeared or was switched to: higher is later
    unsigned ages = 0;
    Window active_before = 0;

    void rescan() {
        decltype(frames) nf;
        decltype(panels) np, nm;
        clients.clear();
        auto seen = b.visible();
        for (auto &s : seen) if (!s.a.override_redirect) {
            clients[s.frame] = s.win;
            auto old = frames.find(s.frame);
            nf[s.frame] = old != frames.end() ? old->second : Frame{s.a.x, s.a.y, s.a.width, s.a.height, 0};
        }
        for (auto &s : seen) {
            if (!s.a.override_redirect && s.frame != s.win) continue;
            Window owner = k.transient_for(s.win), top = owner ? k.frame(owner) : 0;
            for (int hops = 0; top && !nf.count(top) && hops < 5; hops++) { owner = k.transient_for(owner); top = owner ? k.frame(owner) : 0; }
            if (!nf.count(top)) continue;
            auto p = panels.find(s.win), m = maybe.find(s.win);
            auto &to = s.a.override_redirect || p != panels.end() ? np : nm;
            const Panel *old = p != panels.end() ? &p->second : m != maybe.end() ? &m->second : nullptr;
            // the frame changes when the window manager adopts a new window
            to[s.win] = old && old->frame == top ? *old : Panel{top, s.a.x - nf[top].x, s.a.y - nf[top].y, false, 0, 0, 0};
        }
        frames = nf; panels = np; maybe = nm;
        std::map<Window, unsigned> now;
        for (auto &s : seen) { auto a = age.find(s.win); now[s.win] = a != age.end() ? a->second : ++ages; }
        age = now;
        for (auto &[w, p] : panels) XShapeSelectInput(k.d, w, ShapeNotifyMask);
    }

    int free_slot() {
        std::set<int> used;
        for (auto &[w, h] : held) used.insert(h.slot);
        for (auto &[w, n] : mains) used.insert(n);
        for (int n = 0; n < SLOTS; n++) if (!used.count(n)) return n;
        return -1;
    }

    // Have steady.c hold back this panel's own moves until shortly after the last drag step.
    void hold(Window w, double now) {
        auto h = held.find(w);
        if (h == held.end()) {
            int n = free_slot();
            if (n < 0) return;
            page->slots[n].width = page->slots[n].height = 0;
            h = held.emplace(w, Held{n, page->slots[n].asked, now}).first;
            page->slots[n].win = w;
        }
        h->second.last = now;
        page->slots[h->second.slot].until = now + SETTLE;
    }

    // Have steady.c keep the in-between positions of this main window from its program.
    void spare(Window frame, double now) {
        auto c = clients.find(frame);
        if (c == clients.end()) return;
        Window w = c->second;
        if (!mains.count(w)) {
            int n = free_slot();
            XWindowAttributes a;
            if (n < 0 || !k.attr(w, a)) return;
            auto &s = page->slots[n];
            s.width = a.width; s.height = a.height; s.win = w;
            mains[w] = n;
        }
        page->slots[mains[w]].until = now + REST;
    }

    // Tell the program where its window is, the way window managers do.
    void tell(Window w) {
        XWindowAttributes a;
        int x, y;
        Window c;
        if (!k.attr(w, a) || !XTranslateCoordinates(k.d, w, k.root, 0, 0, &x, &y, &c)) return;
        XEvent e{};
        e.xconfigure = {ConfigureNotify, 0, True, k.d, w, w, x, y, a.width, a.height, a.border_width, 0, a.override_redirect};
        XSendEvent(k.d, w, False, 0, &e);
        XFlush(k.d);
    }

    // After a drag, let go of the panels once their programs have caught up.
    void settle(double now) {
        for (auto i = held.begin(); i != held.end(); ) {
            auto &[w, h] = *i;
            auto &s = page->slots[h.slot];
            if (s.asked != h.asked && now - h.last < LATEST) { h.asked = s.asked; s.until = std::max(s.until, now + QUIET); }     // still working through the drag
            if (now >= s.until || !panels.count(w)) { s.until = 0; s.win = 0; i = held.erase(i); } else ++i;
        }
        for (auto i = mains.begin(); i != mains.end(); ) {
            auto &s = page->slots[i->second];
            if (now < s.until) { ++i; continue; }
            Window w = i->first;
            s.until = 0; s.win = 0;
            i = mains.erase(i);
            tell(w);
        }
    }

    // Note whether one of the box's windows is the active one (or none is).
    void in_use() {
        auto a = k.prop(k.root, "_NET_ACTIVE_WINDOW");
        Window active = a.empty() ? 0 : a[0];
        bool mine = b.owns(active);
        // A program the user just started may come to the front, until it has been there.
        struct stat st{};
        stat(launched.c_str(), &st);
        if (st.st_mtim.tv_sec != started.tv_sec || st.st_mtim.tv_nsec != started.tv_nsec) { started = st.st_mtim; fresh = true; }
        if (mine) fresh = false;
        if (active != active_before && age.count(active)) age[active] = ++ages;
        active_before = active;
        page->active = !active || mine || fresh;
    }

    // Cut away the parts of floating panels that windows in front of their main window cover.
    void clip() {
        std::set<Window> managed;
        for (auto &[f, w] : clients) managed.insert(w);
        struct Cover { Area at; unsigned age; };        // age 0: not a window of this box
        std::map<Window, vector<Cover>> covers;
        vector<unsigned long> order;
        for (auto &[w, p] : panels) {
            auto was = cut.find(w);
            if (managed.count(w)) {     // now the window manager's business: hand it back whole
                if (was != cut.end()) { reshape(w, was->second.own); cut.erase(was); }
                continue;
            }
            if (order.empty()) order = k.prop(k.root, "_NET_CLIENT_LIST_STACKING");
            if (!covers.count(p.frame)) {
                auto &c = covers[p.frame];
                auto i = std::find(order.begin(), order.end(), clients.count(p.frame) ? clients[p.frame] : 0);
                for (Area a; i != order.end() && ++i != order.end(); ) {
                    if (panels.count(*i) || maybe.count(*i) || !k.place(*i, a)) continue;       // the program's own panels are not in the way
                    auto old = age.find(*i);
                    c.push_back({a, old != age.end() ? old->second : 0});
                }
            }
            XWindowAttributes a;
            if (!k.attr(w, a) || !a.width) continue;
            const Shape whole{{a.x, a.y, a.x + a.width, a.y + a.height}};
            Shape left = whole, over;
            // A menu opened after one of the program's own windows belongs in front of it.
            for (auto &c : covers[p.frame]) if ((!c.age || c.age > age[w]) && minus(whole, c.at) != whole) over.push_back(c.at);
            if (over.empty() && was == cut.end()) continue;
            Cut now{shape(w), {}, {}};
            // A panel gets its shape from its picture, so the program sets a new one when it draws. That is then its own.
            bool redrawn = was == cut.end() || now.own != was->second.now;
            if (!redrawn) now.own = was->second.own;
            if (over.empty()) { if (!redrawn) reshape(w, now.own); cut.erase(was); continue; }
            left.clear();
            for (auto &r : now.own) left.push_back({a.x + r.x1, a.y + r.y1, a.x + r.x2, a.y + r.y2});
            for (auto &c : over) left = minus(left, c);
            for (auto &r : left) r = {r.x1 - a.x, r.y1 - a.y, r.x2 - a.x, r.y2 - a.y};
            // Muffin draws a window with an empty shape in full. A spot just outside the window hides it.
            if (left.empty()) left = {{a.width, a.height, a.width + 1, a.height + 1}};
            if (!redrawn && was->second.left == left) continue;
            reshape(w, left);
            now.left = left;
            now.now = shape(w);
            cut[w] = now;
        }
        std::erase_if(cut, [&](auto &c) { return !panels.count(c.first); });
        XFlush(k.d);
    }

    Shape shape(Window w) {
        Shape out;
        int n = 0, order;
        XRectangle *r = XShapeGetRectangles(k.d, w, ShapeBounding, &n, &order);
        for (int i = 0; i < n; i++) out.push_back({r[i].x, r[i].y, r[i].x + r[i].width, r[i].y + r[i].height});
        if (r) XFree(r);
        return out;
    }
    void reshape(Window w, const Shape &to) {
        vector<XRectangle> r;
        for (auto &a : to) r.push_back({short(a.x1), short(a.y1), (unsigned short)(a.x2 - a.x1), (unsigned short)(a.y2 - a.y1)});
        XRectangle none{};
        XShapeCombineRectangles(k.d, w, ShapeBounding, 0, 0, r.empty() ? &none : r.data(), r.size(), ShapeSet, Unsorted);
    }

    void configure(const XConfigureEvent &e) {
        double now = steady_now();
        if (auto i = frames.find(e.window); i != frames.end()) {
            Frame &f = i->second;
            bool resized = e.width != f.w || e.height != f.h, moved = e.x != f.x || e.y != f.y;
            f.x = e.x; f.y = e.y; f.w = e.width; f.h = e.height;
            if (resized) {
                if (auto m = mains.find(clients.count(e.window) ? clients[e.window] : 0); m != mains.end()) page->slots[m->second].until = 0;     // that it must see
                f.moved = 0;        // the program lays its panels out again: leave it to it
            } else if (moved) {
                f.moved = now;
                spare(e.window, now);
                for (auto &[w, p] : panels) if (p.frame == e.window) { hold(w, now); XMoveWindow(k.d, w, e.x + p.dx, e.y + p.dy); }
                XFlush(k.d);
            }
        }
        if (auto m = maybe.find(e.window); m != maybe.end() && frames.count(m->second.frame)) {
            Frame &f = frames[m->second.frame];
            if (now - f.moved >= SETTLE) { m->second.dx = e.x - f.x; m->second.dy = e.y - f.y; }
            else { panels[e.window] = m->second; maybe.erase(m); }      // moved by its program during a drag
        }
        auto i = panels.find(e.window);
        if (i == panels.end() || !frames.count(i->second.frame)) return;
        Panel &p = i->second;
        Frame &f = frames[p.frame];
        int x = f.x + p.dx, y = f.y + p.dy;
        if (e.x == x && e.y == y) { p.times = 0; return; }
        if (now - f.moved < SETTLE) {
            // A late move for where the window used to be. If it insists on one place, it means it.
            p.times = p.refused && p.rx == e.x && p.ry == e.y ? p.times + 1 : 1;
            p.refused = true; p.rx = e.x; p.ry = e.y;
            if (p.times < 4) { XMoveWindow(k.d, e.window, x, y); XFlush(k.d); return; }
        }
        p.dx = e.x - f.x; p.dy = e.y - f.y; p.times = 0;
    }
};

int count_windows(int supervisor) { Desk k; return Owner{k, supervisor, {}}.count(); }

int watch(int supervisor, const string &report, const string &shared) {
    static_assert(sizeof(Page) <= 4096);
    static Page spare{};
    Page *page = &spare;
    if (int fd = open(shared.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC); fd >= 0) {
        struct stat st;
        void *m = fstat(fd, &st) || st.st_size < 4096 ? MAP_FAILED : mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (m != MAP_FAILED) page = (Page *)m;
        close(fd);
    }
    Desk k;
    Owner b{k, supervisor, {}};
    Follower f{.b = b, .k = k, .page = page, .launched = fs::path(report).parent_path() / "launched", .frames = {}, .panels = {}, .maybe = {}, .clients = {}, .mains = {}, .held = {}, .cut = {}};
    XSelectInput(k.d, k.root, SubstructureNotifyMask | PropertyChangeMask);
    f.rescan();
    for (auto &[fr, w] : f.clients) f.tell(w);      // in case an earlier watcher ended in the middle of a drag
    int shaped = 0, unused;
    XShapeQueryExtension(k.d, &shaped, &unused);
    double dirty = 0, next = 0;
    bool look = true;
    while (getppid() == supervisor) {
        while (XPending(k.d)) {
            XEvent e;
            XNextEvent(k.d, &e);
            if (e.type == ConfigureNotify) {
                f.configure(e.xconfigure);
                look = look || !f.cut.empty() || !f.panels.count(e.xconfigure.window);
            } else if (e.type == PropertyNotify || e.type == shaped + ShapeNotify) look = true;
            else if (e.type == UnmapNotify || e.type == DestroyNotify || e.type == MapNotify || e.type == ReparentNotify) {
                if (!dirty) dirty = steady_now() + 0.1;
                Window w = e.type == UnmapNotify ? e.xunmap.window : e.type == DestroyNotify ? e.xdestroywindow.window : 0;
                if (f.frames.count(w)) page->allow = steady_now() + 1;      // closing a dialog may bring its owner back
            }
        }
        double now = steady_now();
        page->alive = now;
        if (dirty && now >= dirty) { dirty = 0; f.rescan(); look = true; }
        if (look) { look = false; f.in_use(); f.clip(); }
        f.settle(now);
        if (now >= next) {
            next = now + 2;
            f.in_use();
            try { write_file(report + ".tmp", std::to_string(b.count())); fs::rename(report + ".tmp", report); }
            catch (const std::exception &) {}       // a full disk must not stop the panels from following
        }
        double wake = std::min(next, dirty ? dirty : next);
        if (!f.held.empty() || !f.mains.empty()) wake = std::min(wake, now + 0.02);
        XFlush(k.d);
        if (XEventsQueued(k.d, QueuedAlready)) continue;
        pollfd p{XConnectionNumber(k.d), POLLIN, 0};
        poll(&p, 1, std::max(0, int(std::ceil((wake - steady_now()) * 1000))));
    }
    return 0;
}
