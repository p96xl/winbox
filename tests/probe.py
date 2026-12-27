"""Runs in a box's sandbox in place of the agent and reports what it can reach."""
import ctypes, json, os, socket, sys

def tcp(host, port):
    try:
        socket.create_connection((host, port), 4).close()
        return True
    except OSError:
        return False

def dns(name):
    try:
        return bool(socket.getaddrinfo(name, 443))
    except OSError:
        return False

def bus_id(path):
    """The unique ID a D-Bus server gives in its greeting, or None if unreachable."""
    try:
        with socket.socket(socket.AF_UNIX) as s:
            s.settimeout(3); s.connect(path)
            s.sendall(b"\0AUTH EXTERNAL " + str(os.getuid()).encode().hex().encode() + b"\r\n")
            return s.recv(200).decode().split()[1]
    except (OSError, IndexError):
        return None

def can_write(d):
    try:
        with open(d + "/.probe", "w"): pass
        os.unlink(d + "/.probe")
        return True
    except OSError:
        return False
if __name__ == "__main__":
    spec = json.loads(sys.argv[1])
    print(json.dumps({
        "real_home": os.path.exists(spec["home"]), "secret": os.path.exists(spec["secret"]),
        "home_list": os.listdir("/home"), "host_pids": len([p for p in os.listdir("/proc") if p.isdigit()]) > 20,
        "write_runtime": can_write("/opt/winbox/runtime/umu"), "write_proton": can_write("/opt/winbox/proton"),
        "write_usr": can_write("/usr"), "sysv_shm": ctypes.CDLL(None).shmget(0, 4096, 0o1600) != -1, "write_own": can_write("/home/winbox"),
        "buses": [bus_id("/run/user/1000/bus"), bus_id("/run/user/1000/at-spi/bus_0")], "gpu": os.listdir("/dev/dri") if os.path.exists("/dev/dri") else [],
        "caps": [l.split()[1] for l in open("/proc/self/status") if l.startswith("CapEff")][0],
        "tcp": {f"{h}:{p}": tcp(h, p) for h, p in spec["tcp"]}, "dns": dns("example.com"),
    }))
