import contextlib, ctypes, fcntl, filecmp, json, os, re, shutil, signal, socket, subprocess, sys, tempfile, time
from pathlib import Path

LIB = Path(__file__).resolve().parent
DATA = Path(os.environ.get("WINBOX_DATA") or Path.home() / ".local/share/winbox")
SHARED = Path(os.environ.get("WINBOX_SHARED") or Path.home() / "WinApps")
BOXES = DATA / "boxes"
RUNTIME = DATA / "runtime/.local/share"
PROTONS = RUNTIME / "Steam/compatibilitytools.d"
RUNNERS = DATA / "runners"      # plain Wine builds: a folder with bin/wine, optionally dxvk/
PASTA = DATA / "tools/passt/usr/bin/pasta"
DNS = "169.254.1.53"
HOST = "169.254.1.1"    # pasta maps its gateway to this computer's localhost; src/inside.cpp blocks it
NETWORKS = {"internet": "Internet only (home network blocked)", "off": "No network", "full": "Internet and home network"}
FILES = {"shared": "Only its own shared folder", "folders": "My Documents, Downloads, Pictures...", "home": "My home folder"}
FILES_HINT = {"shared": "Programs can't see your other files.",
              "folders": "Programs can read, change and delete files in these folders.",
              "home": "Programs can read, change and delete nearly everything you have. Hidden files stay hidden."}
USER_HOME = Path(os.environ.get("WINBOX_HOME") or Path.home())
DEFAULTS = {"network": "internet", "files": "shared", "sound": True, "proton": None, "browser": "ask", "browser_sites": [], "links": [], "linger": False, "env": {}, "temporary": False}
TYPES = (".exe", ".msi", ".bat", ".cmd")
H = "/home/winbox"
QUIET = int(os.environ.get("WINBOX_QUIET", 60))     # seconds; tests use less

LIBC = ctypes.CDLL(None)


class WinboxError(Exception):
    pass


def ready():
    return PASTA.exists() and (RUNTIME / "umu/steamrt4/_v2-entry-point").exists() and any(PROTONS.glob("*/proton"))


def newest_proton():
    key = lambda p: [int(n) for n in re.findall(r"\d+", p.parent.name)]
    found = sorted(PROTONS.glob("*/proton"), key=key)
    if not found:
        raise WinboxError("Proton is not installed yet. Run: winbox setup")
    return found[-1].parent.name


def runner_dir(name):
    """A Proton, or a plain Wine build, by name."""
    if re.fullmatch(r"[\w.+-]+", name):
        for d, f in ((PROTONS / name, "proton"), (RUNNERS / name, "bin/wine")):
            if (d / f).exists():
                return d
    raise WinboxError(f"No such Proton or Wine version: {name}")


def runners():
    """Every Proton and plain Wine build that can run a box, newest Proton first."""
    key = lambda n: [int(x) for x in re.findall(r"\d+", n)]
    return sorted((p.parent.name for p in PROTONS.glob("*/proton")), key=key, reverse=True) + \
        sorted((p.parent.parent.name for p in RUNNERS.glob("*/bin/wine")), key=key, reverse=True)


def write_json(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2) + "\n")
    tmp.replace(path)


class Box:
    def __init__(self, name):
        if not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,30}", name):
            raise WinboxError("Sandbox names use lowercase letters, numbers and dashes (31 at most).")
        self.name, self.dir = name, BOXES / name
        self.home, self.run = self.dir / "home", self.dir / "run"
        self.shared = SHARED / name
        self.log = self.dir / "last.log"

    @property
    def exists(self):
        return (self.dir / "config.json").exists()

    def need(self):
        if not self.exists:
            raise WinboxError(f"There is no sandbox called '{self.name}'.")
        return self

    @property
    def config(self):
        return {**DEFAULTS, **json.loads((self.dir / "config.json").read_text())}

    def configure(self, **kw):
        c = {**(self.config if self.exists else DEFAULTS), **kw}
        if c["network"] not in NETWORKS:
            raise WinboxError("network must be one of: " + ", ".join(NETWORKS))
        if c["files"] not in FILES:
            raise WinboxError("files must be one of: " + ", ".join(FILES))
        if c["proton"]:
            runner_dir(c["proton"])
        write_json(self.dir / "config.json", c)

    def create(self, **kw):
        if self.exists:
            raise WinboxError(f"A sandbox called '{self.name}' already exists.")
        for d in (self.home, self.run):
            d.mkdir(parents=True, exist_ok=True)
        os.chmod(self.dir, 0o700)
        # Pin Proton, so installing a newer one never changes a box that works.
        self.configure(**{"proton": newest_proton(), **kw})
        return self

    @property
    def apps(self):
        f = self.dir / "apps.json"
        return json.loads(f.read_text()) if f.exists() else {}

    @contextlib.contextmanager
    def stopped(self, wait=0):
        """Hold the box's lifetime lock: proves it is not running and keeps it that way."""
        with open(self.dir / "alive.lock", "w") as f:
            end = time.time() + wait
            while True:
                try:
                    fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    break
                except BlockingIOError:
                    if time.time() >= end:
                        raise WinboxError(f"Sandbox '{self.name}' is running. Close its programs first.")
                    time.sleep(0.2)
            yield f

    @property
    def running(self):
        try:
            with self.stopped():
                return False
        except WinboxError:
            return True

    def snapshots(self):
        return sorted((self.dir / "snapshots").glob("*"))

    def snapshot(self, label=""):
        with self.stopped(5):
            return self._snapshot(label)

    def _snapshot(self, label=""):
        d = self.dir / "snapshots"
        d.mkdir(exist_ok=True)
        dest = d / (time.strftime("%Y%m%d-%H%M%S") + label)
        part = self.dir / "snapshot.part"
        if part.exists():
            shutil.rmtree(part)
        subprocess.run(["cp", "-a", "--reflink=auto", self.home, part], check=True)
        part.rename(dest)
        return dest

    def undo(self):
        with self.stopped(5):
            snaps = [s for s in self.snapshots() if not s.name.endswith("-before-undo")]
            if not snaps:
                raise WinboxError("This sandbox has no snapshot to go back to.")
            part = self.dir / "restore.part"
            if part.exists():
                shutil.rmtree(part)
            subprocess.run(["cp", "-a", "--reflink=auto", snaps[-1], part], check=True)
            for old in self.snapshots():
                if old.name.endswith("-before-undo"):
                    shutil.rmtree(old)
            self.home.rename(self.dir / "snapshots" / (time.strftime("%Y%m%d-%H%M%S") + "-before-undo"))
            part.rename(self.home)
        from . import menu
        menu.sync(self)
        return snaps[-1]

    def delete(self):
        from . import menu
        with self.stopped(5):
            menu.remove(self)
            shutil.rmtree(self.dir)
        with contextlib.suppress(OSError):
            self.shared.rmdir()   # only if empty: files the user put there are kept

    # ---- launching -------------------------------------------------------
    def add_program(self, path, whole_folder=False):
        """Copy a program into the box. The original is never exposed to it."""
        src = Path(path).resolve()
        if not src.is_file() or src.suffix.lower() not in TYPES:
            raise WinboxError(f"Not a Windows program: {path}")
        installer = src.suffix.lower() == ".msi" or bool(re.search(r"set-?up|install|update", src.stem, re.I))
        if src.suffix.lower() != ".exe":
            installer = True        # scripts run once; only programs are kept
        if not installer and not whole_folder:
            from . import menu
            for a in self.apps.values():        # same file as last time: use the copy already there
                have = a["target"].startswith("/") and menu.host_path(self, a["target"])
                if have and have.name == src.name and filecmp.cmp(have, src, shallow=False):
                    return a["target"]
        base = self.home / ("incoming" if installer else "Programs")
        base.mkdir(exist_ok=True)
        if base.is_symlink():
            raise WinboxError("The sandbox's program folder is not a real folder; refusing to write there.")
        dest = Path(tempfile.mkdtemp(prefix="p", dir=base))
        if whole_folder:
            shutil.copytree(src.parent, dest, dirs_exist_ok=True, symlinks=True)
        else:
            shutil.copy2(src, dest / src.name)
        inside = f"{H}/{base.name}/{dest.name}/{src.name}"
        if not installer and not self.config["temporary"]:
            from . import menu
            menu.add_portable(self, src.stem, inside)
        return inside

    def launch(self, target, args=(), wait=False, on_status=lambda s: None):
        """target: a path inside the box (/home/winbox/...) or a Windows path (C:\\...)."""
        if not ready():
            raise WinboxError("Winbox is not set up yet. Run: winbox setup")
        win = "Z:" + target.replace("/", "\\") if target.startswith("/") else target
        ext = win.lower().rsplit(".", 1)[-1]
        cmd = {"lnk": ["start", "/wait", win], "msi": ["msiexec", "/i", win],
               "bat": ["cmd", "/c", win], "cmd": ["cmd", "/c", win]}.get(ext, [target])
        return self.request({"args": [*cmd, *args], "cwd": os.path.dirname(target) if target.startswith("/") else None},
                            wait, on_status)

    def request(self, req, wait=False, on_status=lambda s: None):
        self.refresh()
        (self.dir / "launched").touch()     # its window may come to the front, see windows.py
        for _ in range(3):
            conn = self._connect(on_status)
            conn.sendall((json.dumps(req) + "\n").encode())
            f = conn.makefile()
            line = f.readline()
            if line:
                break       # an empty reply means the box was just shutting down: start again
        else:
            raise WinboxError(f"The sandbox did not start. Details: {self.log}")
        msg = json.loads(line)
        if msg["status"] == "error":
            raise WinboxError(f"{msg['message']}. Details: {self.log}")
        on_status("started")
        if wait:
            line = f.readline()
            return json.loads(line).get("code", 1) if line else 1
        return 0

    def _dial(self):
        s = socket.socket(socket.AF_UNIX)
        try:
            s.connect(str(self.run / "agent.sock"))
            return s
        except OSError:
            s.close()

    def _connect(self, on_status):
        with open(self.dir / "start.lock", "w") as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            if s := self._dial():
                return s
            on_status("starting")
            with self.stopped(30):
                (self.run / "agent.sock").unlink(missing_ok=True)
            with open(self.log, "w") as log:
                p = subprocess.Popen([sys.executable, str(LIB.parent / "winbox"), "_supervise", self.name],
                                     stdin=subprocess.DEVNULL, stdout=log, stderr=log, start_new_session=True)
            end = time.time() + 120     # normally a second or two; longer when Windows is set up first
            while time.time() < end and p.poll() is None:
                if s := self._dial():
                    return s
                time.sleep(0.1)
        raise WinboxError(f"The sandbox did not start. Details: {self.log}")

    def supervise(self):
        """Host-side parent of one running sandbox."""
        from . import browser, menu
        temp = self.config["temporary"]
        with self.stopped(5), tempfile.TemporaryDirectory(prefix="winbox-") as tmp:
            page = self.run / "steady"
            page.unlink(missing_ok=True)
            page.write_bytes(bytes(4096))
            settled, wine = self.home / ".settled", self.config["proton"] or newest_proton()
            if self.config["files"] != "shared" and not (settled.is_file() and settled.read_text() == wine):
                # Setting up or updating Windows creates folders of its own in Documents. Let that happen before
                # the user's real folders are laid over them.
                settled.unlink(missing_ok=True)
                q = subprocess.Popen(command(self, Path(tmp), setup=True), preexec_fn=lambda: LIBC.prctl(1, signal.SIGKILL))
                signal.signal(signal.SIGTERM, lambda *_: (q.kill(), sys.exit(1)))
                if q.wait(110):
                    raise WinboxError("Windows setup failed")
                settled.write_text(wine)
            # If this process dies, however abruptly, the kernel closes the sandbox too.
            p = subprocess.Popen(command(self, Path(tmp)), preexec_fn=lambda: LIBC.prctl(1, signal.SIGKILL))
            signal.signal(signal.SIGTERM, lambda *_: p.terminate())
            browser.listen(self)
            (self.dir / "pid").write_text(str(os.getpid()))
            report = self.dir / "windows"
            report.unlink(missing_ok=True)
            def start_watch():
                return subprocess.Popen([sys.executable, LIB / "windows.py", "watch", str(os.getpid()), str(report),
                                         str(self.run / "steady")],
                                        stdin=subprocess.DEVNULL)
            watch = start_watch()
            quiet, cpu = time.time(), 0
            while True:
                try:
                    code = p.wait(5)
                    break
                except subprocess.TimeoutExpired:
                    if not temp:
                        menu.sync(self)
                if watch.poll() is not None:
                    watch = start_watch()
                # Helpers and updaters often stay behind and would keep the box open for ever. Once there
                # has been no window, no launched program and hardly any work for a minute, close it.
                used = cpu_time(p.pid)
                if self.config["linger"] or self._windows() != 0 or self._busy() != 0 or used - cpu > 0.15:
                    quiet = time.time()
                elif time.time() - quiet > QUIET:
                    print("winbox: only background helpers left, closing the sandbox", flush=True)
                    self._quit()
                    quiet = time.time()
                cpu = used
            watch.terminate()
            watch.wait()
            inc = self.home / "incoming"
            if inc.is_dir() and not inc.is_symlink():
                shutil.rmtree(inc)
            if not temp:
                menu.sync(self, final=True)
                self._drop_unlisted_copies()
        if temp:
            self.delete()
        return code

    def _ask(self, req, timeout=3):
        conn = self._dial()
        if not conn:
            return {}
        with conn, contextlib.suppress(OSError, ValueError):
            conn.settimeout(timeout)
            conn.sendall((json.dumps(req) + "\n").encode())
            return json.loads(conn.makefile().readline())
        return {}

    def _quit(self):
        return self._ask({"quit": True}, 12).get("status") == "quit"

    def _busy(self):
        """How many launched programs are still running, None if unknown."""
        return self._ask({"busy": True}).get("count")

    def _windows(self):
        """How many windows the box has, None if unknown."""
        f = self.dir / "windows"
        try:
            return int(f.read_text()) if time.time() - f.stat().st_mtime < 10 else None
        except (OSError, ValueError):
            return None

    def refresh(self):
        """Before starting something: if settings or winbox itself changed and only helpers are left, start afresh."""
        try:
            changed = max(f.stat().st_mtime for f in [self.dir / "config.json", *LIB.glob("*.py"), *LIB.glob("*.c"), *(LIB.parent / "src").iterdir()])
            if changed <= (self.dir / "pid").stat().st_mtime or not self.running:
                return
        except OSError:
            return
        pid = (self.dir / "pid").read_text()
        r = subprocess.run([sys.executable, LIB / "windows.py", "count", pid], capture_output=True, text=True)
        if r.stdout.strip() == "0" and not self._busy():
            self.stop()

    def stop(self):
        """Force-close everything in the box."""
        if not self.running:
            return
        pid = int((self.dir / "pid").read_text())
        if b"_supervise" not in Path(f"/proc/{pid}/cmdline").read_bytes():
            raise WinboxError("Could not find the running sandbox.")
        # Ask nicely first. Killing Wine outright loses registry changes from the last seconds.
        with contextlib.suppress(OSError, WinboxError):
            if self._quit():
                with self.stopped(10):
                    return
        with contextlib.suppress(ProcessLookupError):
            os.kill(pid, signal.SIGTERM)
        if not self.dir.exists():
            return
        try:
            with self.stopped(15):
                pass
        except FileNotFoundError:
            pass        # a throwaway box deletes itself

    def _drop_unlisted_copies(self):
        progs = self.home / "Programs"
        if progs.is_dir() and not progs.is_symlink():
            keep = {a["target"].split("/")[4] for a in self.apps.values() if a["target"].startswith(H + "/Programs/")}
            for d in progs.iterdir():
                if d.name not in keep and d.is_dir() and not d.is_symlink():
                    shutil.rmtree(d)


def build(name, sources, *cmd):
    """Compile one of the C and C++ parts if it is missing or older than its source."""
    out, sources = DATA / "tools" / name, [LIB.parent / x for x in sources]
    if not out.exists() or out.stat().st_mtime < max(x.stat().st_mtime for x in sources):
        out.parent.mkdir(parents=True, exist_ok=True)
        new = out.with_name(f"{name}.{os.getpid()}")
        try:
            subprocess.run([*cmd, "-O2", "-s", "-o", new, sources[0]], check=True)
        except (OSError, subprocess.CalledProcessError):
            raise WinboxError(f"Could not build {name}. Run the installer again to get the missing packages.") from None
        new.replace(out)
    return out


def steady():
    return build("steady.so", ["winboxlib/steady.c"], "cc", "-shared", "-fPIC")


def inside():
    """Agent, firewall and link opener. Static, so it runs in any runtime."""
    return build("inside", ["src/inside.cpp", "src/json.hpp"], "g++", "-std=c++20", "-static")


def user_folders():
    """This user's Documents, Downloads and so on, as {Windows name: folder}, whatever they are called here."""
    out = {}
    for win, key in (("Desktop", "DESKTOP"), ("Documents", "DOCUMENTS"), ("Downloads", "DOWNLOAD"), ("Music", "MUSIC"),
                     ("Pictures", "PICTURES"), ("Videos", "VIDEOS")):
        try:
            d = subprocess.run(["xdg-user-dir", key], capture_output=True, text=True).stdout.strip()
        except OSError:
            d = ""
        d = Path(d or USER_HOME / win).resolve()
        # A folder that isn't set up is reported as the home folder itself.
        if d.is_dir() and d not in (USER_HOME.resolve(), Path.home().resolve(), Path("/")):
            out[win] = d
    return out


def files_for(box):
    """Mounts for the box's "files" setting. Laid over the Windows folders only while the box runs: what those hold
    themselves is untouched and comes back when the setting is turned off. Snapshots never include your files."""
    mode = box.config["files"]
    if mode == "shared":
        return []
    mine, show = user_folders(), {}
    if mode == "home":
        # Not the home folder itself: a program that can write .bashrc or .config is out of its sandbox. Also left
        # out are ~/bin, whose programs you run by name, and the shared folders of other sandboxes.
        for p in sorted(USER_HOME.iterdir()):
            real = p.resolve()
            if not p.name.startswith(".") and p.name not in ("bin", "snap") and real != SHARED.resolve() and real.exists() \
                    and not any(x.startswith(".") for x in real.parts):
                show[p.name] = real
    for win, d in mine.items():
        show.setdefault(d.name if d.name not in show or show[d.name] == d else win, d)
    # A temporary place, so no empty folders are left behind in the box.
    a = ["--tmpfs", f"{H}/Linux"] + [x for name, d in show.items() for x in ("--bind-try", d, f"{H}/Linux/{name}")]
    places = [(d, f"{H}/Linux/{name}") for name, d in show.items()]
    for user in ("steamuser", "winbox"):
        for win, d in mine.items():
            # Not the desktop: installers would litter it with shortcuts that don't work.
            spot = box.home / "prefix/pfx/drive_c/users" / user / win
            if win != "Desktop" and spot.is_dir() and not spot.is_symlink():
                inside = f"{H}/{spot.relative_to(box.home)}"
                a += ["--bind-try", d, inside]
                places.append((d, inside))
    # Winbox itself and its data must not be changeable from inside, wherever they are.
    for keep in (LIB.parent, DATA.resolve(), SHARED.resolve()):
        for d, inside in places:
            if keep.is_relative_to(d) and keep.exists():
                a += ["--ro-bind", keep, f"{inside}/{keep.relative_to(d)}"] if keep == LIB.parent else \
                    ["--tmpfs", f"{inside}/{keep.relative_to(d)}"]
    return a


def cpu_time(pid):
    """Seconds of processor time used so far by a process and everything below it."""
    kids, ticks = {}, {}
    for d in Path("/proc").glob("[0-9]*/stat"):
        with contextlib.suppress(OSError):
            f = d.read_text().rsplit(")", 1)[1].split()
            n = int(d.parent.name)
            kids.setdefault(int(f[1]), []).append(n)
            ticks[n] = int(f[11]) + int(f[12])
    todo, total = [pid], 0
    while todo:
        n = todo.pop()
        total += ticks.get(n, 0)
        todo += kids.get(n, [])
    return total / os.sysconf("SC_CLK_TCK")


def display_gpus():
    """Device nodes of the graphics cards with a monitor attached (all cards if unsure)."""
    drm = Path("/sys/class/drm")
    cards = set()
    for st in drm.glob("card*-*/status"):
        if st.read_text().strip() == "connected":
            cards.add(st.parent.name.split("-")[0])
    nodes = []
    for c in sorted(cards):
        nodes += [f"/dev/dri/{n.name}" for n in (drm / c / "device/drm").glob("*") if re.match(r"card|render", n.name)]
    return nodes or ["/dev/dri"]


def own(name):
    """A system program, or on systems that restrict sandboxes (Ubuntu) our own copy of it. There, the
    system one may have AppArmor rules of its own that don't allow a sandbox inside a sandbox; a copy
    keeps Winbox's permission instead."""
    src = Path("/usr/bin", name)
    try:
        if Path("/proc/sys/kernel/apparmor_restrict_unprivileged_userns").read_text().strip() != "1":
            return src
    except OSError:
        return src
    dest = DATA / "tools/bin" / name
    a = src.stat()
    if not dest.exists() or (dest.stat().st_size, int(dest.stat().st_mtime)) != (a.st_size, int(a.st_mtime)):
        dest.parent.mkdir(parents=True, exist_ok=True)
        new = dest.with_name(f"{name}.{os.getpid()}")
        shutil.copy2(src, new)
        new.replace(dest)
    return dest


def base_sandbox():
    a = [str(own("bwrap")), "--unshare-user", "--uid", "1000", "--gid", "1000", "--unshare-pid", "--unshare-ipc",
         "--unshare-uts", "--hostname", "winbox", "--unshare-cgroup-try", "--cap-drop", "ALL",
         "--die-with-parent", "--new-session", "--clearenv", "--ro-bind", "/usr", "/usr",
         "--symlink", "usr/lib", "/lib", "--symlink", "usr/lib64", "/lib64",
         "--symlink", "usr/bin", "/bin", "--symlink", "usr/sbin", "/sbin",
         "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", "--setenv", "PATH", "/usr/bin:/bin",
         "--setenv", "LANG", "C.UTF-8"]
    for f in ("ld.so.cache", "ld.so.conf", "ld.so.conf.d", "alternatives", "fonts", "ssl", "ca-certificates",
              "localtime", "os-release", "glvnd", "vulkan", "drirc"):
        if os.path.exists(f"/etc/{f}"):
            a += ["--ro-bind", f"/etc/{f}", f"/etc/{f}"]
    return a


def command(box, tmp, setup=False):
    c = box.config
    files = {
        "passwd": f"winbox:x:1000:1000:winbox:{H}:/bin/sh\nnobody:x:65534:65534::/:/bin/false\n",
        "group": "winbox:x:1000:\nnogroup:x:65534:\n",
        "hosts": "127.0.0.1 localhost winbox\n",
        "nsswitch.conf": "passwd: files\ngroup: files\nhosts: files dns\n",
        "resolv.conf": f"nameserver {DNS}\n" if c["network"] != "off" else "",
        "machine-id": "%032x\n" % (abs(hash_name(box.name)) or 1),
    }
    a = base_sandbox()
    a.remove("--unshare-ipc")       # src/inside.cpp has already made a private one, with shared memory off
    for n, text in files.items():
        (tmp / n).write_text(text)
        a += ["--ro-bind", tmp / n, f"/etc/{n}"]
    box.shared.mkdir(parents=True, exist_ok=True)
    proton = c["proton"] or newest_proton()
    a += ["--ro-bind", "/sys", "/sys", "--dir", "/run/user/1000", "--chmod", "0700", "/run/user/1000",
          "--bind", box.home, H, "--bind", box.shared, f"{H}/Shared", "--bind", box.run, f"{H}/.winbox",
          "--ro-bind", inside(), "/opt/winbox/inside",
          "--ro-bind", inside(), "/opt/winbox/bin/xdg-open", "--ro-bind", RUNTIME / "umu", "/opt/winbox/runtime/umu",
          "--ro-bind", runner_dir(proton), "/opt/winbox/proton"]
    if not setup:
        a += files_for(box)
    a += ["--ro-bind", steady(), "/opt/winbox/steady.so"]
    # Proton's container locks this file; give each box its own so the runtime stays read-only.
    for ref in (RUNTIME / "umu/steamrt4").glob("steamrt4_platform_*/files/.ref"):
        (tmp / "ref").touch()
        a += ["--bind", tmp / "ref", "/opt/winbox/runtime/umu/" + str(ref.relative_to(RUNTIME / "umu"))]
    for n in display_gpus():
        if os.path.exists(n):       # virtual machines may have no graphics card: Mesa then draws on the CPU
            a += ["--dev-bind", n, n]
    if os.path.exists("/dev/ntsync"):
        a += ["--dev-bind", "/dev/ntsync", "/dev/ntsync"]
    env = {"HOME": H, "USER": "winbox", "XDG_RUNTIME_DIR": "/run/user/1000", "WINBOX_PROTON": "/opt/winbox/proton",
           "STEAM_COMPAT_DATA_PATH": H + "/prefix", "STEAM_COMPAT_CLIENT_INSTALL_PATH": H + "/.steam",
           "STEAM_COMPAT_APP_ID": "0", "SteamAppId": "default", "SteamGameId": "default", "UMU_ID": "umu-default",
           "STEAM_COMPAT_INSTALL_PATH": H, "PROTONFIXES_DISABLE": "1", "PROTON_CRASH_REPORT_DIR": "/tmp/crashes",
           "PRESSURE_VESSEL_VARIABLE_DIR": "/tmp/pv",
           # Without this, 3D panels inside a window show the previous frame (see UPSTREAM.md).
           "MESA_VK_WSI_PRESENT_MODE": "immediate"}
    m = re.fullmatch(r"(?:unix)?:(\d+)(?:\.\d+)?", os.environ.get("DISPLAY", ""))
    if m:
        xs, auth = f"/tmp/.X11-unix/X{m[1]}", tmp / "xauth"
        a += ["--ro-bind", xs, xs]
        env["DISPLAY"] = f":{m[1]}"
        # Same cookie, marked valid for any hostname because the box has its own.
        got = subprocess.run(["xauth", "nlist", f":{m[1]}"], capture_output=True, text=True).stdout
        auth.touch(0o600)
        subprocess.run(["xauth", "-f", auth, "nmerge", "-"], text=True, stderr=subprocess.DEVNULL,
                       input="".join("ffff" + l[4:] + "\n" for l in got.splitlines()))
        a += ["--ro-bind", auth, "/run/winbox-xauth"]
        env["XAUTHORITY"] = "/run/winbox-xauth"
    pulse = f"/run/user/{os.getuid()}/pulse/native"
    if c["sound"] and os.path.exists(pulse):
        a += ["--ro-bind", pulse, "/run/user/1000/pulse/native"]
        env["PULSE_SERVER"] = "unix:/run/user/1000/pulse/native"
    for k, v in {**env, **c["env"]}.items():
        a += ["--setenv", k, v]
    a += ["--chdir", H]
    prog = ["/opt/winbox/runtime/umu/steamrt4/_v2-entry-point", "--verb=waitforexitandrun", "--",
            "/opt/winbox/inside", "agent", *["setup"] * setup]
    if c["network"] == "off":
        a += ["--unshare-net"]
        pre = [own("unshare"), "--user", "--map-root-user", "--"]
    else:
        # The box gets its own network stack. pasta relays it as an ordinary user process.
        pre = [PASTA, "--quiet", "-4", "--config-net", "-a", "169.254.1.2", "-n", "16", "-g", HOST, "--dns-forward", DNS,
               "-t", "none", "-u", "none", "-T", "none", "-U", "none", "--"]
    pre += [inside(), "walls", c["network"]]
    a += prog
    return [str(x) for x in pre + a]


def hash_name(name):
    import hashlib
    return int(hashlib.md5(("winbox-" + name).encode()).hexdigest(), 16)


def all_boxes():
    return [Box(p.parent.name) for p in sorted(BOXES.glob("*/config.json"))]


def suggest_name(path):
    s = re.sub(r"(?i)[-_ .]*(set-?up|install(er)?|x?(64|86|32)([-_ ]?bit)?|win(dows|64|32)?)(?![a-z])", "", Path(path).stem)
    s = re.sub(r"[-_ .]*v?\d+([._]\d+)+.*$", "", s)
    s = re.sub(r"[^a-z0-9]+", "-", s.lower()).strip("-")[:24].strip("-") or "app"
    name, n = s, 2
    while (BOXES / name).exists():
        name, n = f"{s}-{n}", n + 1
    return name


def looks_multi_file(path):
    p = Path(path)
    try:
        return any(q.suffix.lower() in (".dll", ".cab", ".bin", ".msi", ".pak") for q in p.parent.iterdir() if q != p)
    except OSError:
        return False
