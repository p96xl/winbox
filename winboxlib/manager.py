"""The Winbox window: every sandbox, its programs and its settings, without a terminal."""
import re, subprocess, sys, threading
from pathlib import Path
import gi
gi.require_version("Gdk", "3.0")
gi.require_version("Gtk", "3.0")
from gi.repository import Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango
from .core import FILES, FILES_HINT, LIB, NETWORKS, TYPES, Box, WinboxError, all_boxes, ready, runners

TOOLS = [("Remove programs", ["uninstaller"]), ("Control Panel", ["control"]), ("Task Manager", ["taskmgr"]),
         ("Registry Editor", ["regedit"]), ("Wine settings", ["winecfg"])]


def size_text(path):
    r = subprocess.run(["du", "-sk", path], capture_output=True, text=True)
    kb = int((r.stdout.split() or ["0"])[0])
    return f"{kb / 1048576:.1f} GB" if kb > 1048576 else f"{max(1, kb // 1024)} MB"


def label(text, dim=False, **kw):
    l = Gtk.Label(label=text, xalign=0, **kw)
    if dim:
        l.get_style_context().add_class("dim-label")
    return l


def icon(name, size):
    if name.startswith("/"):
        try:
            return Gtk.Image.new_from_pixbuf(GdkPixbuf.Pixbuf.new_from_file_at_size(name, size, size))
        except GLib.Error:
            name = "application-x-executable"
    i = Gtk.Image.new_from_icon_name(name, Gtk.IconSize.DIALOG)
    i.set_pixel_size(size)
    return i


class Manager(Gtk.ApplicationWindow):
    def __init__(self, app):
        super().__init__(application=app, title="Winbox", default_width=860, default_height=560)
        self.set_icon_name("application-x-executable")
        self.box, self.state, self.filling, self.busy = None, None, False, set()
        bar = Gtk.HeaderBar(title="Winbox", show_close_button=True)
        self.set_titlebar(bar)
        self.add_btn = Gtk.Button(label="Run a program...")
        self.add_btn.get_style_context().add_class("suggested-action")
        self.add_btn.set_tooltip_text("Pick a Windows program or installer (.exe, .msi, .bat)")
        self.add_btn.connect("clicked", self.pick_file)
        self.new_btn = Gtk.Button(label="New sandbox")
        self.new_btn.connect("clicked", self.new_box)
        bar.pack_start(self.add_btn)
        bar.pack_start(self.new_btn)

        self.pages = Gtk.Stack()
        self.add(self.pages)
        self.pages.add_named(self.setup_page(), "setup")
        self.pages.add_named(self.empty_page(), "empty")
        self.pages.add_named(self.main_page(), "main")
        # Dropping a program anywhere on the window works like double-clicking it.
        self.drag_dest_set(Gtk.DestDefaults.ALL, [], Gdk.DragAction.COPY)
        self.drag_dest_add_uri_targets()
        self.connect("drag-data-received", self.dropped)
        self.show_all()
        self.refresh()
        timer = GLib.timeout_add_seconds(2, self.refresh)
        self.connect("destroy", lambda *_: GLib.source_remove(timer))

    # ---- pages -----------------------------------------------------------
    def centered(self, *widgets):
        v = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14, valign=Gtk.Align.CENTER, halign=Gtk.Align.CENTER, margin=30)
        for w in widgets:
            v.pack_start(w, 0, 0, 0)
        return v

    def heading(self, text):
        l = Gtk.Label()
        l.set_markup(f"<big><b>{GLib.markup_escape_text(text)}</b></big>")
        return l

    def setup_page(self):
        self.setup_text = Gtk.Label(label="Winbox needs to download the parts that run Windows programs.\nAbout 1 GB, one time only.",
                                    justify=Gtk.Justification.CENTER, wrap=True, max_width_chars=60)
        self.setup_btn = Gtk.Button(label="Download and set up", halign=Gtk.Align.CENTER)
        self.setup_btn.get_style_context().add_class("suggested-action")
        self.setup_btn.connect("clicked", self.run_setup)
        self.setup_bar = Gtk.ProgressBar(no_show_all=True)
        return self.centered(self.heading("One more step"), self.setup_text, self.setup_btn, self.setup_bar)

    def empty_page(self):
        b = Gtk.Button(label="Run a program...", halign=Gtk.Align.CENTER)
        b.connect("clicked", self.pick_file)
        return self.centered(icon("application-x-executable", 64), self.heading("Drop a Windows program here"),
                             Gtk.Label(label="Or double-click any .exe or .msi file in your file manager.\n"
                                       "Each program runs in a sandbox with its own C: drive, away from your files.",
                                       justify=Gtk.Justification.CENTER), b)

    def main_page(self):
        paned = Gtk.Paned()
        side = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER, width_request=210)
        self.list = Gtk.ListBox()
        self.list.get_style_context().add_class("sidebar")
        self.list.connect("row-selected", lambda _, r: r and self.show_box(r.box))
        side.add(self.list)
        paned.pack1(side, False, False)

        v = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12, margin=18)
        top = Gtk.Box(spacing=10)
        names = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        self.title = Gtk.Label(xalign=0)
        self.sub = label("", dim=True)
        names.pack_start(self.title, 0, 0, 0)
        names.pack_start(self.sub, 0, 0, 0)
        top.pack_start(names, 1, 1, 0)
        self.stop_btn = Gtk.Button(label="Close all programs", valign=Gtk.Align.CENTER)
        self.stop_btn.connect("clicked", self.stop)
        folder = Gtk.Button(label="Shared folder", valign=Gtk.Align.CENTER)
        folder.set_tooltip_text("This sandbox's own folder in your home folder. Programs see it as drive W:")
        folder.connect("clicked", self.open_folder)
        top.pack_end(self.menu_button(), 0, 0, 0)
        top.pack_end(folder, 0, 0, 0)
        top.pack_end(self.stop_btn, 0, 0, 0)
        v.pack_start(top, 0, 0, 0)

        self.note = Gtk.InfoBar(no_show_all=True)
        self.note_text = label("")
        self.note_text.show()
        self.note.get_content_area().add(self.note_text)
        v.pack_start(self.note, 0, 0, 0)

        tabs = Gtk.Stack(transition_type=Gtk.StackTransitionType.CROSSFADE)
        switch = Gtk.StackSwitcher(stack=tabs, halign=Gtk.Align.START)
        v.pack_start(switch, 0, 0, 0)
        v.pack_start(tabs, 1, 1, 0)
        scroll = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER)
        self.apps = Gtk.FlowBox(selection_mode=Gtk.SelectionMode.NONE, valign=Gtk.Align.START, max_children_per_line=6,
                                column_spacing=6, row_spacing=6)
        scroll.add(self.apps)
        tabs.add_titled(scroll, "apps", "Programs")
        tabs.add_titled(self.settings_page(), "settings", "Settings")
        paned.pack2(v, True, False)
        return paned

    def settings_page(self):
        g = Gtk.Grid(column_spacing=18, row_spacing=12, margin_top=6)
        self.net = Gtk.ComboBoxText(hexpand=True)
        for k, text in NETWORKS.items():
            self.net.append(k, text)
        self.files = Gtk.ComboBoxText()
        for k, text in FILES.items():
            self.files.append(k, text)
        self.files_hint = label("", dim=True, wrap=True, max_width_chars=38)
        self.files.connect("changed", lambda w: self.files_hint.set_text(FILES_HINT[w.get_active_id()]))
        self.wine = Gtk.ComboBoxText()
        self.sound, self.web, self.linger = (Gtk.Switch(halign=Gtk.Align.START) for _ in range(3))
        rows = [("Network", self.net, "What programs in this sandbox may reach"),
                ("My files", self.files, self.files_hint),
                ("Sound and microphone", self.sound, "Programs that can play sound can also use the microphone"),
                ("Open web pages in your browser", self.web, "Winbox asks before it opens anything"),
                ("Keep running in the background", self.linger, "Otherwise it closes about a minute after its last window"),
                ("Runs with", self.wine, "Change this only if a program doesn't work")]
        for i, (name, w, hint) in enumerate(rows):
            t = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=1)
            t.pack_start(label(name), 0, 0, 0)
            t.pack_start(hint if isinstance(hint, Gtk.Label) else label(hint, dim=True, wrap=True, max_width_chars=38), 0, 0, 0)
            w.set_valign(Gtk.Align.CENTER)
            g.attach(t, 0, i, 1, 1)
            g.attach(w, 1, i, 1, 1)
        self.net.connect("changed", lambda w: self.save(network=w.get_active_id()))
        self.files.connect("changed", lambda w: self.save(files=w.get_active_id()))
        self.wine.connect("changed", lambda w: self.save(proton=w.get_active_id()))
        self.sound.connect("notify::active", lambda w, _: self.save(sound=w.get_active()))
        self.linger.connect("notify::active", lambda w, _: self.save(linger=w.get_active()))
        self.web.connect("notify::active", lambda w, _: self.save(browser="ask" if w.get_active() else "off"))
        s = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER)
        s.add(g)
        return s

    def menu_button(self):
        m = Gtk.Menu()

        def item(text, f, *a):
            i = Gtk.MenuItem(label=text)
            i.connect("activate", lambda *_: f(*a))
            m.append(i)
            return i
        for text, cmd in TOOLS:
            item(text, self.tool, cmd)
        m.append(Gtk.SeparatorMenuItem())
        item("Save a copy to go back to", self.snapshot)
        self.undo_item = item("Go back to the saved copy...", self.undo)
        item("Show the log", self.show_log)
        m.append(Gtk.SeparatorMenuItem())
        item("Delete this sandbox...", self.delete)
        m.show_all()
        b = Gtk.MenuButton(popup=m, valign=Gtk.Align.CENTER)
        b.set_tooltip_text("Tools, saved copies and delete")
        return b

    # ---- keeping the window up to date -----------------------------------
    def refresh(self, *_):
        if not ready():
            self.pages.set_visible_child_name("setup")
            self.add_btn.set_sensitive(False)
            self.new_btn.set_sensitive(False)
            return True
        self.add_btn.set_sensitive(True)
        self.new_btn.set_sensitive(True)
        boxes = []
        for b in all_boxes():
            try:
                boxes.append((b, b.running, b.config, b.apps, bool([s for s in b.snapshots() if not s.name.endswith("-before-undo")])))
            except (OSError, ValueError):
                pass            # being deleted right now
        state = [(b.name, run, c, apps, snap, b.name in self.busy) for b, run, c, apps, snap in boxes]
        if state == self.state:
            return True
        self.state = state
        if not boxes:
            self.box = None
            self.pages.set_visible_child_name("empty")
            return True
        want = self.box.name if self.box else None
        for r in self.list.get_children():
            self.list.remove(r)
        pick = None
        for b, run, c, *_ in boxes:
            row = Gtk.ListBoxRow()
            row.box = b
            h = Gtk.Box(spacing=8, margin=10)
            name = label(b.name, ellipsize=Pango.EllipsizeMode.END)
            h.pack_start(name, 1, 1, 0)
            if run:
                h.pack_end(label("running", dim=True), 0, 0, 0)
            row.add(h)
            self.list.add(row)
            if b.name == want or pick is None:
                pick = row
        self.list.show_all()
        self.pages.set_visible_child_name("main")
        self.list.select_row(pick)
        return True

    def show_box(self, box):
        changed = not self.box or self.box.name != box.name
        self.box, self.filling = box, True
        try:
            c, run, apps = box.config, box.running, box.apps
        except (OSError, ValueError):
            self.filling = False
            return
        self.title.set_markup(f"<big><b>{GLib.markup_escape_text(box.name)}</b></big>")
        if changed:
            self.sub.set_text("")
            self.note.hide()
            self.count_size(box)
        if box.name in self.busy:
            self.tell("Working...")
        self.stop_btn.set_visible(run)
        self.undo_item.set_sensitive(any(not s.name.endswith("-before-undo") for s in box.snapshots()))
        self.net.set_active_id(c["network"])
        self.files.set_active_id(c["files"])
        self.wine.remove_all()
        for n in dict.fromkeys([*runners(), c["proton"] or ""]):
            if n:
                self.wine.append(n, n)
        self.wine.set_active_id(c["proton"])
        self.sound.set_active(c["sound"])
        self.web.set_active(c["browser"] != "off")
        self.linger.set_active(c["linger"])
        for w in self.apps.get_children():
            self.apps.remove(w)
        for key, a in sorted(apps.items(), key=lambda x: x[1]["name"].lower()):
            b = Gtk.Button(relief=Gtk.ReliefStyle.NONE)
            v = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6, width_request=110)
            v.pack_start(icon(a["icon"], 48), 0, 0, 0)
            v.pack_start(Gtk.Label(label=a["name"], wrap=True, max_width_chars=14, lines=2, ellipsize=Pango.EllipsizeMode.END,
                                   justify=Gtk.Justification.CENTER), 0, 0, 0)
            b.add(v)
            b.set_tooltip_text(f"Open {a['name']}")
            b.connect("clicked", lambda _, t=a["target"], n=a["name"]: self.launch(n, t))
            self.apps.add(b)
        if not apps:
            self.apps.add(label("No programs yet. Drop an installer or a program on this window.", dim=True))
        self.apps.show_all()
        self.filling = False

    def count_size(self, box):
        def work():
            t = size_text(box.dir)
            GLib.idle_add(lambda: self.box and self.box.name == box.name and self.sub.set_text(f"Uses {t}") and None)
        threading.Thread(target=work, daemon=True).start()

    def tell(self, text, bad=False):
        self.note.set_message_type(Gtk.MessageType.WARNING if bad else Gtk.MessageType.INFO)
        self.note_text.set_text(text)
        self.note_text.set_line_wrap(True)
        self.note.show()

    # ---- doing things ----------------------------------------------------
    def background(self, start, work, done=""):
        """Run work() off the main loop; show start, then done or the error."""
        box = self.box
        self.tell(start)
        self.busy.add(box.name)

        def finish(text, bad):
            self.busy.discard(box.name)
            self.state = None
            self.refresh()
            if self.box and self.box.name == box.name:
                self.tell(text, bad) if text else self.note.hide()
            if self.box and self.box.name == box.name:
                self.count_size(box)

        def run():
            try:
                work()
                GLib.idle_add(finish, done, False)
            except Exception as e:
                GLib.idle_add(finish, str(e), True)
        threading.Thread(target=run, daemon=True).start()

    def launch(self, name, target):
        box = self.box
        self.background(f"Opening {name}...", lambda: box.launch(target))

    def tool(self, cmd):
        box = self.box
        self.background("Opening...", lambda: box.launch(cmd[0], cmd[1:]))

    def save(self, **kw):
        if self.filling or not self.box or None in kw.values():
            return
        try:
            self.box.configure(**kw)
            self.state = None
            self.tell("Saved. Takes effect the next time this sandbox starts." if self.box.running else "Saved.")
        except WinboxError as e:
            self.tell(str(e), True)

    def ask(self, text, detail, yes):
        d = Gtk.MessageDialog(transient_for=self, modal=True, message_type=Gtk.MessageType.QUESTION, text=text, secondary_text=detail)
        d.add_button("Cancel", Gtk.ResponseType.CANCEL)
        d.add_button(yes, Gtk.ResponseType.OK).get_style_context().add_class("destructive-action")
        d.set_default_response(Gtk.ResponseType.CANCEL)
        ok = d.run() == Gtk.ResponseType.OK
        d.destroy()
        return ok

    def stop(self, *_):
        box = self.box
        if self.ask(f"Close everything in {box.name}?", "Anything not saved in its programs is lost.", "Close all"):
            self.background("Closing...", box.stop)

    def snapshot(self):
        box = self.box
        self.background("Saving a copy. Big sandboxes take a while...", box.snapshot, "Saved a copy.")

    def undo(self):
        box = self.box
        when = [s.name for s in box.snapshots() if not s.name.endswith("-before-undo")][-1]
        when = f"{when[:4]}-{when[4:6]}-{when[6:8]} {when[9:11]}:{when[11:13]}"
        if self.ask(f"Take {box.name} back to {when}?", "Programs and settings added since then go away. Files in the shared folder stay.", "Go back"):
            self.background("Going back...", box.undo, f"Back to {when}.")

    def delete(self):
        box = self.box
        if self.ask(f"Delete {box.name}?", "Its programs, their settings and its saved copies are deleted for good.\n"
                    f"Files in {box.shared} are kept.", "Delete"):
            def work():
                if box.running:
                    box.stop()
                box.delete()
            self.background("Deleting...", work)

    def open_folder(self, *_):
        self.box.shared.mkdir(parents=True, exist_ok=True)
        subprocess.Popen(["xdg-open", self.box.shared], stdin=subprocess.DEVNULL, start_new_session=True)

    def show_log(self):
        d = Gtk.Dialog(title=f"Log of {self.box.name}", transient_for=self, default_width=760, default_height=460)
        try:
            with open(self.box.log, "rb") as f:
                f.seek(max(0, self.box.log.stat().st_size - 200000))
                text = f.read().decode("utf-8", "replace").replace("\0", "")
        except OSError:
            text = "This sandbox has not run yet."
        view = Gtk.TextView(editable=False, monospace=True, margin=8)
        view.get_buffer().set_text(text)
        s = Gtk.ScrolledWindow()
        s.add(view)
        d.get_content_area().pack_start(s, 1, 1, 0)
        d.show_all()

    def new_box(self, *_):
        d = Gtk.Dialog(title="New sandbox", transient_for=self, modal=True, resizable=False)
        d.add_button("Cancel", Gtk.ResponseType.CANCEL)
        d.add_button("Create", Gtk.ResponseType.OK).get_style_context().add_class("suggested-action")
        d.set_default_response(Gtk.ResponseType.OK)
        g = Gtk.Grid(column_spacing=12, row_spacing=10, margin=16)
        name = Gtk.Entry(activates_default=True, placeholder_text="for example: office")
        net = Gtk.ComboBoxText()
        for k, text in NETWORKS.items():
            net.append(k, text)
        net.set_active_id("internet")
        for i, (t, w) in enumerate((("Name", name), ("Network", net), ("My files", files))):
            g.attach(label(t), 0, i, 1, 1)
            g.attach(w, 1, i, 1, 1)
        files = Gtk.ComboBoxText()
        for k, text in FILES.items():
            files.append(k, text)
        files.set_active_id("shared")
        hint = label(FILES_HINT["shared"], dim=True, wrap=True, max_width_chars=40)
        files.connect("changed", lambda w: hint.set_text(FILES_HINT[w.get_active_id()]))
        problem = label("", wrap=True, max_width_chars=40)
        g.attach(hint, 0, 3, 2, 1)
        g.attach(problem, 0, 4, 2, 1)
        d.get_content_area().add(g)
        d.show_all()
        while d.run() == Gtk.ResponseType.OK:
            try:
                self.box = Box(re.sub(r"\s+", "-", name.get_text().strip().lower())).create(network=net.get_active_id(), files=files.get_active_id())
                self.state = None
                self.refresh()
                break
            except WinboxError as e:
                problem.set_text(str(e))
        d.destroy()

    def pick_file(self, *_):
        d = Gtk.FileChooserDialog(title="Pick a Windows program", transient_for=self, action=Gtk.FileChooserAction.OPEN)
        d.add_button("Cancel", Gtk.ResponseType.CANCEL)
        d.add_button("Open", Gtk.ResponseType.OK)
        f = Gtk.FileFilter()
        f.set_name("Windows programs")
        for t in TYPES:
            f.add_pattern("*" + "".join(f"[{c}{c.upper()}]" if c.isalpha() else c for c in t))
        d.add_filter(f)
        downloads = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DOWNLOAD)
        if downloads:
            d.set_current_folder(downloads)
        path = d.get_filename() if d.run() == Gtk.ResponseType.OK else None
        d.destroy()
        if path:
            self.open_program(path)

    def dropped(self, _w, _ctx, _x, _y, data, _info, _time):
        for uri in data.get_uris()[:1]:
            path = Gio.File.new_for_uri(uri).get_path()
            if path and Path(path).suffix.lower() in TYPES:
                self.open_program(path)
            else:
                self.ask_error("Winbox runs .exe, .msi, .bat and .cmd files.")

    def ask_error(self, text):
        d = Gtk.MessageDialog(transient_for=self, modal=True, message_type=Gtk.MessageType.ERROR, buttons=Gtk.ButtonsType.CLOSE, text=text)
        d.run()
        d.destroy()

    def open_program(self, path):
        from .gui import Dialog
        Dialog(path, self, self.box.name if self.box else None)

    def run_setup(self, *_):
        self.setup_btn.set_sensitive(False)
        self.setup_bar.show()
        p = subprocess.Popen([sys.executable, "-u", str(LIB.parent / "winbox"), "setup"], stdin=subprocess.DEVNULL,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", bufsize=1)
        pulse = GLib.timeout_add(150, lambda: self.setup_bar.pulse() or True)
        lines = []

        def say(line):
            self.setup_text.set_text(line[:120])

        def done():
            GLib.source_remove(pulse)
            self.setup_bar.hide()
            self.setup_btn.set_sensitive(True)
            if p.returncode:
                self.setup_btn.set_label("Try again")
                self.setup_text.set_text("Setting up didn't work:\n" + "\n".join(lines[-4:]))
            self.state = None
            self.refresh()

        def read():
            for line in p.stdout:
                line = line.strip()
                if line:
                    lines.append(line)
                    GLib.idle_add(say, line)
            p.wait()
            GLib.idle_add(done)
        threading.Thread(target=read, daemon=True).start()


def main():
    app = Gtk.Application(application_id="io.github.p96xl.Winbox")
    app.connect("activate", lambda a: (a.get_active_window() or Manager(a)).present())
    return app.run([])
