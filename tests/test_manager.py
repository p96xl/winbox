"""Drives the Winbox window. Use an invisible display. SHOTS=folder saves pictures of it."""
import os, shutil, sys, tempfile, time, unittest
from pathlib import Path
REAL = Path.home() / ".local/share/winbox"
TMP = Path(tempfile.mkdtemp(prefix="winbox-test-"))
os.environ.update(WINBOX_DATA=str(TMP / "data"), WINBOX_SHARED=str(TMP / "shared"))
(TMP / "data").mkdir()
for n in ("runtime", "tools", "runners"):
    if (REAL / n).exists():
        (TMP / "data" / n).symlink_to(REAL / n)
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from winboxlib import manager as m, menu
from winboxlib.core import Box, all_boxes
menu.APPS = TMP / "menu"
Gtk, Gdk = m.Gtk, m.Gdk


def wait(until=lambda: False, secs=1.0):
    end = time.time() + secs
    while time.time() < end and not until():
        while Gtk.events_pending():
            Gtk.main_iteration()
        time.sleep(0.02)
    return until()


def shot(name):
    if d := os.environ.get("SHOTS"):
        wait(secs=0.6)
        r = Gdk.get_default_root_window()
        Gdk.pixbuf_get_from_window(r, 0, 0, r.get_width(), r.get_height()).savev(f"{d}/{name}.png", "png", [], [])


class Window(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = Gtk.Application(application_id="io.github.p96xl.WinboxTest")
        cls.app.register()
        cls.w = m.Manager(cls.app)
        cls.w.ask = lambda *a: True

    @classmethod
    def tearDownClass(cls):
        cls.w.destroy()
        for b in all_boxes():
            b.stop()
        shutil.rmtree(TMP)

    def page(self):
        return self.w.pages.get_visible_child_name()

    def test_all(self):
        w = self.w
        wait()
        self.assertEqual(self.page(), "empty")
        shot("empty")
        for n in ("office", "drawing"):
            Box(n).create()
        w.refresh()
        self.assertEqual(self.page(), "main")
        self.assertEqual([r.box.name for r in w.list.get_children()], ["drawing", "office"])
        self.assertEqual(w.box.name, "drawing")

        w.net.set_active_id("off")          # settings are saved to the box shown, and only to it
        w.sound.set_active(False)
        w.web.set_active(False)
        wait()
        c = Box("drawing").config
        self.assertEqual((c["network"], c["sound"], c["browser"]), ("off", False, "off"))
        w.list.select_row(w.list.get_children()[1])
        wait()
        self.assertEqual(w.box.name, "office")
        self.assertEqual((w.net.get_active_id(), w.sound.get_active()), ("internet", True))
        self.assertEqual(Box("office").config["network"], "internet")
        self.assertEqual(Box("drawing").config["network"], "off")

        w.launch("Notepad", "notepad")
        self.assertTrue(wait(lambda: Box("office").running and "office" not in w.busy, 60))
        wait(secs=6)
        w.refresh()
        self.assertTrue(w.stop_btn.get_visible())
        shot("running")
        w.stop()
        self.assertTrue(wait(lambda: "office" not in w.busy, 30))
        self.assertFalse(Box("office").running)
        self.assertFalse(w.stop_btn.get_visible())

        (Box("office").home / "mark").write_text("before")
        w.snapshot()
        self.assertTrue(wait(lambda: "office" not in w.busy, 30))
        (Box("office").home / "mark").write_text("after")
        w.undo()
        self.assertTrue(wait(lambda: "office" not in w.busy, 30))
        self.assertEqual((Box("office").home / "mark").read_text(), "before")

        w.delete()
        self.assertTrue(wait(lambda: not Box("office").exists and "office" not in w.busy, 30))
        self.assertEqual([r.box.name for r in w.list.get_children()], ["drawing"])

        exe = TMP / "My App 1.2.exe"
        exe.write_bytes(b"MZ")
        w.open_program(str(exe))
        wait()
        d = next(x for x in Gtk.Window.list_toplevels() if type(x).__name__ == "Dialog" and hasattr(x, "pick"))
        self.assertTrue(d.old.get_active())         # suggests the sandbox being looked at
        self.assertEqual(d.pick.get_active_id(), "drawing")
        shot("dialog")
        d.destroy()
        wait()
        self.assertEqual(self.page(), "main")       # closing it leaves the manager open


if __name__ == "__main__":
    unittest.main()
