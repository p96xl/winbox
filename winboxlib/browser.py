"""Lets a box use the normal browser, for sign-in.

Out: a program asks to open a web page. Only https, only with the user's OK, never from a box
     without network (an address can carry data out).
In:  the page answers with a link such as adskidmgr:/login?code=..., which the desktop gives to
     `winbox link`. It goes to the box set up for that kind of link that opened a page last."""
import json, os, re, socket, subprocess, threading, time
from pathlib import Path
from urllib.parse import urlsplit
from .core import LIB, WinboxError, all_boxes

APPS = Path.home() / ".local/share/applications"
LEGAL = re.compile(r"[A-Za-z0-9\-._~:/?#\[\]@!$&'()*+,;=%]{1,8000}")
RESERVED = {"http", "https", "file", "ftp", "mailto", "javascript", "data", "about", "tel", "sms", "ssh", "smb"}


def check_url(url):
    """The site's name if this is an address we would open, else None."""
    if not isinstance(url, str) or not LEGAL.fullmatch(url):
        return None
    try:
        u = urlsplit(url)
        host = u.hostname
        u.port
    except ValueError:
        return None
    if u.scheme != "https" or not host or "@" in u.netloc or not re.fullmatch(r"[a-z0-9.-]+\.[a-z]{2,}", host):
        return None
    return host


def ask(box, host):
    r = subprocess.run(["zenity", "--question", "--no-markup", "--title=Winbox", "--width=380", "--ok-label=Open",
                        "--cancel-label=Don't open", "--extra-button=Always for this site",
                        f"--text=A program in the '{box.name}' sandbox wants to open your browser at:\n\n{host}"],
                       capture_output=True, text=True, timeout=300)
    return "always" if r.stdout.strip() else "yes" if r.returncode == 0 else "no"


def handle(box, url):
    c = box.config
    host = check_url(url)
    if not host or c["browser"] == "off" or c["network"] == "off":
        print(f"winbox: refused to open {str(url)[:80]!r}", flush=True)
        return
    if host not in c["browser_sites"]:
        answer = ask(box, host)
        if answer == "no":
            return
        if answer == "always":
            box.configure(browser_sites=[*box.config["browser_sites"], host])
    (box.dir / "opened").write_text(str(time.time()))
    subprocess.Popen([os.environ.get("WINBOX_OPENER", "xdg-open"), url], stdin=subprocess.DEVNULL, start_new_session=True)


def listen(box):
    path = box.run / "host.sock"
    path.unlink(missing_ok=True)
    s = socket.socket(socket.AF_UNIX)
    s.bind(str(path))
    s.listen(4)

    def loop():
        while True:     # one at a time, so a program cannot bury the screen in questions
            conn, _ = s.accept()
            with conn:
                try:
                    conn.settimeout(2)
                    msg = json.loads(conn.makefile().readline(9000))
                    handle(box, msg["open"])
                except Exception as e:
                    print("winbox: browser request failed:", e, flush=True)
    threading.Thread(target=loop, daemon=True).start()


def check_scheme(scheme):
    if not re.fullmatch(r"[a-z][a-z0-9+.-]{2,30}", scheme) or scheme in RESERVED:
        raise WinboxError(f"'{scheme}' links can't be sent to a sandbox.")


def register(schemes):
    """Make the desktop hand these links to winbox."""
    known = sorted(set(schemes) | {s for b in all_boxes() for s in b.config["links"]})
    if not known:
        return
    APPS.mkdir(parents=True, exist_ok=True)
    (APPS / "winbox-link.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Winbox sign-in\nNoDisplay=true\n"
        f"Exec=\"{LIB.parent / 'winbox'}\" link %u\nMimeType=" + "".join(f"x-scheme-handler/{s};" for s in known) + "\n")
    subprocess.run(["update-desktop-database", APPS], stderr=subprocess.DEVNULL)
    for s in schemes:
        subprocess.run(["xdg-mime", "default", "winbox-link.desktop", f"x-scheme-handler/{s}"], check=True)


def deliver(url):
    scheme = url.partition(":")[0].lower()
    if not LEGAL.fullmatch(url):
        raise WinboxError("That link has characters that don't belong in a link.")
    check_scheme(scheme)

    def opened(b):
        f = b.dir / "opened"
        return float(f.read_text()) if f.exists() else 0
    boxes = [b for b in all_boxes() if scheme in b.config["links"]]
    if not boxes:
        raise WinboxError(f"No sandbox is set up for '{scheme}' links.")
    box = max(boxes, key=lambda b: (b.running, opened(b)))
    return box.request({"link": url})
