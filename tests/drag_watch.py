"""Drags a window in fast circles and watches one of its panels: X events on the panel, and looks
where the panel's light header is missing from its place (seen as a dark flash).
usage: drag_watch.py MAIN_ID PANEL_ID [seconds] [OUT.png]
MODE=edge drags the panel half off the left edge and back, MODE=raise also switches the active window back and forth,
MODE=passive moves nothing: it waits for a person to drag, for the given number of seconds."""
import ctypes as C, math, os, subprocess, sys, threading, time
from PIL import Image
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "../winboxlib")); import windows as w
main, panel, secs = int(sys.argv[1], 16), int(sys.argv[2], 16), float(sys.argv[3]) if len(sys.argv) > 3 else 3
out = sys.argv[4] if len(sys.argv) > 4 else None
k = w.Desk(); x = k.x; x.XGetImage.restype = C.c_void_p; x.XInternAtom.restype = C.c_ulong
fr = k.frame(main); a0 = k.attr(fr); p0 = k.attr(panel); off = p0.x - a0.x, p0.y - a0.y; m0 = k.attr(main)
class CM(C.Structure):
    _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("send", C.c_int), ("display", C.c_void_p), ("window", C.c_ulong),
                ("mtype", C.c_ulong), ("format", C.c_int), ("l", C.c_long * 5), ("pad", C.c_long * 12)]
class Im(C.Structure): _fields_ = [("w", C.c_int), ("h", C.c_int), ("xo", C.c_int), ("fmt", C.c_int), ("data", C.c_void_p)]
MODE = os.environ.get("MODE", ""); LUT = bytes(1 if i < 110 else 0 for i in range(256)); stop = False; log = []
NAMES = {12: "Expose", 16: "Create", 17: "Destroy", 18: "Unmap", 19: "Map", 21: "Reparent", 22: "Configure", 64: "Shape"}
def events():
    e2 = w.Desk(); e = w.Event(); e2.x.XSelectInput(e2.d, C.c_ulong(panel), L17 := C.c_long(1 << 17))
    e2.x.XSelectInput(e2.d, e2.root, C.c_long(1 << 19)); e2.x.XSync(e2.d, 0); size = None
    while not stop:
        while e2.x.XPending(e2.d):
            e2.x.XNextEvent(e2.d, C.byref(e))
            if e.type == 22 and e.c.window == panel and e.c.event == panel:
                s = e.c.width, e.c.height
                if s != size: log.append((time.perf_counter(), "size %dx%d" % s)); size = s
                log.append((time.perf_counter(), "move"))
            elif e.type in (16, 17, 18, 19): log.append((time.perf_counter(), NAMES[e.type] + " " + hex(e.c.event if e.c.event != e2.root.value else e.c.window)))
        time.sleep(.0005)
def mover():
    d2 = w.Desk(); d2.x.XInternAtom.restype = C.c_ulong; at = d2.x.XInternAtom(d2.d, b"_NET_MOVERESIZE_WINDOW", 0); t0 = time.perf_counter(); r = 150
    bx, by = a0.x + m0.x, a0.y + m0.y
    if MODE == "passive":
        time.sleep(secs); return
    act = d2.x.XInternAtom(d2.d, b"_NET_ACTIVE_WINDOW", 0); flip = 0
    def activate(win):
        e = CM(33, 0, 1, d2.d.value, win, act, 32, (C.c_long * 5)(2, 0, 0, 0, 0))
        d2.x.XSendEvent(d2.d, d2.root, 0, C.c_long(1 << 20 | 1 << 19), C.byref(e))
    def go(X, Y):
        e = CM(33, 0, 1, d2.d.value, main, at, 32, (C.c_long * 5)(10 | 3 << 8 | 2 << 12, int(X), int(Y), 0, 0))
        d2.x.XSendEvent(d2.d, d2.root, 0, C.c_long(1 << 20 | 1 << 19), C.byref(e)); d2.x.XFlush(d2.d)
    while (t := time.perf_counter() - t0) < secs:
        if MODE == "raise" and int(t * 4) != flip:
            flip = int(t * 4); activate(main if flip % 2 else int(os.environ["OTHER"], 16))
        go(bx + (r * math.sin(t * 9) if MODE != "edge" else -(p0.x + 200) * (1 - math.cos(t * 6)) / 2), by + 10 * (1 - math.cos(t * 9))); time.sleep(.007)
    go(bx, by)
threading.Thread(target=events).start(); time.sleep(.2); m = threading.Thread(target=mover); m.start()
W, H = min(p0.width, 300), 20; base = None; n = 0; dark = []; worst = (0, None); seen = (a0.x + off[0], a0.y + off[1], 0); moves = 0; at = []
while m.is_alive():
    a = k.attr(fr)
    if not a: break
    X, Y = a.x + off[0], a.y + off[1]
    if MODE == "passive":
        if (X, Y) != seen[:2]: seen = X, Y, time.perf_counter(); moves += 1
        if time.perf_counter() - seen[2] > 1 or not moves: time.sleep(.01); continue
    if X + W > 3440 or Y < 0 or Y + H > 1440 or X + W < 40: continue
    X2 = max(X, 0); w2 = X + W - X2
    p = x.XGetImage(k.d, k.root, X2, Y, w2, H, C.c_ulong(0xffffffff), 2)
    if not p: continue
    b = C.string_at(C.cast(p, C.POINTER(Im)).contents.data, w2 * H * 4); x.XDestroyImage(C.c_void_p(p)); t = time.perf_counter(); n += 1
    z = b[1::4].translate(LUT).count(1) / (w2 * H)
    if base is None: base = z
    q = k.attr(panel); at.append((t, z, q.x - X, q.y - Y))
    if z > .3: dark.append((t, round(z, 2))); os.environ.get("SAVE") and len(dark) < 13 and Image.frombuffer("RGB", (w2, H), b, "raw", "BGRX", 0, 1).save(os.environ["SAVE"] + f"-{len(dark):02d}.png")
    if z > worst[0]: worst = (z, b, w2)
stop = True
print(f"{n} looks, dark share normally {base:.3f}, worst {worst[0]:.3f}, dark looks {len(dark)}")
kinds = {}
for _, s in log: kinds[s] = kinds.get(s, 0) + 1
print("panel events:", kinds)
gaps = []       # looks in a row with the header gone: start, length, how far the panel itself was from its place
for t, z, dx, dy in at:
    if z > .3:
        if gaps and t - gaps[-1][1] < .01: gaps[-1][1] = t; gaps[-1][2] = max(gaps[-1][2], abs(dx) + abs(dy))
        else: gaps.append([t, t, abs(dx) + abs(dy)])
print(f"header gone {len(gaps)} times; ms long / px the panel was off:", [(round((b - a) * 1000), o) for a, b, o in gaps][:20])
late = [abs(dx) + abs(dy) for _, _, dx, dy in at]
print("panel out of place in", sum(l > 12 for l in late), "looks, worst", max(late, default=0), "px")
if out and worst[1]: Image.frombuffer("RGB", (worst[2], H), worst[1], "raw", "BGRX", 0, 1).save(out)
