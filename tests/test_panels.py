"""A floating panel must not cover other programs' windows, and must be whole again afterwards, with the shape it has by then.
Needs an invisible display with nothing on it, and muffin or metacity."""
import ctypes as C, os, shutil, subprocess, tempfile, time, unittest
import gi; gi.require_version("Gtk", "3.0"); gi.require_version("GdkX11", "3.0")
from gi.repository import Gtk, GdkX11
import x as w
from box import WINBOX

class Rect(C.Structure): _fields_ = [("x", C.c_short), ("y", C.c_short), ("w", C.c_ushort), ("h", C.c_ushort)]

class Panels(unittest.TestCase):
    def wait(self, secs):
        end = time.time() + secs
        while time.time() < end:
            while Gtk.events_pending(): Gtk.main_iteration()
            time.sleep(.02)

    def window(self, name, x, y, wide, high, owner=None):
        win = Gtk.Window(type=Gtk.WindowType.POPUP if owner else Gtk.WindowType.TOPLEVEL, title=name)
        if owner: win.set_transient_for(owner)
        win.set_default_size(wide, high); win.add(Gtk.EventBox()); win.move(x, y); win.show_all(); self.wait(.7)
        return win

    def shape(self, *rects):
        r = (Rect * len(rects))(*rects)
        self.ext.XShapeCombineRectangles(self.k.d, w.W(self.panel), 0, 0, 0, r, len(rects), 0, 0); self.k.x.XFlush(self.k.d)

    def has(self, x, y):
        """Is this point part of the panel?"""
        n, o = C.c_int(), C.c_int(); r = self.ext.XShapeGetRectangles(self.k.d, w.W(self.panel), 0, C.byref(n), C.byref(o))
        return any(q.x <= x < q.x + q.w and q.y <= y < q.y + q.h for q in r[:n.value])

    def test_shape(self):
        wm = shutil.which("muffin") or shutil.which("metacity")
        if not wm: self.skipTest("no window manager")
        # Not as our child: we play the box here, and everything below a box's process counts as the box's.
        run = 'setsid dbus-run-session "$@" >/dev/null 2>&1 & echo $!'
        p = int(subprocess.check_output(["sh", "-c", run, "sh", wm, *["--x11"] * wm.endswith("muffin")]))
        self.addCleanup(lambda: subprocess.run(["pkill", "-s", str(p)])); time.sleep(3)
        self.k, self.ext = w.Desk(), C.CDLL("libXext.so.6"); self.ext.XShapeGetRectangles.restype = C.POINTER(Rect)
        main = self.window("main", 100, 100, 700, 500)
        self.panel = self.window("panel", 150, 200, 200, 300, main).get_window().get_xid()
        t = tempfile.mkdtemp(); self.addCleanup(shutil.rmtree, t); open(t + "/page", "wb").write(bytes(4096))
        watch = subprocess.Popen([WINBOX, "_watch", str(os.getpid()), t + "/windows", t + "/page"]); self.addCleanup(lambda: (watch.kill(), watch.wait()))
        self.shape((0, 0, 20, 20)); self.wait(1)        # hardly anything drawn yet
        other = self.window("other", 220, 260, 300, 150); other.present(); self.wait(1)
        self.shape((0, 0, 200, 300)); self.wait(1)      # the program draws the rest while something is in front
        self.assertTrue(self.has(10, 250)); self.assertFalse(self.has(150, 130), "covers the window in front")
        other.destroy(); self.wait(1.5)
        self.assertTrue(self.has(150, 130) and self.has(10, 250), "part of the panel is missing")
        other = self.window("other", 120, 170, 400, 400); other.present(); self.wait(1)      # all of it covered
        n, o = C.c_int(), C.c_int(); r = self.ext.XShapeGetRectangles(self.k.d, w.W(self.panel), 0, C.byref(n), C.byref(o))
        self.assertTrue(n.value, "an empty shape is drawn in full by muffin")
        self.assertFalse(any(q.x < 200 and q.y < 300 for q in r[:n.value]), "covers the window in front")
        other.destroy(); self.wait(1.5); self.assertTrue(self.has(150, 130) and self.has(10, 250), "part of the panel is missing")
        # A menu lies over the program's own panels and windows that were there before it.
        side = Gtk.Window(title="side"); side.set_decorated(False); side.set_transient_for(main); side.set_accept_focus(False)
        side.set_default_size(150, 200); side.add(Gtk.EventBox()); side.move(420, 250); side.show_all(); self.wait(1)
        dialog = self.window("dialog", 560, 250, 150, 200); dialog.present(); self.wait(1)
        panel, self.panel = self.panel, self.window("menu", 430, 260, 220, 100, main).get_window().get_xid(); self.wait(1)
        self.assertTrue(self.has(20, 50), "cut by the program's own panel"); self.assertTrue(self.has(180, 50), "cut by an older window")
        self.panel = panel
        self.assertIsNone(watch.poll())

if __name__ == "__main__": unittest.main()
