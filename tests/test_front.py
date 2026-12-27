"""A window that opens by itself while you use another program must not take over; one you just started must.
Needs an invisible display with nothing on it, and muffin or metacity. usage: DISPLAY=:9 python3 tests/test_front.py"""
import os, shutil, subprocess, sys, time, unittest, uuid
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

if __name__ == "__main__": unittest.main()
