"""Menu entries for programs installed in a box. Everything read here was written by
sandboxed programs, so names are cleaned and icons are decoded in a locked-down sandbox."""
import fcntl, functools, hashlib, os, re, subprocess
from pathlib import Path
from .core import H, LIB, base_sandbox, write_json

APPS = Path.home() / ".local/share/applications"
BIN = LIB.parent / "winbox"
MENU = "ProgramData/Microsoft/Windows/Start Menu"
PLACES = [MENU, "users/Public/Desktop"]
for u in ("steamuser", "winbox"):       # the Windows user name under Proton / plain Wine
    PLACES += [f"users/{u}/AppData/Roaming/Microsoft/Windows/Start Menu", f"users/{u}/Desktop"]
SKIP = re.compile(r"uninstall|readme|release notes|website|\bhelp\b|license", re.I)


def inside(box, path):
    """Resolve symlinks and refuse anything that leads out of the box."""
    try:
        real, home = Path(path).resolve(strict=True), box.home.resolve()
    except (OSError, RuntimeError):
        return None
    return real if real.is_relative_to(home) else None


def host_path(box, win):
    if win[:3].upper() == "C:\\":
        p = box.home / "prefix/pfx/drive_c"
        for part in win[3:].split("\\"):   # Windows paths ignore case
            q = p / part
            if part in ("", ".", ".."):
                return None
            if not q.exists():
                try:
                    q = next(x for x in p.iterdir() if x.name.lower() == part.lower())
                except (OSError, StopIteration):
                    return None
            p = q
        return inside(box, p)
    if win.startswith(H + "/"):
        return inside(box, box.home / win[len(H) + 1:])


def link_targets(lnk):
    if lnk.stat().st_size > 1 << 20:
        return []
    raw = lnk.read_bytes()
    pat = r"[A-Za-z]:\\[^\x00-\x1f\"<>|*?:]{1,250}?\.(?:exe|ico)"
    found = []
    for text in (raw.decode("latin-1"), raw.decode("utf-16-le", "ignore"), raw[1:].decode("utf-16-le", "ignore")):
        found += [m.group() for m in re.finditer(pat, text, re.I)]
    return sorted(dict.fromkeys(found), key=lambda f: not f.lower().endswith(".ico"))


def make_icon(box, key, candidates):
    out = box.dir / "icons" / (key + ".png")
    if out.exists():
        return str(out)
    for win in candidates:
        src = host_path(box, win)
        if not src or not src.is_file():
            continue
        cmd = base_sandbox() + ["--unshare-net", "--ro-bind", str(src), "/in", "--ro-bind", str(LIB / "icon.py"), "/icon.py",
                                "/usr/bin/python3", "-I", "/icon.py"]
        try:
            r = subprocess.run(cmd, capture_output=True, timeout=20)
        except subprocess.TimeoutExpired:
            continue
        if r.returncode == 0 and r.stdout.startswith(b"\x89PNG"):
            out.parent.mkdir(exist_ok=True)
            out.write_bytes(r.stdout)
            return str(out)
    return "application-x-executable"


def clean(name):
    return re.sub(r"[^\w .,+&()'!#-]", " ", name).strip()[:60] or "Windows program"


def write_entry(box, key, app):
    text = (f"[Desktop Entry]\nType=Application\nName={app['name']}\nComment=Runs in the '{box.name}' sandbox\n"
            f"Exec=\"{BIN}\" start {box.name} {key}\nIcon={app['icon']}\nCategories=X-Winbox;Utility;\n")
    f = APPS / f"winbox-{box.name}-{key}.desktop"
    APPS.mkdir(parents=True, exist_ok=True)
    if not f.exists() or f.read_text() != text:
        f.write_text(text)


def locked(f):
    @functools.wraps(f)
    def g(box, *a, **k):
        with open(box.dir / "apps.lock", "w") as l:
            fcntl.flock(l, fcntl.LOCK_EX)
            return f(box, *a, **k)
    return g


@locked
def add_portable(box, name, path):
    """Menu entry for a program that runs without installing. 'fresh' until its first
    run ends: if shortcuts appear meanwhile, it was really an installer and is dropped."""
    apps = box.apps
    key = hashlib.sha1(path.encode()).hexdigest()[:10]
    apps[key] = {"name": clean(name), "target": path, "icon": make_icon(box, key, [path]), "fresh": True}
    write_json(box.dir / "apps.json", apps)
    write_entry(box, key, apps[key])


@locked
def sync(box, final=False):
    c = box.home / "prefix/pfx/drive_c"
    old, apps, names = box.apps, {}, set()
    for place in PLACES:
        top = inside(box, c / place)
        if not top:
            continue
        for d, dirs, files in os.walk(top):
            dirs.sort()
            for f in sorted(files):
                lnk = Path(d, f)
                name = clean(lnk.stem)
                if lnk.suffix.lower() != ".lnk" or lnk.is_symlink() or SKIP.search(name) or name in names or len(apps) >= 60:
                    continue
                names.add(name)
                win = "C:\\" + str(Path(place) / lnk.relative_to(top)).replace("/", "\\")
                key = hashlib.sha1(win.encode()).hexdigest()[:10]
                apps[key] = old.get(key) or {"name": name, "target": win, "icon": make_icon(box, key, link_targets(lnk))}
    installed = bool(apps.keys() - old.keys())
    for k, a in old.items():      # portable programs stay as long as their copy does
        if a["target"].startswith("/") and host_path(box, a["target"]) and not (installed and a.get("fresh")):
            apps[k] = {x: y for x, y in a.items() if x != "fresh"} if final else a
    if apps != old:
        write_json(box.dir / "apps.json", apps)
    for k, a in apps.items():
        write_entry(box, k, a)
    for k in old.keys() - apps.keys():
        (APPS / f"winbox-{box.name}-{k}.desktop").unlink(missing_ok=True)


def remove(box):
    for k in box.apps:
        (APPS / f"winbox-{box.name}-{k}.desktop").unlink(missing_ok=True)
