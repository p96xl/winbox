"""A window that opens by itself while you use another program must not take over; one you just started must.
Needs an invisible display with nothing on it, and muffin or metacity. usage: DISPLAY=:9 python3 tests/test_front.py"""
import os, shutil, signal, subprocess, sys, time, unittest, uuid
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT), str(ROOT / "winboxlib")]
from winboxlib import core
import windows as w

OTHER = """import gi; gi.require_version("Gtk", "3.0"); from gi.repository import Gtk
x = Gtk.Window(title="other"); x.set_default_size(300, 200); x.add(Gtk.Entry()); x.show_all(); x.present(); Gtk.main()"""

class Front(unittest.TestCase):
    def setUp(self):
        wm = shutil.which("muffin") or shutil.which("metacity")
        if not wm: self.skipTest("no window manager")
        self.wm = subprocess.Popen(["dbus-run-session", wm, *["--x11"] * wm.endswith("muffin")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.k = w.Desk(); time.sleep(3); self.assertIsNone(self.wm.poll(), "window manager ended")
        self.b = core.Box("test-" + uuid.uuid4().hex[:6]).create(network="off", **({"proton": os.environ["WINE"]} if "WINE" in os.environ else {}))
        self.addCleanup(self.clean)

    def clean(self):
        self.b.stop(); self.b.delete()
        if self.b.shared.exists(): self.b.shared.rmdir()
        subprocess.run(["pkill", "-P", str(self.wm.pid)]); self.wm.wait(5)

    def owner(self):
        a = (self.k.prop(self.k.root.value, "_NET_ACTIVE_WINDOW", 1) + [0])[0]
        return a and ("box" if self.mine().owns(a) else "other")

    def mine(self): return w.Box(self.k, int((self.b.dir / "pid").read_text()))

    def until(self, what, secs=25):
        end = time.time() + secs
        while time.time() < end and self.owner() != what: time.sleep(.1)
        return self.owner()

    def count(self): return sum(self.mine().owns(x) for x in self.k.prop(self.k.root.value, "_NET_CLIENT_LIST"))

    def test_front(self):
        other = subprocess.Popen([sys.executable, "-c", OTHER], stderr=subprocess.DEVNULL); self.addCleanup(other.kill)
        time.sleep(1.5)
        self.b.launch("notepad"); self.assertEqual(self.until("box"), "box", "a program just started should be in front")
        self.b.launch("cmd", ["/c", "ping -n 7 127.0.0.1 >nul & start notepad"])      # its window comes later, by itself
        time.sleep(1); other.kill()
        other2 = subprocess.Popen([sys.executable, "-c", OTHER], stderr=subprocess.DEVNULL); self.addCleanup(other2.kill)
        self.assertEqual(self.until("other", 5), "other")
        end = time.time() + 20
        while self.count() < 2 and time.time() < end: time.sleep(.1)
        self.assertEqual(self.count(), 2, "the late window never came"); time.sleep(1.5)
        self.assertEqual(self.owner(), "other", "the late window took over")
        order = self.k.prop(self.k.root.value, "_NET_CLIENT_LIST_STACKING")
        self.assertFalse(self.mine().owns(order[-1]), "the late window lies on top")

    def test_hang(self):
        """A program that hangs handles old clicks once it wakes up. By then you may be using something else."""
        def pid(): return next((int(d) for d in os.listdir("/proc") if d.isdigit() and self.b_owns(int(d)) and "notepad" in self.cmdline(int(d)) and "cmd" not in self.cmdline(int(d))), 0)
        other = subprocess.Popen([sys.executable, "-c", OTHER], stderr=subprocess.DEVNULL); self.addCleanup(other.kill); time.sleep(1.5)
        self.b.launch("notepad"); self.assertEqual(self.until("box"), "box"); time.sleep(1.5)
        wins = self.k.prop(self.k.root.value, "_NET_CLIENT_LIST"); mine = next(x for x in wins if self.mine().owns(x)); theirs = next(x for x in wins if not self.mine().owns(x))
        go = lambda x: subprocess.run(["wmctrl", "-ia", hex(x)], check=True)
        np = pid(); self.assertTrue(np); bad = []
        for i in range(6):
            go(theirs); time.sleep(.6); os.kill(np, signal.SIGSTOP)
            try: go(mine); time.sleep(.4); go(theirs); time.sleep(.8)
            finally: os.kill(np, signal.SIGCONT)
            for _ in range(15):
                time.sleep(.1)
                if self.owner() != "other" or self.mine().owns(self.k.prop(self.k.root.value, "_NET_CLIENT_LIST_STACKING")[-1]): bad.append(i); break
        go(mine); self.assertEqual(self.until("box", 5), "box", "clicking it must still work")
        self.assertEqual(bad, [], "came to the front by itself after a hang")

    def cmdline(self, p):
        try: return open(f"/proc/{p}/cmdline").read().lower()
        except OSError: return ""

    def b_owns(self, p):
        """Is p a child of this box's supervisor, however deep?"""
        top = int((self.b.dir / "pid").read_text())
        while p > 1:
            if p == top: return True
            try: p = int(open(f"/proc/{p}/stat").read().rsplit(")", 1)[1].split()[1])
            except OSError: return False
        return False

if __name__ == "__main__": unittest.main()
