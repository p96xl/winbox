"""Runs INSIDE the sandbox, in Proton's container (one per box). Takes launch requests from the host over a socket, so
several programs can share one box (and one wineserver, which is what keeps the
registry consistent). Exits, ending the sandbox, once every Windows program is gone."""
import json, os, re, shutil, socket, subprocess, sys, threading, time

HOME = "/home/winbox"
PREFIX = HOME + "/prefix"
SOCK = "/home/winbox/.winbox/agent.sock"
PROTON = os.environ.pop("WINBOX_PROTON")
IDLE = 3
lock = threading.Lock()
active = 0
last_busy = time.time()


if os.path.exists("/opt/winbox/steady.so"):
    os.environ["LD_PRELOAD"] = ":".join(filter(None, [os.environ.get("LD_PRELOAD"), "/opt/winbox/steady.so"]))
os.environ["PATH"] = "/opt/winbox/bin:" + os.environ["PATH"]     # our xdg-open
PLAIN = not os.path.exists(PROTON + "/proton")      # a plain Wine build instead of Proton
if PLAIN:
    os.environ.update(WINEPREFIX=PREFIX + "/pfx", WINEDEBUG=os.environ.get("WINEDEBUG", "fixme-all"),
                      PATH="/opt/winbox/bin:" + PROTON + "/bin:" + os.environ["PATH"])
    if os.path.isdir(PROTON + "/dxvk"):
        os.environ.setdefault("WINEDLLOVERRIDES", "d3d9,d3d10core,d3d11,dxgi=n,b;winemenubuilder.exe=d")


def proton(verb, args, cwd=HOME):
    cmd = [PROTON + "/bin/wine", *args] if PLAIN else [PROTON + "/proton", verb, *args]
    return subprocess.Popen(cmd, cwd=cwd, stdin=subprocess.DEVNULL)


def install_dxvk():
    """Direct3D through Vulkan. Proton brings its own; plain Wine needs it copied in."""
    for src, dst in (("x86_64-windows", "system32"), ("i386-windows", "syswow64")):
        for dll in ("d3d9", "d3d10core", "d3d11", "dxgi"):
            f = f"{PROTON}/dxvk/{src}/{dll}.dll"
            if os.path.exists(f):
                shutil.copyfile(f, f"{PREFIX}/pfx/drive_c/windows/{dst}/{dll}.dll")


def wineserver_alive():
    for pid in filter(str.isdigit, os.listdir("/proc")):
        try:
            with open(f"/proc/{pid}/comm") as f:
                if f.read().startswith("wineserver"):
                    return True
        except OSError:
            pass
    return False


def end_windows():
    """The clean way to end everything: wineserver saves the registry, then exits."""
    ws = PROTON + ("/bin/wineserver" if PLAIN else "/files/bin/wineserver")
    subprocess.run([ws, "-k"], env={**os.environ, "WINEPREFIX": PREFIX + "/pfx"}, timeout=10)


prep = threading.Lock()
booted = False


def prepare():
    """Create the Windows folder/registry on first use, and the W: shared drive."""
    with prep:
        dos = PREFIX + "/pfx/dosdevices"
        if not os.path.exists(HOME + "/.ready"):
            old = os.environ.get("WINEDLLOVERRIDES")
            if PLAIN:       # plain Wine would stop and ask about optional downloads (Mono, Gecko)
                os.environ["WINEDLLOVERRIDES"] = "mscoree,mshtml=;winemenubuilder.exe=d"
            code = proton("waitforexitandrun", ["cmd", "/c", "exit"]).wait()
            if PLAIN:
                os.environ.pop("WINEDLLOVERRIDES")
                if old:
                    os.environ["WINEDLLOVERRIDES"] = old
            if code or not os.path.isdir(dos):
                raise RuntimeError(f"Windows setup failed (code {code})")
            if PLAIN:
                install_dxvk()
            open(HOME + "/.ready", "w").close()
        if not os.path.lexists(dos + "/w:"):
            os.symlink(HOME + "/Shared", dos + "/w:")
        # H: is the user's own files, when the sandbox may see them.
        if os.path.isdir(HOME + "/Linux") and os.listdir(HOME + "/Linux"):
            if not os.path.lexists(dos + "/h:"):
                os.symlink(HOME + "/Linux", dos + "/h:")
        elif os.path.islink(dos + "/h:") and os.readlink(dos + "/h:") == HOME + "/Linux":
            os.unlink(dos + "/h:")
        global booted
        if not booted:
            # Windows raises BootId at every start; Wine never does. Programs using Boost.Interprocess
            # (Fusion's sign-in) otherwise trip over state left behind by the previous run.
            proton("run", ["reg", "add", r"HKLM\System\CurrentControlSet\Control\Session Manager\Memory Management"
                           r"\PrefetchParameters", "/v", "BootId", "/t", "REG_DWORD", "/d",
                           str(int(time.time()) - 1700000000), "/f"]).wait()
            booted = True


def link_command(url):
    """What Windows would run for a link like adskidmgr:/... Looked up here because Wine's own
    lookup misses handlers registered for one user only (HKCU)."""
    key = "\\Software\\Classes\\" + url.split(":")[0] + "\\shell\\open\\command"
    for root in ("HKCU", "HKLM"):
        exe = [PROTON + "/bin/wine"] if PLAIN else [PROTON + "/proton", "runinprefix"]
        out = subprocess.run([*exe, "reg", "query", root + key, "/ve"], capture_output=True, text=True, errors="replace",
                             stdin=subprocess.DEVNULL).stdout
        m = re.search(r"REG_(?:EXPAND_)?SZ\s+(\S.*?)\s*$", out, re.M)
        if m:
            words = [a or b for a, b in re.findall(r'"([^"]*)"|(\S+)', m[1])]
            return [url if w in ("%1", "%L", "%l") else w for w in words]
    raise RuntimeError("Nothing in this sandbox handles that kind of link")


def serve(conn):
    global active, last_busy
    with conn:
        def say(**kw):
            try:
                conn.sendall((json.dumps(kw) + "\n").encode())
            except OSError:
                pass
        req = {}
        try:
            req = json.loads(conn.makefile().readline())
            if req.get("busy"):
                say(status="busy", count=active - 1)
                return
            if req.get("quit"):
                end_windows()
                say(status="quit")
                return
            prepare()
            args = link_command(req["link"]) if "link" in req else req["args"]
            p = proton("run", args, req.get("cwd") or HOME)
            say(status="started")
            say(status="exit", code=p.wait())
        except Exception as e:
            say(status="error", message=str(e))
        finally:
            with lock:
                active -= 1
                if not req.get("busy"):
                    last_busy = time.time()


def main():
    global active, last_busy
    os.makedirs(PREFIX + "/pfx" if PLAIN else PREFIX, exist_ok=True)
    os.makedirs(HOME + "/.steam", exist_ok=True)
    if sys.argv[1:] == ["setup"]:       # only get Windows ready, see core.py
        prepare()
        end_windows()
        end = time.time() + 15
        while wineserver_alive() and time.time() < end:
            time.sleep(0.1)
        return
    s = socket.socket(socket.AF_UNIX)
    s.bind(SOCK)
    s.listen(8)
    s.settimeout(0.5)
    time_limit = time.time() + 30   # nobody ever asked for anything
    used = False
    while True:
        try:
            conn, _ = s.accept()
            conn.settimeout(None)
            used = True
            with lock:
                active += 1
            threading.Thread(target=serve, args=(conn,), daemon=True).start()
            continue
        except TimeoutError:
            pass
        now = time.time()
        with lock:
            busy = active > 0
        if busy or wineserver_alive():
            last_busy = now
        elif (used and now - last_busy > IDLE) or (not used and now > time_limit):
            os.unlink(SOCK)
            return


main()
