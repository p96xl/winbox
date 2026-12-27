"""Which code is a hung program's main thread waiting in? Watches a process and, whenever its main thread sleeps in one place
for over 2 s without using the processor, lists the modules whose return addresses are on its stack.
Only reads /proc; never stops or changes the process.   usage: stuck_where.py PID SECONDS [now]"""
import bisect, os, struct, sys, time
pid, secs, now = int(sys.argv[1]), int(sys.argv[2]), "now" in sys.argv
def maps():
    out, last = [], ("?", 0)
    for l in open(f"/proc/{pid}/maps"):
        f = l.split(None, 5); a, b = (int(x, 16) for x in f[0].split("-")); name = f[5].strip().split("/")[-1] if len(f) > 5 else ""
        if name and not name.startswith("["):
            if name != last[0]: last = (name, a)
        elif a - last[1] > 0x18000000: last = ("?", 0)
        out.append((a, b, f[1], *last))
    return out
def cpu():
    f = open(f"/proc/{pid}/task/{pid}/stat").read().rsplit(")", 1)[1].split(); return int(f[11]) + int(f[12])
def stack():
    f = open(f"/proc/{pid}/task/{pid}/syscall").read().split()
    if f[0] == "running": return None
    m = maps(); starts = [x[0] for x in m]; out = []
    def at(v):
        i = bisect.bisect_right(starts, v) - 1
        return m[i] if i >= 0 and v < m[i][1] else None
    with open(f"/proc/{pid}/mem", "rb", 0) as mem:
        def read(a, n):
            try: mem.seek(a); return mem.read(n)
            except (OSError, ValueError, OverflowError): return b""
        def calls(sp, n):
            r = at(sp)
            if not r: return []
            d = read(sp, min(n, r[1] - sp)); got = []
            for v in struct.unpack(f"<{len(d) // 8}Q", d[:len(d) // 8 * 8]):
                q = at(v)
                if q and "x" in q[2]:
                    c = read(v - 7, 7)          # keep it only if a call instruction ends right there
                    if len(c) == 7 and (c[2] == 0xe8 or c[1] == 0xff or c[5] == 0xff or c[4] == 0xff or c[0] == 0xff or c[3] == 0xff): got.append(f"{q[3]}+{v - q[4]:x}")
            return got
        sp = int(f[-2], 16); unix, out = calls(sp, 1 << 13), []
        # Wine runs system calls on a second stack; the Windows one is found through the saved stack pointer.
        r = at(sp); d = read(sp, min(1 << 16, r[1] - sp)) if r else b""; seen = {r[0]} if r else set()
        for v in struct.unpack(f"<{len(d) // 8}Q", d[:len(d) // 8 * 8]):
            q = at(v)
            if q and "w" in q[2] and q[0] not in seen and v % 8 == 0 and q[1] - v > 256:
                seen.add(q[0]); c = calls(v, 1 << 15)
                if len(c) > 12: out += ["--- Windows side"] + c[:200]
    return f[0], out + ["--- Linux side"] + unix[:40]
def show(why):
    s = stack(); print(time.strftime("%H:%M:%S"), why, "syscall", s and s[0], flush=True)
    if s:
        last = None
        for x in s[1]:
            if x != last: print("    ", x)
            last = x
    sys.stdout.flush()
if now: show("now"); sys.exit()
end = time.time() + secs; idle = time.time(); c = cpu(); shown = 0
print("watching", flush=True)
while time.time() < end and os.path.exists(f"/proc/{pid}"):
    time.sleep(.2); t = time.time(); n = cpu()
    # A healthy Fusion is woken many times a second, so a main thread using no time at all is stuck.
    if n != c: c, idle = n, t; continue
    if t - idle > 2 and t - shown > 4: shown = t; show(f"quiet for {t - idle:.1f} s,")
