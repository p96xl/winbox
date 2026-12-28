"""Sandboxes for the tests, driven through the real winbox command."""
import fcntl, json, os, subprocess, time, uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WINBOX = ROOT / "winbox"
DATA = Path(os.environ.get("WINBOX_DATA") or Path.home() / ".local/share/winbox")
SHARED = Path(os.environ.get("WINBOX_SHARED") or Path.home() / "WinApps")
RUNNERS = DATA / "runners"
HOST = "169.254.1.1"


class Refused(Exception):
    pass


def winbox(*args, code=False):
    r = subprocess.run([WINBOX, *map(str, args)], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    err = r.stderr.decode(errors="replace")
    if err.startswith("winbox:") or r.returncode < 0:
        raise Refused(err or f"ended by signal {-r.returncode}")
    return r.returncode if code else r.stdout.decode(errors="replace")


class Box:
    def __init__(self, **kw):
        self.name = "test-" + uuid.uuid4().hex[:6]
        self.dir, self.shared = DATA / "boxes" / self.name, SHARED / self.name
        self.home, self.log = self.dir / "home", self.dir / "last.log"
        winbox("new", self.name)
        self.configure(**kw)

    exists = property(lambda self: (self.dir / "config.json").exists())
    config = property(lambda self: json.loads((self.dir / "config.json").read_text()))
    pid = property(lambda self: int((self.dir / "pid").read_text()))

    def configure(self, temporary=False, env={}, **kw):
        if temporary:       # only the dialog makes these
            (self.dir / "config.json").write_text(json.dumps({**self.config, "temporary": True}))
        kw = {k: ",".join(v) if isinstance(v, list) else v for k, v in kw.items()} | {"env." + k: v for k, v in env.items()}
        if kw:
            winbox("config", self.name, *(f"{k}={v}" for k, v in kw.items()))

    def launch(self, target, args=(), wait=False):
        return winbox("exec", *["--no-wait"] * (not wait), self.name, target, *args, code=True)

    @property
    def running(self):
        try:
            with open(self.dir / "alive.lock", "w") as f:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return False
        except BlockingIOError:
            return True
        except FileNotFoundError:
            return False

    def wait_closed(self, secs=30):
        end = time.time() + secs
        while self.running and time.time() < end:
            time.sleep(.1)
        assert not self.running

    def stop(self): winbox("stop", self.name)
    def snapshot(self): winbox("snapshot", self.name)
    def undo(self): winbox("undo", self.name)
    def delete(self): winbox("delete", self.name)

    def clean(self):
        if self.exists:
            self.stop(); self.delete()
        for f in self.shared.glob("*"): f.unlink()
        if self.shared.exists(): self.shared.rmdir()
