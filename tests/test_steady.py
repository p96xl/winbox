"""An empty send must report a full connection, as on Windows, or uploads crawl (see UPSTREAM.md, 11)."""
import subprocess, sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from winboxlib import core

TRY = """import socket
def empty(s):
    try: return s.sendmsg([b""])
    except BlockingIOError: return "full"
a, b = socket.socketpair(); a.setblocking(False); out = [empty(a)]
try:
    while True: a.send(bytes(65536))
except BlockingIOError: out.append(empty(a))
b.setblocking(False)
try:
    while b.recv(1 << 20): pass
except BlockingIOError: out.append(empty(a))
print(out, a.sendmsg([b"xy"]))"""

class Steady(unittest.TestCase):
    def run_it(self, **env): return subprocess.run([sys.executable, "-c", TRY], env=env, capture_output=True, text=True).stdout.strip()
    def test_empty_send(self):
        self.assertEqual(self.run_it(), "[0, 0, 0] 2")          # plain Linux: "sent" even when full
        self.assertEqual(self.run_it(LD_PRELOAD=str(core.steady())), "[0, 'full', 0] 2")

if __name__ == "__main__": unittest.main()
