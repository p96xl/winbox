"""Records what a program paints into its main window while that window is dragged (needs libXtst).
usage: xpaint.py MAIN_ID [seconds]     prints each kind of copy/put with its target position"""
import ctypes as C, struct, sys, os, threading, time, subprocess, collections
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "../winboxlib")); import windows as w
T = C.CDLL("libXtst.so.6"); main = int(sys.argv[1], 16); secs = float(sys.argv[2]) if len(sys.argv) > 2 else 2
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
r = T.XRecordAllocRange(); r[0].core_requests = R8(61, 72)
cl = (C.c_ulong * 1)(3); rs = (C.POINTER(Range) * 1)(r)
ctx = T.XRecordCreateContext(ctl.d, 0, cl, 1, rs, 1); ctl.x.XSync(ctl.d, 0)
ops = []
def cb(_, p):
    d = p[0]
    if d.category == 1 and d.len:
        b = C.string_at(d.data, min(d.len * 4, 64)); t = time.perf_counter()
        if b[0] == 62: s, dst, gc, sx, sy, dx, dy, W, H = struct.unpack_from("<IIIhhhhHH", b, 4); ops.append((t, "copy", s, dst, sx, sy, dx, dy, W, H))
        elif b[0] == 72: dst, gc, W, H, dx, dy = struct.unpack_from("<IIHHhh", b, 4); ops.append((t, "put", 0, dst, 0, 0, dx, dy, W, H))
    T.XRecordFreeData(p)
CB = C.CFUNCTYPE(None, C.c_void_p, C.POINTER(Data))(cb)
threading.Thread(target=lambda: T.XRecordEnableContext(dat.d, C.c_ulong(ctx), CB, None), daemon=True).start(); time.sleep(.4)
ops.clear(); t0 = time.perf_counter()
subprocess.run([sys.executable, os.path.join(os.path.dirname(__file__), "follow_lag.py"), hex(main), hex(main), "drag"], stdout=subprocess.DEVNULL); time.sleep(.5)
T.XRecordDisableContext(ctl.d, C.c_ulong(ctx)); time.sleep(.2)
n = collections.Counter(o[1:2] + o[3:4] + o[8:] for o in ops); print("paints by kind, target, size:")
for k, c in n.most_common(14): print("  ", c, k[0], hex(k[1]), "%dx%d" % k[2:], "at", collections.Counter(o[6:8] for o in ops if o[1:2] + o[3:4] + o[8:] == k).most_common(8))
print("time line of paints into the main window:")
for o in [o for o in ops if o[3] == main][:45]: print("  %6.0f ms %s from %x (%d,%d) to (%d,%d) %dx%d" % ((o[0] - t0) * 1000, o[1], o[2], *o[4:]))
sys.stdout.flush(); os._exit(0)
