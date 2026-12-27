"""Who changes the window order? Switches between two windows and records every raise, focus and activate request.
usage: xraise.py MAIN_ID OTHER_ID"""
import ctypes as C, struct, sys, os, threading, time, subprocess, collections
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "../winboxlib")); import windows as w
T = C.CDLL("libXtst.so.6"); main, other = int(sys.argv[1], 16), int(sys.argv[2], 16)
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
k = w.Desk(); fr = {k.frame(main): "MAIN", k.frame(other): "OTHER"}
top = lambda: [fr[x] for x in k.tree(k.root.value)[1] if x in fr][-1]
def name(a):
    if a not in names: names[a] = (ctl.x.XGetAtomName(ctl.d, C.c_ulong(a)) or b"?").decode()
    return names[a]
hits = 0; end = time.time() + 40; i = -1
while time.time() < end and hits < 3:
    i += 1; ops.clear(); t0 = time.perf_counter()
    subprocess.run(["wmctrl", "-ia", hex(main)]); time.sleep((.02, .06, .12, .2, .35, .5, .8, 1.2)[i % 8]); t1 = time.perf_counter()
    subprocess.run(["wmctrl", "-ia", hex(other)]); time.sleep(.2); a = top(); time.sleep(.6); b = top(); hits += b == "MAIN"
    if b == "MAIN": print(f"switch {i}: came back on top; the other window was picked at {(t1 - t0) * 1000:.0f} ms")
    base = main & ~0x1fffff
    if b == "MAIN":
        for t, c, what, win, more in [o for o in list(ops) if o[0] > t1 and not (o[2] == "message" and "FRAME" in name(o[4][0])) and (o[1] >> 21 in (main >> 21, 0x4800000 >> 21, 0x2600000 >> 21) or not o[1])][:60]:
            if what == "message": more = name(more[0]) + " " + str([hex(v) for v in more[1:4]])
            if what == "property": more = name(more[1]) + " " + str(more[2])
            print("   %5.0f ms client %x %s %x %s" % ((t - t0) * 1000, c, what, win, more))
print(f"{hits} of {i + 1} switches went wrong"); sys.stdout.flush(); os._exit(0)
