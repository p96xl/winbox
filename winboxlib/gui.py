import subprocess, threading, uuid
from pathlib import Path
import gi
gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk
from .core import FILES, FILES_HINT, NETWORKS, Box, WinboxError, all_boxes, looks_multi_file, suggest_name


class Dialog(Gtk.Window):
    def __init__(self, path, parent=None, box=None):
        """parent: the manager window, if it is open; box: the sandbox to suggest."""
        super().__init__(title="Run in a sandbox", resizable=False, border_width=18)
        self.path, self.failed = path, False
        self.set_icon_name("application-x-executable")
        if parent:
            self.set_transient_for(parent)
            self.set_modal(True)
            self.set_position(Gtk.WindowPosition.CENTER_ON_PARENT)
        else:
            self.set_position(Gtk.WindowPosition.CENTER)
            self.connect("destroy", Gtk.main_quit)
        self.stack = Gtk.Stack()
        self.add(self.stack)
        v = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        self.stack.add_named(v, "form")

        title = Gtk.Label(xalign=0)
        title.set_markup(f"<big><b>{GLib.markup_escape_text(Path(path).name)}</b></big>")
        title.set_ellipsize(3)
        title.set_max_width_chars(44)
        v.pack_start(title, 0, 0, 0)

        self.new = Gtk.RadioButton.new_with_mnemonic(None, "_New sandbox")
        self.name = Gtk.Entry(text=suggest_name(path), activates_default=True)
        self.old = Gtk.RadioButton.new_with_mnemonic_from_widget(self.new, "_Existing sandbox")
        self.pick = Gtk.ComboBoxText()
        boxes = [b for b in all_boxes() if not b.config["temporary"]]
        for b in boxes:
            self.pick.append(b.name, b.name)
        self.pick.set_active(0)
        if box:
            self.pick.set_active_id(box)
        self.temp = Gtk.RadioButton.new_with_mnemonic_from_widget(self.new, "_Throwaway (deleted when closed)")
        g = Gtk.Grid(column_spacing=12, row_spacing=8)
        g.attach(self.new, 0, 0, 1, 1)
        g.attach(self.name, 1, 0, 1, 1)
        if boxes:
            g.attach(self.old, 0, 1, 1, 1)
            g.attach(self.pick, 1, 1, 1, 1)
        g.attach(self.temp, 0, 2, 2, 1)
        v.pack_start(g, 0, 0, 4)

        self.net = Gtk.ComboBoxText()
        for k, label in NETWORKS.items():
            self.net.append(k, label)
        self.net.set_active_id("internet")
        self.netrow = Gtk.Box(spacing=12)
        self.netrow.pack_start(Gtk.Label(label="Network", xalign=0), 0, 0, 0)
        self.netrow.pack_start(self.net, 1, 1, 0)
        v.pack_start(self.netrow, 0, 0, 0)

        self.files = Gtk.ComboBoxText()
        for k, label in FILES.items():
            self.files.append(k, label)
        self.files.set_active_id("shared")
        self.filesrow = Gtk.Box(spacing=12)
        self.filesrow.pack_start(Gtk.Label(label="My files", xalign=0), 0, 0, 0)
        self.filesrow.pack_start(self.files, 1, 1, 0)
        v.pack_start(self.filesrow, 0, 0, 0)
        same = Gtk.SizeGroup(mode=Gtk.SizeGroupMode.HORIZONTAL)
        for r in (self.netrow, self.filesrow):
            same.add_widget(r.get_children()[0])
        self.warn = Gtk.Label(xalign=0, wrap=True, max_width_chars=44)
        self.warn.get_style_context().add_class("dim-label")
        v.pack_start(self.warn, 0, 0, 0)
        self.files.connect("changed", lambda w: self.warn.set_text(FILES_HINT[w.get_active_id()]))
        self.warn.set_text(FILES_HINT["shared"])

        self.folder = Gtk.CheckButton(label="Also copy the files next to it")
        self.folder.set_tooltip_text(f"Copies everything in {Path(path).parent} into the sandbox")
        v.pack_start(self.folder, 0, 0, 0)
        if looks_multi_file(path):
            hint = Gtk.Label(xalign=0, label="There are program files next to it. Tick this if it fails to start.")
            hint.get_style_context().add_class("dim-label")
            v.pack_start(hint, 0, 0, 0)

        row = Gtk.Box(spacing=8, halign=Gtk.Align.END)
        cancel, self.go = Gtk.Button(label="Cancel"), Gtk.Button(label="Run")
        cancel.connect("clicked", lambda *_: self.destroy())
        self.go.connect("clicked", self.run)
        self.go.get_style_context().add_class("suggested-action")
        self.go.set_can_default(True)
        row.pack_start(cancel, 0, 0, 0)
        row.pack_start(self.go, 0, 0, 0)
        v.pack_start(row, 0, 0, 0)
        self.set_default(self.go)

        w = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14, valign=Gtk.Align.CENTER)
        w.pack_start(Gtk.Spinner(active=True, height_request=36), 0, 0, 0)
        self.status = Gtk.Label(label="Starting the sandbox...")
        w.pack_start(self.status, 0, 0, 0)
        self.stack.add_named(w, "wait")
        for r in (self.new, self.old, self.temp):
            r.connect("toggled", self.refresh)
        self.show_all()
        if box and boxes and self.pick.get_active_id() == box:
            self.old.set_active(True)
        self.refresh()
        self.go.grab_focus()

    def refresh(self, *_):
        self.name.set_sensitive(self.new.get_active())
        self.pick.set_sensitive(self.old.get_active())
        for r in (self.netrow, self.filesrow, self.warn):     # an existing box keeps its settings
            r.set_sensitive(not self.old.get_active())

    def run(self, *_):
        folder, new = self.folder.get_active(), {"network": self.net.get_active_id(), "files": self.files.get_active_id()}
        if self.old.get_active():
            name, make = self.pick.get_active_id(), None
        elif self.temp.get_active():
            name, make = "temp-" + uuid.uuid4().hex[:8], {**new, "temporary": True}
        else:
            name, make = self.name.get_text().strip(), new
        try:
            box = Box(name)
            if make is not None and box.exists:
                raise WinboxError(f"A sandbox called '{name}' already exists.")
        except WinboxError as e:
            return self.error(str(e))
        if make is not None:
            self.status.set_text("Setting up a new sandbox. This takes a moment...")
        self.stack.set_visible_child_name("wait")

        def work():
            made = False
            try:
                if make is not None:
                    box.create(**make)
                    made = True
                box.launch(box.add_program(self.path, folder))
                GLib.idle_add(self.destroy)
            except Exception as e:
                if made and make.get("temporary"):
                    try:
                        box.delete()
                    except Exception:
                        pass
                GLib.idle_add(self.error, str(e))
        threading.Thread(target=work, daemon=True).start()

    def error(self, text):
        self.stack.set_visible_child_name("form")
        d = Gtk.MessageDialog(transient_for=self, modal=True, message_type=Gtk.MessageType.ERROR,
                              buttons=Gtk.ButtonsType.CLOSE, text="That didn't work", secondary_text=text)
        d.run()
        d.destroy()


def open_file(path):
    Dialog(path)
    Gtk.main()


def show_error(text):
    subprocess.run(["zenity", "--error", "--no-markup", "--title=Winbox", "--text=" + text])
