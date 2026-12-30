"""End-to-end checks using real Proton. Each test makes and deletes its own box."""
import os, shutil, signal, subprocess, tempfile, time, unittest
from pathlib import Path
from box import ROOT, RUNNERS, Box, Refused, winbox

class Boxes(unittest.TestCase):
    def box(self, **kw):
        b = Box(**{"network": "off", **kw})
        self.addCleanup(b.clean)
        return b

    def cmd(self, b, line):
        b.launch("cmd", ["/c", line], wait=True)

    def query(self, b):
        self.cmd(b, r"reg query HKCU\Software\WinboxTest > W:\q.txt")
        return (b.shared / "q.txt").read_text()

    def test_registry_is_per_box_and_undo(self):
        b = self.box()
        self.cmd(b, r"reg add HKCU\Software\WinboxTest /v v /d first /f")
        b.wait_closed()
        b.snapshot()
        self.cmd(b, r"reg add HKCU\Software\WinboxTest /v v /d second /f")
        self.assertIn("second", self.query(b))
        b.wait_closed()
        b.undo()
        self.assertIn("first", self.query(b))

    def test_two_programs_share_a_running_box(self):
        b = self.box()
        b.launch("notepad")
        self.cmd(b, r"tasklist > W:\t.txt")
        self.assertIn("notepad.exe", (b.shared / "t.txt").read_text().lower())
        self.assertTrue(b.running)
        with self.assertRaises(Refused):
            b.snapshot()
        b.stop()
        self.assertFalse(b.running)
        self.cmd(b, "exit")     # still starts after a forced stop

    def stop_saves(self, **kw):
        b = self.box(**kw)
        b.launch("notepad")
        self.cmd(b, r"reg add HKLM\Software\WinboxStop /v v /d kept /f")
        b.stop()
        self.assertFalse(b.running)
        self.cmd(b, r"reg query HKLM\Software\WinboxStop > W:\s.txt")
        self.assertIn("kept", (b.shared / "s.txt").read_text())

    def test_every_drive_has_the_disks_free_space(self):
        b = self.box()
        self.cmd(b, r"(dir C:\ & dir Z:\ & dir W:\) > W:\d.txt")
        free = [int(l.split()[-3].replace(",", "")) for l in (b.shared / "d.txt").read_text().splitlines() if l.strip().endswith("bytes free")]
        self.assertEqual(len(free), 3)
        self.assertLess(max(free) - min(free), 2 << 30, free)      # Z: is in memory, but must not say so

    def test_installers_with_more_files(self):
        b, t = self.box(), Path(tempfile.mkdtemp())
        self.addCleanup(lambda: (subprocess.run(["chmod", "-R", "u+w", t]), shutil.rmtree(t)))
        def installer(at, wants, out):
            at.parent.mkdir(parents=True, exist_ok=True)
            at.write_text(f'@echo off\r\ncd /d "%~dp0"\r\ntype {wants} > W:\\{out}\r\n')
        def got(program, out, *flags):
            winbox("run", *flags, b.name, program, code=True)
            return (b.shared / out).read_text().strip()
        for d in ("disc/data/sub", "cd/Disk2", "parts"): (t / d).mkdir(parents=True)
        for f in ("disc/data/sub/p.txt", "cd/Disk2/p.txt", "parts/setup-1.bin", "parts/private.bin"): (t / f).write_text("payload")
        (t / "disc/autorun.inf").write_text("[autorun]")
        installer(t / "disc/setup.bat", r"data\sub\p.txt", "top.txt")
        installer(t / "disc/bin/setup.bat", r"..\data\sub\p.txt", "up.txt")
        installer(t / "cd/Disk1/setup.bat", r"..\Disk2\p.txt", "two.txt")
        installer(t / "parts/setup.bat", "setup-1.bin", "parts.txt")
        installer(t / "parts/setup2.bat", "private.bin", "private.txt")
        subprocess.run(["chmod", "-R", "a-w", t / "disc"])         # as on a real disc
        self.assertEqual(got(t / "disc/setup.bat", "top.txt", "--with-folder"), "payload")
        self.assertEqual(got(t / "disc/bin/setup.bat", "up.txt", "--with-folder"), "payload")
        self.assertEqual(got(t / "cd/Disk1/setup.bat", "two.txt", "--with-folder"), "payload")
        self.assertEqual(got(t / "parts/setup.bat", "parts.txt"), "payload")
        self.assertNotIn("payload", got(t / "parts/setup2.bat", "private.txt"))    # other files stay out unless asked

    def test_setup_goes_on_after_a_restart(self):
        t = Path(tempfile.mkdtemp()); self.addCleanup(shutil.rmtree, t)
        (t / "data").mkdir(); (t / "data/p.txt").write_text("payload")
        key = r"Software\Microsoft\Windows\CurrentVersion\RunOnce"
        (t / "setup.bat").write_text("@echo off\r\n" + "".join(
            f'reg add {root}\\{key} /v Next{i} /d "cmd /c \\"%~dp0part2.bat\\" {i}" /f {view}\r\n'
            for i, (root, view) in enumerate([("HKCU", ""), ("HKLM", ""), ("HKLM", "/reg:32")])))
        (t / "part2.bat").write_text('@echo off\r\ncd /d "%~dp0"\r\ntype data\\p.txt > W:\\done%1.txt\r\necho x>> W:\\times%1.txt\r\n')
        b = self.box()
        winbox("run", "--with-folder", b.name, t / "setup.bat", code=True)
        end = time.time() + 40
        while len(list(b.shared.glob("times*.txt"))) < 3 and time.time() < end: time.sleep(.2)
        self.assertEqual({f.name: f.read_text().strip() for f in b.shared.glob("done*.txt")}, {f"done{i}.txt": "payload" for i in range(3)})
        time.sleep(1); b.wait_closed(); time.sleep(3)
        self.assertFalse(b.running)                             # and it stops there
        self.assertEqual([f.read_text().split() for f in b.shared.glob("times*.txt")], [["x"]] * 3)
        self.assertFalse((b.home / "incoming").exists())

    def test_report_says_why_a_setup_failed(self):
        t = Path(tempfile.mkdtemp()); self.addCleanup(shutil.rmtree, t)
        (t / "setup.bat").write_text("@echo off\r\necho Step 1 ok> %TEMP%\\app_install.log\r\necho ERROR: needs Windows 12>> %TEMP%\\app_install.log\r\nexit 3\r\n")
        secret = t / "secret.log"; secret.write_text("ERROR: private\n")
        b = self.box()
        self.assertIn("recognised no cause", winbox("log", b.name))
        winbox("run", b.name, t / "setup.bat", code=True)
        os.symlink(secret, b.home / "prefix/pfx/drive_c/users/steamuser/AppData/Local/Temp/link.log")
        r = winbox("log", b.name)
        self.assertIn('own log says: "ERROR: needs Windows 12" (app_install.log)', r.split("PROGRAMS")[0])
        self.assertIn("setup.bat ended with error code 3", r)
        self.assertNotIn("private", r)                          # a sandbox can't make the report show the user's files
        self.assertNotIn(str(Path.home()), r)
        b.wait_closed(); self.cmd(b, "exit")
        self.assertTrue((b.dir / "last.1.log").exists())        # the log of the time before stays

    def test_missing_microsoft_parts_can_be_added(self):
        t = Path(tempfile.mkdtemp()); self.addCleanup(shutil.rmtree, t)
        # what .NET programs say when they don't find their .NET, and one with nonsense in it
        (t / "app.bat").write_text("@echo off\r\necho https://aka.ms/dotnet-core-applaunch?missing_runtime=true^&arch=x64^&rid=win-x64^&apphost_version=8.0.15\r\n"
                                   "echo https://aka.ms/dotnet-core-applaunch?arch=x64;calc^&apphost_version=../9.0\r\n:wait\r\nif not exist W:\\done goto wait\r\nexit 1\r\n")
        b = self.box()
        p = subprocess.Popen([ROOT / "winbox", "run", b.name, t / "app.bat"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); self.addCleanup(p.kill)
        end = time.time() + 40
        while "needs Microsoft .NET 8, which isn't in this sandbox yet" not in winbox("log", b.name):
            self.assertLess(time.time(), end); time.sleep(0.5)
        self.assertNotIn("NET 9", winbox("log", b.name).split("TECHNICAL")[0])
        winbox("add", b.name, "vc2013")                       # while the program that needs it is still open
        self.assertIsNone(p.poll())
        self.assertTrue((b.home / "prefix/pfx/drive_c/windows/syswow64/mfc120.dll").exists())
        self.assertNotIn("Install", winbox("list"))
        (b.home / "prefix/pfx/drive_c/Program Files/dotnet/shared/Microsoft.WindowsDesktop.App/8.0.1").mkdir(parents=True)
        self.assertIn(".NET 8, which is in this sandbox now", winbox("log", b.name))
        for bad in ("dotnet3", "dotnet8/../x", "vc1999"):     # not offered by Microsoft any more, or not a part
            self.assertNotEqual(subprocess.run([ROOT / "winbox", "add", b.name, bad], capture_output=True).returncode, 0, bad)

    @unittest.skipUnless((RUNNERS / "adobe-lindobe-0.9.3/setup.bat").exists(), "needs LinDobe, which Winbox gets with the first Adobe program")
    def test_adobe_programs_get_their_engine(self):
        t = Path(tempfile.mkdtemp()); self.addCleanup(shutil.rmtree, t)
        def program(signer):        # just enough of a signed .exe
            pe = b"PE\0\0" + bytes(20) + (0x20b).to_bytes(2, "little") + bytes(110 + 32)
            head = b"MZ" + bytes(58) + (64).to_bytes(4, "little") + pe
            return head + (len(head) + 8).to_bytes(4, "little") + (500).to_bytes(4, "little") + signer.ljust(500, b"\0")
        (t / "adobe.exe").write_bytes(program(b"Adobe Inc.")); (t / "other.exe").write_bytes(program(b"Someone Else"))
        a, b = self.box(), self.box()
        winbox("run", a.name, t / "adobe.exe", code=True)
        self.assertIn("adobe-lindobe", winbox("config", a.name))
        winbox("run", b.name, t / "other.exe", code=True)
        self.assertNotIn("lindobe", winbox("config", b.name))
        winbox("run", b.name, t / "adobe.exe", code=True)           # Windows is set up in it already: stays as it is
        self.assertNotIn("lindobe", winbox("config", b.name))
        winbox("stop", a.name)                                      # writes the registry
        self.assertIn("Selawik", (a.home / "prefix/pfx/user.reg").read_text(errors="replace"))

    def test_same_program_in_two_boxes_can_be_told_apart(self):
        def add(box):
            menu = box.home / "prefix/pfx/drive_c/ProgramData/Microsoft/Windows/Start Menu"
            menu.mkdir(parents=True); (menu / f"Twin {tag}.lnk").write_bytes(b"")
            winbox("snapshot", box.name); winbox("undo", box.name)      # reads the start menu again, without starting Proton
        def names():
            apps = Path.home() / ".local/share/applications"
            return sorted(l for f in apps.glob("winbox-test-*.desktop") for l in f.read_text().split("\n") if l.startswith(f"Name=Twin {tag}"))
        a, b = self.box(), self.box()
        tag = a.name[5:]
        add(a); self.assertEqual(names(), [f"Name=Twin {tag}"])
        add(b); self.assertEqual(names(), sorted(f"Name=Twin {tag} ({x.name})" for x in (a, b)))
        winbox("delete", b.name); self.assertEqual(names(), [f"Name=Twin {tag}"])

    def test_stop_keeps_registry_proton(self):
        self.stop_saves()

    @unittest.skipUnless((RUNNERS / "wine-12.0-rc2").exists(), "needs the plain Wine build")
    def test_stop_keeps_registry_plain_wine(self):
        self.stop_saves(proton="wine-12.0-rc2")

    def test_sandbox_dies_with_its_supervisor(self):
        self.dies("internet")

    def test_sandbox_dies_with_its_supervisor_offline(self):
        self.dies("off")

    def dies(self, network):
        b = self.box(network=network)
        b.launch("notepad")
        mark = str(b.home).encode()
        def left():
            n = 0
            for p in Path("/proc").glob("[0-9]*/cmdline"):
                try: n += mark in p.read_bytes()
                except OSError: pass
            return n
        self.assertGreater(left(), 0)
        os.kill(b.pid, signal.SIGKILL)
        end = time.time() + 5
        while left() and time.time() < end: time.sleep(0.1)
        self.assertEqual(left(), 0)

    def test_leftover_helpers_do_not_keep_a_box_open(self):
        os.environ["WINBOX_QUIET"] = "6"
        self.addCleanup(os.environ.pop, "WINBOX_QUIET")
        b = self.box()
        # ping has no window; start returns at once, so this is a helper nobody is waiting for
        self.cmd(b, "start /b ping -n 600 127.0.0.1")
        time.sleep(4)
        self.assertTrue(b.running)
        end = time.time() + 35
        while b.running and time.time() < end: time.sleep(0.5)
        self.assertFalse(b.running)
        self.assertIn("only background helpers left", b.log.read_text())

    @staticmethod
    def of(maps, b, name):
        """Is this process called name, and does it belong to box b?"""
        try:
            pid = int(maps.parent.name)
            if name not in (maps.parent / "comm").read_text():
                return False
            while pid > 1:
                if pid == b.pid:
                    return True
                pid = int(Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[1])
        except (OSError, ValueError):
            pass
        return False

    def test_open_window_keeps_a_box_open(self):
        os.environ["WINBOX_QUIET"] = "8"      # longer than a window takes to appear while all tests run at once
        self.addCleanup(os.environ.pop, "WINBOX_QUIET")
        b = self.box()
        self.cmd(b, "start notepad")
        seen, end = [], time.time() + 25
        while time.time() < end and b.running:
            n = (b.dir / "windows").read_text().strip() if (b.dir / "windows").exists() else "-"
            if not seen or seen[-1][1] != n: seen.append((round(end - time.time(), 1), n))
            time.sleep(.2)
        self.assertTrue(b.running, f"closed with {end - time.time():.1f} s to go; windows: {seen}\n" + "\n".join(l for l in b.log.read_text(errors="replace").splitlines() if "pressure-vessel" not in l)[-1500:])
        # and the late-move filter is in place in it
        maps = [f.read_text() for f in Path("/proc").glob("[0-9]*/maps") if self.of(f, b, "notepad")]
        self.assertTrue(maps and any("steady.so" in m for m in maps))

    def test_changed_settings_apply_once_only_helpers_are_left(self):
        b = self.box()
        self.cmd(b, "start /b ping -n 600 127.0.0.1")
        b.configure(env={"WBTEST": "new"})
        self.cmd(b, r"echo %WBTEST%> W:\e.txt")
        self.assertIn("new", (b.shared / "e.txt").read_text())

    def test_files_setting(self):
        """shared: nothing of the user's; folders: their Documents and so on; home: more, but nothing hidden."""
        t = Path(tempfile.mkdtemp(prefix="wbhome-")); self.addCleanup(shutil.rmtree, t)
        for d in (".config", ".ssh", "Dokumente", "Downloads", "Projects", "bin"): (t / d).mkdir()
        (t / ".config/user-dirs.dirs").write_text('XDG_DOCUMENTS_DIR="$HOME/Dokumente"\nXDG_DOWNLOAD_DIR="$HOME/Downloads"\nXDG_MUSIC_DIR="$HOME/"\n')
        for f in ("Dokumente/mine.txt", ".ssh/key", "Projects/p.txt", "bin/tool"): (t / f).write_text("x")
        b = self.box()
        look = r"(dir /b C:\users\%USERNAME%\Documents & dir /b H:\ & dir /b H:\Projects & dir /b /a H:\.ssh & echo end) > W:\see.txt 2>nul"
        fake = tempfile.TemporaryDirectory(); self.addCleanup(fake.cleanup)
        # xdg-user-dir reads $HOME from its file: give the supervisor one that answers for the pretend home
        (Path(fake.name) / "xdg-user-dir").write_text(f"#!/bin/sh\nHOME={t} XDG_CONFIG_HOME={t}/.config exec /usr/bin/xdg-user-dir \"$@\"\n")
        (Path(fake.name) / "xdg-user-dir").chmod(0o755)
        os.environ.update(WINBOX_HOME=str(t), PATH=fake.name + ":" + os.environ["PATH"])
        self.addCleanup(lambda: (os.environ.pop("WINBOX_HOME"), os.environ.update(PATH=os.environ["PATH"].split(":", 1)[1])))
        seen = {}
        for mode in ("shared", "folders", "home", "shared"):
            b.configure(files=mode)
            self.cmd(b, look)
            if mode != "shared": self.cmd(b, r"echo hi> C:\users\%USERNAME%\Documents\from-" + mode + ".txt")
            b.stop()
            seen[mode] = (b.shared / "see.txt").read_text().split()
            base = seen.setdefault("base", seen["shared"])
        self.assertEqual(seen["shared"], seen["base"])      # the same again once switched off
        self.assertNotIn("mine.txt", seen["shared"])
        self.assertIn("mine.txt", seen["folders"]); self.assertIn("Downloads", seen["folders"])
        self.assertNotIn("Projects", seen["folders"]); self.assertNotIn("p.txt", seen["folders"])
        self.assertIn("mine.txt", seen["home"]); self.assertIn("p.txt", seen["home"])
        self.assertFalse({"key", ".ssh", ".config", "bin"} & set(seen["home"]))
        self.assertEqual((t / "Dokumente/from-folders.txt").read_text().strip(), "hi")
        self.assertTrue((t / "Dokumente/from-home.txt").exists())
        # Windows must not leave folders of its own in the user's Documents, not even when a sandbox starts out this way
        new = self.box(files="folders", temporary=True); self.cmd(new, r"echo new> C:\users\%USERNAME%\Documents\new.txt")
        end = time.time() + 20
        while new.exists and time.time() < end: time.sleep(.2)      # it deletes itself
        self.assertEqual(sorted(f.name for f in (t / "Dokumente").iterdir()), ["from-folders.txt", "from-home.txt", "mine.txt", "new.txt"])
        self.assertFalse(list(b.home.rglob("from-*.txt")))  # really in the user's folder, not in the box
        b.delete()
        self.assertTrue((t / "Dokumente/mine.txt").exists() and (t / "Projects/p.txt").exists())

    def test_throwaway_deletes_itself(self):
        b = self.box(temporary=True)
        self.cmd(b, "exit")
        end = time.time() + 30
        while b.dir.exists() and time.time() < end: time.sleep(0.3)
        self.assertFalse(b.dir.exists())

    def test_original_file_is_not_exposed(self):
        with tempfile.TemporaryDirectory() as t:
            f, other = Path(t, "a.bat"), Path(t, "private.txt")
            f.write_text("@dir /b %~dp0 > W:\\d.txt\r\n@echo changed > %0\r\n"); other.write_text("x")
            before = f.read_text()
            b = self.box()
            winbox("run", b.name, f)
            self.assertNotIn("private", (b.shared / "d.txt").read_text())
            self.assertEqual(f.read_text(), before)

if __name__ == "__main__":
    unittest.main()
