"""The browser link, both ways, through real Windows calls."""
import os, tempfile, time, unittest, uuid
from pathlib import Path
from box import RUNNERS, Box, Refused, winbox

class Rules(unittest.TestCase):
    def test_urls(self):
        self.assertEqual(winbox("_check-url", "https://accounts.google.com/o?a=1&b=%20"), "accounts.google.com")
        for bad in ("http://a.com", "file:///etc/passwd", "https://a.com@evil.com/", "https://192.168.1.1/", "https://localhost/",
                    "--help", "https://a.com/\n", "https://a.com/ x", 'https://a.com/"', "https://[::1]/", "javascript:1", "https://a.com:99999/", "https://a.com:x/", "https://.com/", "https://a/", ""):
            self.assertEqual(winbox("_check-url", bad), "", bad)
    def test_schemes(self):
        winbox("_check-scheme", "adskidmgr")
        for bad in ("https", "mailto", "file", "a b", ""):
            with self.assertRaises(Refused): winbox("_check-scheme", bad)

class Link(unittest.TestCase):
    URL = "https://example.com/login?a=1&b=two%20words&c=x"
    def box(self, **kw):
        b = Box(**kw)
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.got = Path(t.name, "got")
        sh = Path(t.name, "opener"); sh.write_text(f'#!/bin/sh\nprintf "%s\\n" "$1" >> {self.got}\n'); sh.chmod(0o755)
        os.environ["WINBOX_OPENER"] = str(sh)
        self.addCleanup(b.clean)
        return b
    def wait(self, f, s=8):
        end = time.time() + s
        while time.time() < end and not (f.exists() and f.read_text().strip()): time.sleep(0.1)
        return f.read_text().strip() if f.exists() else None

    def both_ways(self, **kw):
        b = self.box(browser_sites=["example.com"], **kw)
        scheme = "wbtest" + uuid.uuid4().hex[:5]
        b.launch("start", [self.URL])
        self.assertEqual(self.wait(self.got), self.URL)
        key = "HKCU\\Software\\Classes\\" + scheme
        b.launch("reg", ["add", key, "/v", "URL Protocol", "/d", "", "/f"], wait=True)
        # The handler is reg.exe itself: it stores the link it was given, with no shell to mangle it.
        b.launch("reg", ["add", key + "\\shell\\open\\command", "/ve", "/d",
                         r'"C:\windows\system32\reg.exe" add HKCU\Software\GotLink /ve /d "%1" /f', "/f"], wait=True)
        back = scheme + ":/login?code=abc-123&state=x%20y"
        end = time.time() + 45      # Wine writes its registry down every half minute
        while scheme not in b.config["links"] and time.time() < end: time.sleep(.5)
        self.assertEqual(b.config["links"], [scheme])
        winbox("link", back)
        for _ in range(10):
            b.launch("cmd", ["/c", r"reg query HKCU\Software\GotLink /ve > W:\link.txt"], wait=True)
            if back in (b.shared / "link.txt").read_text(): break
            time.sleep(0.3)
        else: self.fail((b.shared / "link.txt").read_text() + b.log.read_text()[-1500:])
        mime = Path.home() / ".config/mimeapps.list"
        self.assertIn(scheme, mime.read_text())
        b.stop(); b.delete()
        self.assertNotIn(scheme, mime.read_text())      # nothing stays behind on the desktop

    def test_proton(self):
        self.both_ways()

    @unittest.skipUnless((RUNNERS / "wine-12.0-rc2").exists(), "needs the plain Wine build")
    def test_plain_wine(self):
        self.both_ways(proton="wine-12.0-rc2")

    def test_no_network_means_no_browser(self):
        b = self.box(network="off", browser_sites=["example.com"])
        b.launch("start", [self.URL])
        self.assertIsNone(self.wait(self.got, 4))
        self.assertIn("refused", b.log.read_text())

if __name__ == "__main__":
    unittest.main()
