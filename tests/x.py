"""Looks at X windows, for the tests and measuring tools."""
import ctypes as C, os

L, I, P = C.c_long, C.c_int, C.c_void_p
W = C.c_ulong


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


ERR = C.CFUNCTYPE(I, P, P)(lambda d, e: 0)      # windows vanish all the time: ignore those errors


class Desk:
    def __init__(self):
        self.x, self.res = C.CDLL("libX11.so.6"), C.CDLL("libXRes.so.1")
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
