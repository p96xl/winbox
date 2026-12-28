"""Checks the sandbox walls for real. A local listener proves 'blocked' is not just 'nothing there'."""
import json, os, socket, subprocess, sys, tempfile, threading, unittest, uuid
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tests"))
from winboxlib import core
import probe

def lan_ip():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect(("1.1.1.1", 53))
        return s.getsockname()[0]

def gateway():
    out = subprocess.run(["ip", "-4", "route", "show", "default"], capture_output=True, text=True).stdout
    return out.split()[2]

class Walls(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = socket.create_server(("0.0.0.0", 0))
        cls.port = cls.srv.getsockname()[1]
        def loop():
            while True:
                try: cls.srv.accept()[0].close()
                except OSError: return
        threading.Thread(target=loop, daemon=True).start()
        cls.lan = lan_ip()
        cls.gw = gateway()

    def probe(self, network):
        box = core.Box("test-" + uuid.uuid4().hex[:6]).create(network=network)
        self.addCleanup(box.delete)
        secret = Path.home() / ".ssh"
        tcp = [(self.lan, self.port), ("127.0.0.1", self.port), (core.HOST, self.port), (self.gw, 80), ("1.1.1.1", 443)]
        spec = json.dumps({"home": str(Path.home()), "secret": str(secret), "tcp": tcp})
        with tempfile.TemporaryDirectory() as t:
            cmd = core.command(box, Path(t))
            i = len(cmd) - 1 - cmd[::-1].index("/opt/winbox/inside")      # the agent: put the probe in its place
            cmd[i:] = ["/usr/bin/python3", "-I", "/opt/winbox/probe.py"]
            i = cmd.index("/opt/winbox/steady.so")
            cmd[i + 1:i + 1] = ["--ro-bind", str(ROOT / "tests/probe.py"), "/opt/winbox/probe.py"]
            r = subprocess.run(cmd + [spec], capture_output=True, text=True, timeout=50)
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout)
        for k in ("real_home", "secret", "host_pids", "write_runtime", "write_proton", "write_usr", "sysv_shm"):
            self.assertFalse(d[k], k)
        run = f"/run/user/{os.getuid()}"
        host = [probe.bus_id(run + "/bus"), probe.bus_id(run + "/at-spi/bus_0")]
        self.assertTrue(host[0])
        self.assertFalse({i for i in host if i} & set(d["buses"]), "reached the real desktop bus")
        self.assertTrue(d["write_own"])
        self.assertEqual(d["home_list"], ["winbox"])
        self.assertEqual(int(d["caps"], 16), 0)
        self.assertTrue(d["gpu"] or not os.path.exists("/dev/dri"))
        t = d["tcp"]
        self.assertFalse(t[f"127.0.0.1:{self.port}"])
        self.assertFalse(t[f"{core.HOST}:{self.port}"], "reached this computer's localhost")
        return d, t

    def test_listener_is_reachable_from_host(self):
        for h in (self.lan, "127.0.0.1"):
            socket.create_connection((h, self.port), 2).close()
        socket.create_connection((self.gw, 80), 4).close()

    def test_internet(self):
        d, t = self.probe("internet")
        self.assertTrue(d["dns"]); self.assertTrue(t["1.1.1.1:443"])
        self.assertFalse(t[f"{self.lan}:{self.port}"]); self.assertFalse(t[f"{self.gw}:80"])

    def test_off(self):
        d, t = self.probe("off")
        self.assertFalse(d["dns"]); self.assertFalse(any(t.values()))

    def test_full(self):
        d, t = self.probe("full")
        self.assertTrue(d["dns"]); self.assertTrue(t["1.1.1.1:443"]); self.assertTrue(t[f"{self.gw}:80"])

if __name__ == "__main__":
    unittest.main()
