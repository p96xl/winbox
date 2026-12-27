"""Watches a running box's windows from the desktop side. Runs as its own process, because a lost
X connection ends the process that has it.

1. Keeps floating panels with their main window during a drag. On Windows a program takes part in the
   drag, so its panels keep up. On X11 the window manager moves the main window without waiting, and
   the program moves its panels whenever it gets round to it. Here they are moved right away.
   steady.c, inside the box, holds back the program's own late moves meanwhile, and spares the program the
   in-between positions, which slow programs cannot keep up with.
2. Keeps those panels from showing over other windows. The window manager does not look after them, so they
   would stay in front of everything: cut out what the windows in front of their main window cover.
3. Tells steady.c whether the box is in use, so a program in the background cannot pull itself to the front.
4. Counts the box's windows, so a box left with only background helpers can be closed."""
import ctypes as C, mmap, os, select, sys, time

L, I, P = C.c_long, C.c_int, C.c_void_p
W = C.c_ulong
CREATE, DESTROY, UNMAP, MAP, REPARENT, CONFIGURE, PROPERTY = 16, 17, 18, 19, 21, 22, 28
REST = 0.1          # tell the program where its main window is once it has not moved this long
SETTLE = 0.3        # a drag is over this long after the last move
QUIET, LATEST = 0.15, 3     # after it, wait until the program has asked for nothing this long, but not for ever


class Attr(C.Structure):
    _fields_ = [("x", I), ("y", I), ("width", I), ("height", I), ("border", I), ("depth", I), ("visual", P), ("root", W), ("cls", I),
                ("bit_gravity", I), ("win_gravity", I), ("backing", I), ("planes", W), ("pixel", W), ("save_under", I), ("cmap", W),
                ("cmap_installed", I), ("map_state", I), ("all_events", L), ("your_events", L), ("dont_propagate", L),
                ("override", I), ("screen", P)]


class Configure(C.Structure):
    _fields_ = [("type", I), ("serial", W), ("send", I), ("display", P), ("event", W), ("window", W), ("x", I), ("y", I),
                ("width", I), ("height", I), ("border", I), ("above", W), ("override", I)]


class Event(C.Union):
    _fields_ = [("type", I), ("c", Configure), ("pad", L * 24)]


class Spec(C.Structure):
    _fields_ = [("client", W), ("mask", C.c_uint)]


class IdValue(C.Structure):
    _fields_ = [("spec", Spec), ("length", L), ("value", P)]


class Slot(C.Structure):         # same layout in steady.c
    _fields_ = [("win", C.c_uint64), ("until", C.c_double), ("asked", C.c_uint64), ("width", C.c_int32), ("height", C.c_int32)]


class Front(C.Structure):        # likewise, right after the slots
    _fields_ = [("alive", C.c_double), ("allow", C.c_double), ("active", C.c_int32)]


class Page(C.Structure):
    _fields_ = [("slots", Slot * 64), ("front", Front), ("pad", C.c_ubyte * (4096 - 64 * C.sizeof(Slot) - C.sizeof(Front)))]


class Rect(C.Structure):
    _fields_ = [("x", C.c_short), ("y", C.c_short), ("w", C.c_ushort), ("h", C.c_ushort)]


SLOTS = 64


def table(path):
    """The page shared with steady.c. The box can write to it, so nothing in it is trusted."""
    try:
        fd = os.open(path, os.O_RDWR | os.O_NOFOLLOW)
        try:
            return Page.from_buffer(mmap.mmap(fd, C.sizeof(Page)))
        finally:
            os.close(fd)
    except (OSError, ValueError):
        return Page()


def minus(rects, c):
    """What is left of some (x1, y1, x2, y2) rectangles outside c."""
    out = []
    for a in rects:
        x1, y1, x2, y2 = max(a[0], c[0]), max(a[1], c[1]), min(a[2], c[2]), min(a[3], c[3])
        if x1 >= x2 or y1 >= y2:
            out.append(a)
        else:
            out += [r for r in ((a[0], a[1], a[2], y1), (a[0], y2, a[2], a[3]), (a[0], y1, x1, y2), (x2, y1, a[2], y2))
                    if r[0] < r[2] and r[1] < r[3]]
    return out


ERR = C.CFUNCTYPE(I, P, P)(lambda d, e: 0)      # windows vanish all the time: ignore those errors


class Desk:
    def __init__(self):
        self.x, self.res = C.CDLL("libX11.so.6"), C.CDLL("libXRes.so.1")
        self.ext = C.CDLL("libXext.so.6")
        self.ext.XShapeGetRectangles.restype = C.POINTER(Rect)
        self.atoms = {}
        x = self.x
        x.XOpenDisplay.restype, x.XDefaultRootWindow.restype = P, W
        self.d = P(x.XOpenDisplay(None))
        if not self.d:
            raise SystemExit("no display")
        x.XSetErrorHandler(ERR)
        self.root = W(x.XDefaultRootWindow(self.d))

    def attr(self, w):
        a = Attr()
        return a if self.x.XGetWindowAttributes(self.d, W(w), C.byref(a)) else None

    def tree(self, w):
        r, p, k, n = W(), W(), C.POINTER(W)(), C.c_uint()
        if not self.x.XQueryTree(self.d, W(w), C.byref(r), C.byref(p), C.byref(k), C.byref(n)):
            return 0, []
        kids = k[:n.value]
        if k:
            self.x.XFree(k)
        return p.value, kids

    def frame(self, w):
        """The direct child of the root that holds w (the window manager's frame, or w itself)."""
        while w:
            p = self.tree(w)[0]
            if p == self.root.value:
                return w
            w = p

    def transient_for(self, w):
        o = W()
        return o.value if self.x.XGetTransientForHint(self.d, W(w), C.byref(o)) and o.value != self.root.value else 0

    def atom(self, name):
        if name not in self.atoms:
            self.x.XInternAtom.restype = W
            self.atoms[name] = self.x.XInternAtom(self.d, name.encode(), 0)
        return self.atoms[name]

    def prop(self, w, name, most=4096):
        """A property that is a list of numbers or windows."""
        typ, fmt, num, left, data = W(), I(), W(), W(), C.POINTER(W)()
        self.x.XGetWindowProperty(self.d, W(w), W(self.atom(name)), L(0), L(most), 0, W(0), C.byref(typ), C.byref(fmt),
                                  C.byref(num), C.byref(left), C.byref(data))
        out = list(data[:num.value]) if data and fmt.value == 32 else []
        if data:
            self.x.XFree(data)
        return out

    def place(self, w):
        """What a window visibly covers, title bar included, shadow not: (x1, y1, x2, y2), or None."""
        a, x, y, c = self.attr(w), I(), I(), W()
        if not a or a.map_state != 2:
            return None
        self.x.XTranslateCoordinates(self.d, W(w), self.root, 0, 0, C.byref(x), C.byref(y), C.byref(c))
        l, r, t, b = (self.prop(w, "_NET_FRAME_EXTENTS", 4) + [0] * 4)[:4]
        gl, gr, gt, gb = (self.prop(w, "_GTK_FRAME_EXTENTS", 4) + [0] * 4)[:4]
        return x.value - l + gl, y.value - t + gt, x.value + a.width + r - gr, y.value + a.height + b - gb

    def pid(self, w):
        spec, n, v = Spec(w, 2), L(), C.POINTER(IdValue)()
        if self.res.XResQueryClientIds(self.d, L(1), C.byref(spec), C.byref(n), C.byref(v)):
            return 0
        pid = 0
        for i in range(n.value):
            if v[i].length >= 4 and v[i].spec.mask == 2:
                pid = C.cast(v[i].value, C.POINTER(C.c_uint32))[0]
        self.res.XResClientIdsDestroy(n, v)
        return pid


def ancestors(pid):
    while pid > 1:
        yield pid
        try:
            with open(f"/proc/{pid}/stat") as f:
                pid = int(f.read().rsplit(")", 1)[1].split()[1])
        except OSError:
            return


class Box:
    def __init__(self, desk, supervisor):
        self.k, self.sup, self.known = desk, supervisor, {}

    def owns(self, w):
        pid = self.k.pid(w)
        if pid not in self.known:
            self.known[pid] = bool(pid) and self.sup in ancestors(pid)
        return self.known[pid]

    def visible(self):
        """The box's top-level windows that a person could see."""
        out = []
        for f in self.k.tree(self.k.root.value)[1]:
            a = self.k.attr(f)
            if not a or a.map_state != 2 or a.width < 8 or a.height < 8:
                continue
            for w in [f, *self.k.tree(f)[1]]:
                if self.owns(w):
                    out.append((f, w, a))
                    break
        return out

    def count(self):
        self.known.clear()      # process numbers get reused
        n = len(self.visible())
        # Minimized windows are unmapped but still listed by the window manager.
        return n + sum(self.owns(w) for w in self.k.prop(self.k.root.value, "_NET_CLIENT_LIST"))


class Follower:
    def __init__(self, box, page=None):
        self.b, self.k = box, box.k
        self.page = page or Page()
        self.slots = self.page.slots
        self.cut = {}           # panel -> (its own shape or None, what we left of it)
        self.maybe = {}         # borderless owned windows the window manager looks after, same layout: not every
                                # program keeps those in place, so follow one only after its program has
        self.clients = {}       # frame -> the program's own window in it
        self.mains = {}         # main window held -> [slot, frame]
        self.held = {}          # panel -> [slot, refused moves seen so far, last drag step]
        self.frames = {}        # frame -> [x, y, w, h, time of last move]
        self.panels = {}        # panel -> [frame, dx, dy, refused position, times refused]

    def rescan(self):
        frames, panels, maybe, clients = {}, {}, {}, {}
        seen = self.b.visible()
        for f, w, a in seen:
            if not a.override:
                clients[f] = w
                frames[f] = self.frames.get(f) or [a.x, a.y, a.width, a.height, 0]
        for f, w, a in seen:
            if a.override or f == w:
                owner, hops = self.k.transient_for(w), 0
                top = self.k.frame(owner) if owner else 0
                while top and top not in frames and hops < 5:
                    owner, hops = self.k.transient_for(owner), hops + 1
                    top = self.k.frame(owner) if owner else 0
                if top in frames:
                    fr = frames[top]
                    kind = panels if a.override or w in self.panels else maybe
                    old = self.panels.get(w) or self.maybe.get(w)       # the frame changes when the window manager adopts a new window
                    kind[w] = old if old and old[0] == top else [top, a.x - fr[0], a.y - fr[1], None, 0]
        self.frames, self.panels, self.maybe, self.clients = frames, panels, maybe, clients

    def hold(self, w, now):
        """Have steady.c hold back this panel's own moves until shortly after the last drag step."""
        if w not in self.held:
            n = self.free()
            if n is None:
                return
            self.slots[n].width = self.slots[n].height = 0
            self.held[w] = [n, self.slots[n].asked, now]
            self.slots[n].win = w
        self.held[w][2] = now
        self.slots[self.held[w][0]].until = now + SETTLE

    def free(self):
        used = {h[0] for h in (*self.held.values(), *self.mains.values())}
        return next((n for n in range(SLOTS) if n not in used), None)

    def spare(self, frame, now):
        """Have steady.c keep the in-between positions of this main window from its program."""
        w = self.clients.get(frame)
        if w and w not in self.mains:
            n, a = self.free(), self.k.attr(w)
            if n is None or not a:
                return
            s = self.slots[n]
            s.width, s.height, s.win = a.width, a.height, w
            self.mains[w] = [n, frame]
        if w:
            self.slots[self.mains[w][0]].until = now + REST

    def tell(self, w):
        """Tell the program where its window is, the way window managers do."""
        a, x, y, c = self.k.attr(w), I(), I(), W()
        if a and self.k.x.XTranslateCoordinates(self.k.d, W(w), self.k.root, 0, 0, C.byref(x), C.byref(y), C.byref(c)):
            e = Event()
            e.c = Configure(CONFIGURE, 0, 1, self.k.d, w, w, x.value, y.value, a.width, a.height, a.border, 0, a.override)
            self.k.x.XSendEvent(self.k.d, W(w), 0, L(0), C.byref(e))
            self.k.x.XFlush(self.k.d)

    def settle(self, now):
        """After a drag, let go of the panels once their programs have caught up."""
        for w, h in list(self.held.items()):
            s = self.slots[h[0]]
            if s.asked != h[1] and now - h[2] < LATEST:     # still working through the drag
                h[1] = s.asked
                s.until = max(s.until, now + QUIET)
            if now >= s.until or w not in self.panels:
                del self.held[w]
                s.until = s.win = 0

        for w, (n, frame) in list(self.mains.items()):
            if now >= self.slots[n].until:
                del self.mains[w]
                self.slots[n].until = self.slots[n].win = 0
                self.tell(w)

    def in_use(self):
        """Note whether one of the box's windows is the active one (or none is)."""
        active = (self.k.prop(self.k.root.value, "_NET_ACTIVE_WINDOW", 1) + [0])[0]
        mine = self.b.owns(active)
        # A program the user just started may come to the front, until it has been there.
        try:
            started = os.stat(self.launched).st_mtime
        except OSError:
            started = 0
        if started != self.started:
            self.started, self.fresh = started, True
        if mine:
            self.fresh = False
        self.page.front.active = not active or mine or self.fresh

    def clip(self):
        """Cut away the parts of floating panels that windows in front of their main window cover."""
        loose = [w for w in self.panels if w not in self.clients.values()]
        order = self.k.prop(self.k.root.value, "_NET_CLIENT_LIST_STACKING") if loose else []
        covers = {}
        for w in loose:
            top = self.panels[w][0]
            if top not in covers:
                main = self.clients.get(top)
                above = order[order.index(main) + 1:] if main in order else []
                covers[top] = [c for c in map(self.k.place, above) if c]
            a = self.k.attr(w)
            if not a or not a.width:
                continue
            whole = [(a.x, a.y, a.x + a.width, a.y + a.height)]
            over = [c for c in covers[top] if minus(whole, c) != whole]
            if not over and w not in self.cut:
                continue
            own = self.cut[w][0] if w in self.cut else self.shape(w, a)
            if not over:
                self.reshape(w, own)
                del self.cut[w]
                continue
            left = [(a.x + x1, a.y + y1, a.x + x2, a.y + y2) for x1, y1, x2, y2 in own] if own else whole
            for c in over:
                left = minus(left, c)
            left = [(x1 - a.x, y1 - a.y, x2 - a.x, y2 - a.y) for x1, y1, x2, y2 in left]
            if w not in self.cut or self.cut[w][1] != left:
                self.reshape(w, left)
                self.cut[w] = own, left
        for w in self.cut.keys() - self.panels.keys():
            del self.cut[w]
        self.k.x.XFlush(self.k.d)

    def shape(self, w, a):
        """A window's own shape, None if it is a plain rectangle."""
        n, order = I(), I()
        r = self.k.ext.XShapeGetRectangles(self.k.d, W(w), 0, C.byref(n), C.byref(order))
        out = [(q.x, q.y, q.x + q.w, q.y + q.h) for q in r[:n.value]] if r else []
        if r:
            self.k.x.XFree(r)
        return None if not out or out == [(0, 0, a.width, a.height)] else out

    def reshape(self, w, rects):
        if rects is None:
            self.k.ext.XShapeCombineMask(self.k.d, W(w), 0, 0, 0, W(0), 0)
        else:
            r = (Rect * max(1, len(rects)))(*[(x1, y1, x2 - x1, y2 - y1) for x1, y1, x2, y2 in rects])
            self.k.ext.XShapeCombineRectangles(self.k.d, W(w), 0, 0, 0, r, len(rects), 0, 0)

    def move(self, w, x, y):
        self.k.x.XMoveWindow(self.k.d, W(w), x, y)

    def configure(self, e):
        now, fr = time.monotonic(), self.frames.get(e.window)
        if fr:
            resized = (e.width, e.height) != (fr[2], fr[3])
            moved = (e.x, e.y) != (fr[0], fr[1])
            fr[:4] = e.x, e.y, e.width, e.height
            if resized:
                w = self.clients.get(e.window)
                if w in self.mains:
                    self.slots[self.mains[w][0]].until = 0      # being resized: that it must see
                fr[4] = 0       # the program lays its panels out again: leave it to it
            elif moved:
                fr[4] = now
                self.spare(e.window, now)
                for w, p in self.panels.items():
                    if p[0] == e.window:
                        self.hold(w, now)
                        self.move(w, e.x + p[1], e.y + p[2])
                self.k.x.XFlush(self.k.d)
        m = self.maybe.get(e.window)
        if m and m[0] in self.frames:
            fr = self.frames[m[0]]
            if now - fr[4] >= SETTLE:
                m[1], m[2] = e.x - fr[0], e.y - fr[1]
            elif (e.x, e.y) != tuple(m[3] or ()):
                self.panels[e.window] = m[:3] + [None, 0]       # moved by its program during a drag
                del self.maybe[e.window]
        p = self.panels.get(e.window)
        if not p or p[0] not in self.frames:
            return
        fr = self.frames[p[0]]
        want = fr[0] + p[1], fr[1] + p[2]
        if (e.x, e.y) == want:
            p[4] = 0
            return
        if now - fr[4] < SETTLE:
            # A late move for where the window used to be. If it insists on one place, it means it.
            p[4] = p[4] + 1 if p[3] == (e.x, e.y) else 1
            p[3] = e.x, e.y
            if p[4] < 4:
                self.move(e.window, *want)
                self.k.x.XFlush(self.k.d)
                return
        p[1], p[2], p[4] = e.x - fr[0], e.y - fr[1], 0


def watch(supervisor, report, shared=""):
    k = Desk()
    box = Box(k, supervisor)
    f = Follower(box, table(shared))
    f.launched, f.started, f.fresh = os.path.join(os.path.dirname(report), "launched"), 0, True
    k.x.XSelectInput(k.d, k.root, L(1 << 19 | 1 << 22))       # SubstructureNotify, PropertyChange
    e, dirty, next_count, look = Event(), 0.0, 0.0, True
    f.rescan()
    for w in f.clients.values():
        f.tell(w)               # in case an earlier watcher ended in the middle of a drag
    fd = k.x.XConnectionNumber(k.d)
    while os.getppid() == supervisor:
        while k.x.XPending(k.d):
            k.x.XNextEvent(k.d, C.byref(e))
            if e.type == CONFIGURE:
                f.configure(e.c)
                look = look or bool(f.cut) or e.c.window not in f.panels
            elif e.type == PROPERTY:
                look = True
            elif e.type in (UNMAP, DESTROY, MAP, REPARENT):
                dirty = dirty or time.monotonic() + 0.1
                if e.type in (UNMAP, DESTROY) and e.c.window in f.frames:
                    f.page.front.allow = time.monotonic() + 1       # closing a dialog may bring its owner back
        now = time.monotonic()
        f.page.front.alive = now
        if dirty and now >= dirty:
            dirty = 0
            f.rescan()
            look = True
        if look:
            look = False
            f.in_use()
            f.clip()
        f.settle(now)
        if now >= next_count:
            next_count = now + 2
            f.in_use()
            try:
                with open(report + ".tmp", "w") as r:
                    r.write(str(box.count()))
                os.replace(report + ".tmp", report)
            except OSError:
                pass            # a full disk must not stop the panels from following
        wake = min(next_count, dirty or next_count, now + 0.02 if f.held or f.mains else next_count)
        select.select([fd], [], [], max(0.0, wake - time.monotonic()))


if __name__ == "__main__":
    if sys.argv[1] == "count":
        print(Box(Desk(), int(sys.argv[2])).count())
    else:
        watch(int(sys.argv[2]), *sys.argv[3:5])
