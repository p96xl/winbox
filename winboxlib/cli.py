import argparse, json, sys
from .core import FILES, NETWORKS, Box, WinboxError, all_boxes, ready


def main():
    p = argparse.ArgumentParser(prog="winbox", description="Run Windows programs in sandboxes.")
    s = p.add_subparsers(dest="cmd")

    def cmd(name, help=None, box=True):
        q = s.add_parser(name, **({"help": help} if help else {}))
        if box:
            q.add_argument("box")
        return q
    cmd("manager", "open the Winbox window (also: winbox on its own)", False)
    cmd("open", "show the window that asks which sandbox to use", False).add_argument("file")
    cmd("list", "list sandboxes and their programs", False)
    cmd("setup", "download or update Proton", False)
    q = cmd("new", "make a sandbox")
    q.add_argument("--network", choices=NETWORKS, default="internet")
    q.add_argument("--files", choices=FILES, default="shared", help="which of your files it may use")
    q = cmd("run", "run a program file in a sandbox and wait for it")
    q.add_argument("file")
    q.add_argument("args", nargs=argparse.REMAINDER)
    q.add_argument("--with-folder", action="store_true", help="also copy the files next to it (put before the sandbox name)")
    q = cmd("exec", "run a command already inside the sandbox, such as regedit, winecfg or C:\\...")
    q.add_argument("args", nargs=argparse.REMAINDER)
    cmd("start").add_argument("app")
    q = cmd("config", "show or change settings: winbox config BOX network=off files=folders sound=no env.NAME=value")
    q.add_argument("settings", nargs="*")
    cmd("stop", "force-close everything in a sandbox")
    cmd("snapshot", "save a copy to go back to")
    cmd("undo", "go back to the last snapshot")
    cmd("delete", "delete a sandbox (its shared folder is kept if it has files)")
    cmd("link", box=False).add_argument("url")
    cmd("_supervise")
    a = p.parse_args()
    gui = a.cmd in ("open", "start", "link")
    try:
        return run(a) or 0
    except WinboxError as e:
        if gui:
            from .gui import show_error
            show_error(str(e))
        print("winbox:", e, file=sys.stderr)
        return 1


def run(a):
    if a.cmd in (None, "manager"):
        from .manager import main as manager
        return manager()
    if a.cmd == "setup":
        from .setup import run as setup
        return setup()
    if a.cmd == "open":
        if not ready():
            raise WinboxError("Winbox is not set up yet. Run: winbox setup")
        from .gui import open_file
        return open_file(a.file)
    if a.cmd == "list":
        for b in all_boxes():
            print(f"{b.name}  [{b.config['network']}]{'  running' if b.running else ''}")
            for app in b.apps.values():
                print("   ", app["name"])
        return
    if a.cmd == "link":
        from .browser import deliver
        return deliver(a.url)
    b = Box(a.box)
    if a.cmd == "new":
        b.create(network=a.network, files=a.files)
        print("Made", b.name)
        return
    b.need()
    if a.cmd == "_supervise":
        return b.supervise()
    if a.cmd == "run":
        return b.launch(b.add_program(a.file, a.with_folder), a.args, wait=True)
    if a.cmd == "exec":
        if not a.args:
            raise WinboxError("Say what to run, for example: winbox exec BOX regedit")
        return b.launch(a.args[0], a.args[1:], wait=True)
    if a.cmd == "start":
        if a.app not in b.apps:
            raise WinboxError("That program is no longer in the sandbox.")
        return b.launch(b.apps[a.app]["target"])
    if a.cmd == "config":
        new, env = {}, dict(b.config["env"])
        for kv in a.settings:
            k, eq, v = kv.partition("=")
            if not eq:
                raise WinboxError("Settings look like name=value")
            if k.startswith("env."):
                env[k[4:]] = v
                if not v:
                    del env[k[4:]]
            elif k in ("sound", "linger"):
                new[k] = v.lower() in ("yes", "on", "true", "1")
            elif k == "browser":
                if v not in ("ask", "off"):
                    raise WinboxError("browser must be ask or off")
                new[k] = v
            elif k in ("browser_sites", "links"):
                new[k] = [x for x in v.lower().split(",") if x]
            elif k in ("network", "files", "proton"):
                new[k] = v
            else:
                raise WinboxError(f"Unknown setting: {k}")
        if new.get("links"):
            from .browser import check_scheme, register
            for x in new["links"]:
                check_scheme(x)
            register(new["links"])
        if a.settings:
            b.configure(**new, env=env)
            if b.running:
                print("Takes effect the next time the sandbox starts.")
        print(json.dumps(b.config, indent=2))
        return
    if a.cmd == "stop":
        b.stop()
    elif a.cmd == "snapshot":
        print("Saved", b.snapshot().name)
    elif a.cmd == "undo":
        print("Went back to", b.undo().name)
    elif a.cmd == "delete":
        b.delete()
        print("Deleted", b.name)
