"""Waits and watches while a person works. Reports when the main window comes above the active window of
another program, with the clicks and requests before it, and what the box was busy with when a window of it opens.
Records mouse buttons, no keys and no screen contents.   usage: person_watch.py MAIN_ID SUPERVISOR_PID SECONDS"""
import ctypes as C, struct, sys, os, threading, time, subprocess, collections
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "../winboxlib")); import windows as w
T = C.CDLL("libXtst.so.6"); main, other, sup, secs = int(sys.argv[1], 16), 0, int(sys.argv[2]), int(sys.argv[3])
class R8(C.Structure): _fields_ = [("first", C.c_ubyte), ("last", C.c_ubyte)]
class R16(C.Structure): _fields_ = [("first", C.c_ushort), ("last", C.c_ushort)]
class Ext(C.Structure): _fields_ = [("major", R8), ("minor", R16)]
class Range(C.Structure):
    _fields_ = [("core_requests", R8), ("core_replies", R8), ("ext_requests", Ext), ("ext_replies", Ext), ("delivered_events", R8),
                ("device_events", R8), ("errors", R8), ("client_started", C.c_int), ("client_died", C.c_int)]
class Data(C.Structure):
    _fields_ = [("id_base", C.c_ulong), ("server_time", C.c_ulong), ("client_seq", C.c_ulong), ("category", C.c_int), ("swapped", C.c_int),
                ("data", C.POINTER(C.c_ubyte)), ("len", C.c_ulong)]
T.XRecordAllocRange.restype = C.POINTER(Range); T.XRecordCreateContext.restype = C.c_ulong
ctl, dat = w.Desk(), w.Desk(); ctl.x.XSynchronize(ctl.d, 1)
r = T.XRecordAllocRange(); r[0].core_requests = R8(1, 42); r[0].device_events = R8(4, 5)
cl = (C.c_ulong * 1)(3); rs = (C.POINTER(Range) * 1)(r)
ctx = T.XRecordCreateContext(ctl.d, 0, cl, 1, rs, 1); ctl.x.XSync(ctl.d, 0)
ops = []
ctl.x.XGetAtomName.restype = C.c_char_p; names = {}
def cb(_, p):
    d = p[0]
    if d.category == 1 and d.len:
        b = C.string_at(d.data, min(d.len * 4, 64)); t = time.perf_counter()
        if b[0] == 12:
            win, mask = struct.unpack_from("<IH", b, 4)
            if mask & 0x60: ops.append((t, d.id_base, "configure", win, "mask %02x values %s" % (mask, [hex(v) for v in struct.unpack_from("<%dI" % bin(mask).count("1"), b, 12)])))
        elif b[0] == 18:
            win, prop = struct.unpack_from("<II", b, 4)
            ops.append((t, d.id_base, "property", win, ("p", prop, [hex(v) for v in struct.unpack_from("<4I", b.ljust(64, b"\0"), 20)])))
        elif b[0] in (2, 4, 7, 8, 9, 10, 26, 28): ops.append((t, d.id_base, {2: "attributes", 4: "destroy", 7: "reparent", 8: "map", 9: "mapsub", 10: "unmap", 26: "grab", 28: "grabbutton"}[b[0]], struct.unpack_from("<I", b, 4)[0], ""))
        elif b[0] == 42: ops.append((t, d.id_base, "focus", struct.unpack_from("<I", b, 4)[0], ""))
        elif b[0] == 25 and b[12] & 127 == 33: ops.append((t, d.id_base, "message", struct.unpack_from("<I", b, 16)[0], struct.unpack_from("<I5I", b, 20)))
    elif d.category == 0 and d.len and C.string_at(d.data, 2)[0] & 127 in (4, 5):
        b = C.string_at(d.data, 32); x, y = struct.unpack_from("<hh", b, 20); ops.append((time.perf_counter(), 0, "MOUSE BUTTON " + ("down" if b[0] & 127 == 4 else "up"), b[1], (x, y)))
    T.XRecordFreeData(p)
CB = C.CFUNCTYPE(None, C.c_void_p, C.POINTER(Data))(cb)
threading.Thread(target=lambda: T.XRecordEnableContext(dat.d, C.c_ulong(ctx), CB, None), daemon=True).start(); time.sleep(.4)
k = w.Desk(); box = w.Box(k, sup); root = k.root.value
def name(a):
    if a not in names: names[a] = (ctl.x.XGetAtomName(ctl.d, C.c_ulong(a)) or b"?").decode()
    return names[a]
def title(x):
    p = C.c_char_p(); k.x.XFetchName(k.d, C.c_ulong(x), C.byref(p)); return (p.value or b"").decode("utf-8", "replace")[:50]
def usage():
    kids, cpu = {}, {}
    for d in os.listdir("/proc"):
        if d.isdigit():
            try: q = open(f"/proc/{d}/stat").read()
            except OSError: continue
            f = q.rsplit(")", 1)[1].split(); kids.setdefault(int(f[1]), []).append(int(d)); cpu[int(d)] = (q[q.index("(") + 1:q.rindex(")")], int(f[11]) + int(f[12]), f[0])
    todo, out = [sup], {}
    while todo:
        n = todo.pop(); todo += kids.get(n, [])
        if n in cpu: out[n] = cpu[n]
    return out
seen = set(k.prop(root, "_NET_CLIENT_LIST")); last = usage(); hist = collections.deque(maxlen=40); wrong = False; end = time.time() + secs; tick = 0; stamp = lambda: time.strftime("%H:%M:%S")
print(stamp(), "watching", flush=True)
while time.time() < end and os.path.exists(f"/proc/{sup}"):
    time.sleep(.05); tick += 1; now = time.perf_counter()
    while len(ops) > 3000: ops.pop(0)
    order = k.prop(root, "_NET_CLIENT_LIST_STACKING"); act = (k.prop(root, "_NET_ACTIVE_WINDOW", 1) + [0])[0]
    a = k.attr(act) if act else None
    bad = act in order and main in order and act != main and order.index(main) > order.index(act) and not box.owns(act) and a and a.map_state == 2
    if bad and not wrong:
        print(stamp(), "MAIN is above the active window:", title(act))
        for t, c, what, win, more in [o for o in list(ops) if now - o[0] < 3]:
            if what == "message":
                if "FRAME" in name(more[0]): continue
                more = name(more[0]) + " " + str([hex(v) for v in more[1:4]])
            if what == "property": more = name(more[1])
            if c == 0 or c >> 21 in (main >> 21, 0x4800000 >> 21, 0x2600000 >> 21) and what in ("message", "configure", "focus", "map", "unmap"):
                print("   %6.0f ms client %x %s %x %s" % ((t - now) * 1000, c, what, win, more))
        sys.stdout.flush()
    wrong = bad
    if tick % 5 == 0:
        u = usage(); hist.append((now, sorted(((v[1] - last.get(p, v)[1], v[0], p, v[2]) for p, v in u.items()), reverse=True)[:4])); last = u
        for x in set(k.prop(root, "_NET_CLIENT_LIST")) - seen:
            seen.add(x)
            if box.owns(x):
                print(stamp(), "new window:", title(x)); clicks = [round(now - o[0], 2) for o in list(ops) if o[2] == "MOUSE BUTTON down" and now - o[0] < 15]; print("   clicks, seconds before:", clicks)
                for t, busy in list(hist)[-32:]: print("   %5.1f s" % (t - now), [(n, "%d%%" % (c * 4), st) for c, n, p, st in busy if c])
                sys.stdout.flush(); after = now
    if "after" in dir() and 6 < now - after < 6.3:
        print("   the 6 s after it:"); [print("   %5.1f s" % (t - after), [(n, "%d%%" % (c * 4), st) for c, n, p, st in busy if c]) for t, busy in hist if t > after]; sys.stdout.flush(); after = 0
print(stamp(), "done"); sys.stdout.flush(); os._exit(0)
