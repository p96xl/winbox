"""How far behind do a program's panels lag when its main window moves?
usage: follow_lag.py MAIN_WINDOW_ID PANEL_WINDOW_ID [moves]   (moves the window a little, then back)
       follow_lag.py MAIN PANEL drag            (a smooth 1.6 s drag: how many pixels behind?)"""
import ctypes as C, statistics, sys, time
X = C.CDLL("libX11.so.6"); X.XOpenDisplay.restype = C.c_void_p
d = C.c_void_p(X.XOpenDisplay(None))
X.XDefaultRootWindow.restype = C.c_ulong
root = C.c_ulong(X.XDefaultRootWindow(d))
def pos(w):
    x, y, c = C.c_int(), C.c_int(), C.c_ulong()
    X.XTranslateCoordinates(d, C.c_ulong(w), root, 0, 0, C.byref(x), C.byref(y), C.byref(c))
    return x.value, y.value
main, panel = int(sys.argv[1], 16), int(sys.argv[2], 16)
lags, start = [], pos(main)
off = (pos(panel)[0] - start[0], pos(panel)[1] - start[1])
class CM(C.Structure):
    _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("send", C.c_int), ("display", C.c_void_p), ("window", C.c_ulong),
                ("mtype", C.c_ulong), ("format", C.c_int), ("l", C.c_long * 5), ("pad", C.c_long * 12)]
X.XInternAtom.restype = C.c_ulong
MR = X.XInternAtom(d, b"_NET_MOVERESIZE_WINDOW", 0)
def ev(w, tx):
    # static gravity (10), x only (1<<8), from a pager (2<<12)
    e = CM(33, 0, 1, d.value, w, MR, 32, (C.c_long * 5)(10 | 1 << 8 | 2 << 12, tx, 0, 0, 0))
    X.XSendEvent(d, root, 0, C.c_long(1 << 20 | 1 << 19), C.byref(e)); X.XFlush(d)
if sys.argv[3:] == ["drag"]:
    err, t0, n, sent = [], time.perf_counter(), 0, 0
    while (t := time.perf_counter() - t0) < 1.6:
        if t >= sent * 0.008:       # 125 moves a second, like a mouse; 1000 px/s
            ev(main, start[0] + int(1000 * (t if t < 0.8 else 1.6 - t))); sent += 1
        a = pos(main)[0]; b = pos(panel)[0]
        err.append(abs(b - a - off[0]))
        time.sleep(0.001)
    ev(main, start[0]); t1 = time.perf_counter()
    while time.perf_counter() - t1 < 3 and (pos(main)[0] != start[0] or pos(panel)[0] - pos(main)[0] != off[0]): time.sleep(0.001)
    err.sort()
    print(f"drag: panel behind by median {err[len(err)//2]} px, 95% {err[len(err)*95//100]} px, worst {err[-1]} px; settled {1000*(time.perf_counter()-t1):.0f} ms after")
    sys.exit()
for i in range(int(sys.argv[3]) if len(sys.argv) > 3 else 12):
    want = start[0] + (30 if i % 2 == 0 else 0)
    ev(main, want)
    t0 = time.perf_counter(); moved = None
    while time.perf_counter() - t0 < 1.5:
        m = pos(main)
        if moved is None and m[0] == want: moved = time.perf_counter()
        if moved and pos(panel)[0] - m[0] == off[0]:
            lags.append((time.perf_counter() - moved) * 1000); break
        time.sleep(0.0003)
    time.sleep(0.15)
print(f"{len(lags)} moves, panel late by median {statistics.median(lags):.1f} ms, worst {max(lags):.1f} ms" if lags else "panel never followed", [round(x, 1) for x in lags])
