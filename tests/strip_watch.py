"""Is part of a window painted in its right place after moves? Watches a strip of it on screen.
usage: strip_watch.py MAIN_ID X Y W H jumps|drag     X Y W H: the strip, inside the main window (needs detail in it)"""
import ctypes as C, os, sys, threading, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "../winboxlib")); import windows as w
main = int(sys.argv[1], 16); X, Y, W, H = map(int, sys.argv[2:6]); mode = sys.argv[6]
k, d2 = w.Desk(), w.Desk(); x = k.x; x.XGetImage.restype = C.c_void_p; d2.x.XInternAtom.restype = C.c_ulong
fr = k.frame(main); f0, m0 = k.attr(fr), k.attr(main); bx, by = f0.x + m0.x, f0.y + m0.y
class CM(C.Structure):
    _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("send", C.c_int), ("display", C.c_void_p), ("window", C.c_ulong),
                ("mtype", C.c_ulong), ("format", C.c_int), ("l", C.c_long * 5), ("pad", C.c_long * 12)]
class Im(C.Structure): _fields_ = [("w", C.c_int), ("h", C.c_int), ("xo", C.c_int), ("fmt", C.c_int), ("data", C.c_void_p)]
at = d2.x.XInternAtom(d2.d, b"_NET_MOVERESIZE_WINDOW", 0)
def go(px):
    e = CM(33, 0, 1, d2.d.value, main, at, 32, (C.c_long * 5)(10 | 1 << 8 | 2 << 12, int(px), 0, 0, 0))
    d2.x.XSendEvent(d2.d, d2.root, 0, C.c_long(1 << 20 | 1 << 19), C.byref(e)); d2.x.XFlush(d2.d)
def grab(px, py):
    if px < 0 or py < 0 or px + W > 3440 or py + H > 1440: return None
    p = x.XGetImage(k.d, k.root, px, py, W, H, C.c_ulong(0xffffffff), 2)
    b = C.string_at(C.cast(p, C.POINTER(Im)).contents.data, W * H * 4)[1::4]; x.XDestroyImage(C.c_void_p(p)); return b
home = grab(bx + X, by + Y); marks = [i for i in range(W * H) if home[i] < 140]       # the dark parts of icons and text
assert len(marks) > 20, "nothing recognizable in the strip"
def steps():
    if mode == "jumps":
        for i, dist in enumerate((30, 150, 400, 30, 150, 400)): go(bx + dist); time.sleep(.6); go(bx); time.sleep(.6)
    else:
        for _ in range(3):
            t0 = time.perf_counter()
            while (t := time.perf_counter() - t0) < 1.6: go(bx + 1000 * (t if t < .8 else 1.6 - t)); time.sleep(.008)
            go(bx); time.sleep(.6)
m = threading.Thread(target=steps); m.start(); looks = []
while m.is_alive():
    a = k.attr(fr); b = grab(a.x + m0.x + X, a.y + m0.y + Y)
    if b: looks.append((time.perf_counter(), sum(b[i] < 160 for i in marks) / len(marks) < .6))
    time.sleep(.001)
runs = []
for t, bad in looks:
    if bad:
        if runs and runs[-1][2]: runs[-1][1] = t
        else: runs.append([t, t, True])
    elif runs: runs[-1][2] = False
long = sorted((round((b - a) * 1000) for a, b, _ in runs if b - a > .03), reverse=True)
print(f"{mode}: {len(looks)} looks, wrong in {100 * sum(b for _, b in looks) / len(looks):.0f}%; times wrong for over 30 ms: {len(long)} {long[:14]}")
