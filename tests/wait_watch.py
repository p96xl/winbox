"""Is a program slow because it is busy, or because it waits? Asks its main window ten times a second whether it still
answers, and after each click or pause over 0.3 s notes load, open connections and new processes.
Records when a mouse button went down, no positions, keys or screen contents.   usage: wait_watch.py MAIN_ID SUPERVISOR_PID SECONDS"""
import ctypes as C, os, socket, struct, sys, threading, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "../winboxlib")); import windows as w
main, sup, secs = int(sys.argv[1], 16), int(sys.argv[2]), int(sys.argv[3])
T = C.CDLL("libXtst.so.6")
class R8(C.Structure): _fields_ = [("first", C.c_ubyte), ("last", C.c_ubyte)]
class R16(C.Structure): _fields_ = [("first", C.c_ushort), ("last", C.c_ushort)]
class Ext(C.Structure): _fields_ = [("major", R8), ("minor", R16)]
class Range(C.Structure):
    _fields_ = [("a", R8), ("b", R8), ("c", Ext), ("d", Ext), ("e", R8), ("device", R8), ("f", R8), ("g", C.c_int), ("h", C.c_int)]
class Data(C.Structure):
    _fields_ = [("id", C.c_ulong), ("time", C.c_ulong), ("seq", C.c_ulong), ("category", C.c_int), ("sw", C.c_int), ("data", C.POINTER(C.c_ubyte)), ("len", C.c_ulong)]
class Msg(C.Structure):
    _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("send", C.c_int), ("d", C.c_void_p), ("window", C.c_ulong), ("what", C.c_ulong), ("fmt", C.c_int), ("l", C.c_long * 5), ("pad", C.c_long * 12)]
T.XRecordAllocRange.restype = C.POINTER(Range); T.XRecordCreateContext.restype = C.c_ulong
ctl, dat, k = w.Desk(), w.Desk(), w.Desk(); r = T.XRecordAllocRange(); r[0].device = R8(4, 4)
ctx = T.XRecordCreateContext(ctl.d, 0, (C.c_ulong * 1)(3), 1, (C.POINTER(Range) * 1)(r), 1); ctl.x.XSync(ctl.d, 0)
clicks = []
def cb(_, p):
    if p[0].category == 0 and p[0].len and p[0].data[0] & 127 == 4 and p[0].data[1] == 1: clicks.append(time.time())
    T.XRecordFreeData(p)
CB = C.CFUNCTYPE(None, C.c_void_p, C.POINTER(Data))(cb)
threading.Thread(target=lambda: T.XRecordEnableContext(dat.d, C.c_ulong(ctx), CB, None), daemon=True).start()
box = w.Box(k, sup); k.x.XSelectInput(k.d, k.root, C.c_long(1 << 19)); PING, PROTO = k.atom("_NET_WM_PING"), k.atom("WM_PROTOCOLS")
hz = os.sysconf("SC_CLK_TCK"); t0 = time.time(); say = lambda *a: print(time.strftime("%H:%M:%S") + ".%03d" % (time.time() % 1 * 1000), *a, flush=True)
def procs():
    kids, info = {}, {}
    for d in filter(str.isdigit, os.listdir("/proc")):
        try: q = open(f"/proc/{d}/stat").read()
        except OSError: continue
        f = q.rsplit(")", 1)[1].split(); kids.setdefault(int(f[1]), []).append(int(d)); info[int(d)] = (q[q.index("(") + 1:q.rindex(")")], int(f[11]) + int(f[12]))
    todo, out = [sup], {}
    while todo:
        n = todo.pop(); todo += kids.get(n, [])
        if n in info: out[n] = info[n]
    return out
pid = k.pid(main)
def conns():
    out = []
    try:
        for l in open(f"/proc/{pid}/net/tcp").read().splitlines()[1:]:
            f = l.split(); a, p = f[2].split(":")
            if f[3] in ("02", "01"): out.append(("CONNECTING " if f[3] == "02" else "") + socket.inet_ntoa(struct.pack("<I", int(a, 16))) + ":%d" % int(p, 16))
    except OSError: pass
    return out
def waits():
    try: return open(f"/proc/{pid}/task/{pid}/wchan").read(), open(f"/proc/{pid}/task/{pid}/stat").read().rsplit(")", 1)[1].split()[0]
    except OSError: return "gone"
def report(why):
    global base, bt
    u, dt = procs(), max(.05, time.time() - bt)
    busy = sorted(((v[1] - base.get(p, v)[1]) / hz / dt * 100, v[0]) for p, v in u.items())[::-1][:4]
    say(why, "| load", ["%s %d%%" % (n, c) for c, n in busy if c >= 3], "| new processes", [v[0] for p, v in u.items() if p not in base], "| main thread", waits(),
        "| new connections", sorted(set(conns()) - known) or "-", "| connecting", [c for c in conns() if c.startswith("CONN")] or "-")
    known.update(c for c in conns()); base, bt = u, time.time()
base, bt, known = procs(), time.time(), set(conns()); wins = set(k.prop(k.root.value, "_NET_CLIENT_LIST")); sent = {}; n = 0; stuck = 0; seen = 0; nextp = 0; follow = []; e = w.Event()
say("watching")
while time.time() - t0 < secs and os.path.exists(f"/proc/{sup}"):
    now = time.time()
    while k.x.XPending(k.d):
        k.x.XNextEvent(k.d, C.byref(e))
        if e.type == 33:
            m = C.cast(C.byref(e), C.POINTER(Msg)).contents
            if m.what == PROTO and m.l[0] == PING and m.l[1] in sent:
                took = now - sent.pop(m.l[1])
                if took > .3: report(f"ANSWERED AGAIN after {took:.1f} s"); stuck = 0
    if now >= nextp:
        nextp = now + .1
        if len(sent) < 1:
            n += 1; m = Msg(33, 0, 1, k.d, main, PROTO, 32, (C.c_long * 5)(PING, n, main, 0, 0)); k.x.XSendEvent(k.d, C.c_ulong(main), 0, C.c_long(0), C.byref(m)); k.x.XFlush(k.d); sent[n] = now
        elif now - min(sent.values()) > .3 + stuck: report(f"no answer for {now - min(sent.values()):.1f} s"); stuck += 1 if stuck else .7
        cur = set(k.prop(k.root.value, "_NET_CLIENT_LIST"))
        for x in cur - wins:
            box.known.clear()
            if box.owns(x):
                p = C.c_char_p(); k.x.XFetchName(k.d, C.c_ulong(x), C.byref(p)); report(f"WINDOW '{(p.value or b'').decode()[:40]}' opened, {now - clicks[-1]:.1f} s after the last click" if clicks else "WINDOW opened")
        wins = cur
        while seen < len(clicks):
            if box.owns((k.prop(k.root.value, "_NET_ACTIVE_WINDOW", 1) + [0])[0]): report("click"); follow = [now + x for x in (.5, 1, 2, 4, 7)]
            seen += 1
        while follow and now >= follow[0]: follow.pop(0); report("  later")
    time.sleep(.01)
say("done"); os._exit(0)
