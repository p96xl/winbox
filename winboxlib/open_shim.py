#!/usr/bin/python3 -I
"""Inside a box this is `xdg-open`, which Wine calls to open web pages. It only passes the
address to the host, which decides (see browser.py)."""
import json, socket, sys
s = socket.socket(socket.AF_UNIX)
s.settimeout(5)
s.connect("/home/winbox/.winbox/host.sock")
s.sendall((json.dumps({"open": sys.argv[-1]}) + "\n").encode())
