"""Runs before the sandbox starts, as root of a private user namespace only: sets up the firewall
and turns off SysV shared memory, then becomes the sandbox. Any failure stops the launch."""
import ctypes, os, signal, subprocess, sys

DNS = "169.254.1.53"
LAN = """0.0.0.0/8, 10.0.0.0/8, 100.64.0.0/10, 127.0.0.0/8, 169.254.0.0/16, 172.16.0.0/12,
      192.0.0.0/24, 192.168.0.0/16, 198.18.0.0/15, 224.0.0.0/3"""
HOST = "127.0.0.0/8, 169.254.0.0/16"    # even with "full", never this computer's localhost
RULES = """
table inet winbox {
  chain out {
    type filter hook output priority 0; policy accept;
    oif lo accept
    ip daddr DNS udp dport 53 accept
    ip daddr DNS tcp dport 53 accept
    ip daddr { BLOCKED } reject
    meta nfproto ipv6 reject
  }
}
"""


def no_sysv_shm():
    """X11's MIT-SHM passes SysV memory IDs to the X server, which looks them up among the HOST's
    segments. From a box with its own IDs, that hits other programs' memory or crashes the caller.
    With no segments allowed, programs fall back to sending pictures over the X connection."""
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.unshare(0x08000000):        # CLONE_NEWIPC
        raise OSError(ctypes.get_errno(), "unshare ipc")
    with open("/proc/sys/kernel/shmmni", "w") as f:
        f.write("0")
    if libc.shmget(0, 4096, 0o1600) != -1:
        raise RuntimeError("shared memory is still available")
    libc.prctl(1, signal.SIGKILL)       # still end with our parent (changing namespace resets this)


if __name__ == "__main__":
    if sys.argv[1] != "off":
        blocked = {"internet": LAN, "full": HOST}[sys.argv[1]]
        rules = RULES.replace("BLOCKED", blocked).replace("DNS", DNS)
        subprocess.run(["/usr/sbin/nft", "-f", "-"], input=rules.encode(), check=True)
    no_sysv_shm()
    os.execv(sys.argv[2], sys.argv[2:])
