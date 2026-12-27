"""Downloads everything into winbox's own folder. Needs no root. Run again to update."""
import hashlib, io, subprocess, tarfile, tempfile, urllib.request
from .core import DATA, PASTA, base_sandbox, newest_proton

UMU = "https://github.com/Open-Wine-Components/umu-launcher/releases/download/1.4.4/umu-launcher-1.4.4-zipapp.tar"
UMU_SHA = "eb590691841f7fad3fc3ad8fd5db4ccb87849fe7948e62b28ece7a4ee48cc851"


def run():
    umu, home = DATA / "tools/umu", DATA / "runtime"
    home.mkdir(parents=True, exist_ok=True)
    if not (umu / "umu/umu-run").exists():
        print("Getting umu-launcher...")
        blob = urllib.request.urlopen(UMU, timeout=60).read()
        if hashlib.sha256(blob).hexdigest() != UMU_SHA:
            raise SystemExit("umu-launcher download did not match its checksum")
        tarfile.open(fileobj=io.BytesIO(blob)).extractall(umu, filter="data")
    if not PASTA.exists():
        print("Getting pasta (network isolation) from your distribution...")
        with tempfile.TemporaryDirectory() as t:
            subprocess.run(["apt-get", "download", "passt"], cwd=t, check=True)
            deb = next(p for p in __import__("pathlib").Path(t).glob("*.deb"))
            subprocess.run(["dpkg", "-x", deb, DATA / "tools/passt"], check=True)
    print("Getting Proton and its runtime (about 1 GB the first time)...")
    cmd = base_sandbox() + ["--ro-bind", "/etc/resolv.conf", "/etc/resolv.conf", "--ro-bind", "/etc/nsswitch.conf", "/etc/nsswitch.conf",
        "--ro-bind-try", "/run/systemd/resolve", "/run/systemd/resolve", "--ro-bind", "/sys", "/sys", "--dir", "/run/user/1000",
        "--bind", str(home), "/home/winbox", "--ro-bind", str(umu / "umu"), "/opt/umu", "--setenv", "HOME", "/home/winbox",
        "--setenv", "XDG_RUNTIME_DIR", "/run/user/1000", "--setenv", "PROTONPATH", "GE-Proton", "--setenv", "GAMEID", "umu-default",
        "--setenv", "WINEPREFIX", "/tmp/prefix", "--chdir", "/home/winbox", "/opt/umu/umu-run", "cmd", "/c", "ver"]
    with tempfile.NamedTemporaryFile("w") as pw:
        pw.write("winbox:x:1000:1000:winbox:/home/winbox:/bin/sh\n")
        pw.flush()
        i = cmd.index("--chdir")
        subprocess.run(cmd[:i] + ["--ro-bind", pw.name, "/etc/passwd"] + cmd[i:], check=True)
    print("Ready, using", newest_proton())
