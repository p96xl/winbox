# Winbox

**Leave Windows, keep your programs.** Double-click an `.exe`, pick a sandbox, and it runs.

"But I need that one Windows program" is the usual reason to stay on Windows. Winbox is there to take that excuse away:
no terminal, no second computer, no Windows in a virtual machine. Your programs get their own windows and a place in your
app menu, and they sign in through your normal browser. If one makes a mess, delete its sandbox and the mess is gone.

Proton does the translating; Linux namespaces (bubblewrap) do the containing.

![The Winbox window](docs/manager.png)

Each sandbox has its own C: drive, registry and network. Its shared folder is `~/WinApps/<sandbox>`, which
shows up inside as drive **W:**. You choose whether it may also use your own files.

## Install

For Ubuntu 24.04 or newer and systems based on it (tested on Ubuntu 24.04 and 26.04, and Linux Mint 22.3), 64-bit Intel or AMD:

1. Download the `.deb` file from the [newest release](https://github.com/p96xl/winbox/releases) (under "Assets").
2. Double-click it and choose **Install**. Ubuntu warns about every package from outside its own store.
3. Double-click a Windows program. The first time, Winbox downloads about 1 GB.

This is an early test version. To update, install the newer file the same way.

### Or with one line in a terminal

This builds the newest code instead. Use one way or the other, not both:

    wget -qO- https://raw.githubusercontent.com/p96xl/winbox/main/get.sh | sh

Run the same line again to update. It asks for your password only to install missing packages and, on Ubuntu, to
allow Winbox to make sandboxes.
From a copy of this repository, `./install.sh` does the same. `~/.local/share/winbox/app/uninstall.sh` removes
Winbox and keeps your sandboxes.

## Using it

- **Double-click** a Windows program or installer, or drop it on the Winbox window.
- Choose a **new** sandbox, an **existing** one (to add to what's in it), or a **throwaway** that is deleted when it closes.
- Installers that come as a **folder or a disc** work too: open the setup program in it. Winbox ticks "Also copy the files that come
  with it" when it looks necessary, and shows how much that is. Open an `.iso` file first so that it shows up as a disc. For several
  discs, copy them into one folder as `Disk1`, `Disk2` and so on.
- If a setup wants to **restart Windows**, let it: Winbox closes the sandbox, opens it again and setup goes on.
- Installed programs show up in your **app menu** and in Winbox.
- If a program **fails or doesn't install**, open Winbox, choose its sandbox and look under **Problems**: the reason in plain words if Winbox
  knows it, what the program's own logs say, and a report you can copy or save. Winbox also shows a notification when it knows why a program stopped.
- If a program needs **Microsoft Visual C++ or .NET**, Winbox says so under **Problems** and adds it with one click, straight from Microsoft.
  You can also add them from the sandbox's menu. (The older .NET Framework can't be added; Proton has its own replacement for that.)
- **Adobe's programs** get special treatment: Winbox runs them with [LinDobe](https://github.com/le-birnes/LinDobe), a separate project made for them,
  and fetches it by itself the first time (up to 260 MB). Start with Adobe's own Creative Cloud installer; you need your own Adobe account.
  So far tested up to Adobe's sign-in page.
- **C: drive** in Winbox opens the sandbox's Windows folders (Program Files, users, Windows...) in your file manager.
- Open **Winbox** to change settings, save a copy and go back to it, remove programs or delete a sandbox.

## Autodesk Fusion

Fusion is the program people most often say keeps them on Windows, so it is the one Winbox is tested on hardest. It needs
nothing special, no script and no patches:

1. Download Fusion from Autodesk, as you would on Windows.
2. Double-click the installer and choose a new sandbox.
3. Sign in through your own browser when Fusion asks.

3D is drawn by your graphics card. The installer's progress bar can stay on "Setting Up" for a long time after Fusion itself
is installed: look for Autodesk Fusion in your app menu. If it isn't there after half an hour, delete the sandbox and run the
installer again; it got stuck in 2 of 5 tries on a fresh Ubuntu 26.04 in a virtual machine.

Checked with Fusion 2707.1.38 on GE-Proton11-20, an AMD graphics card and Linux Mint 22.3. Autodesk does not support Linux,
so an update of theirs can still break something.

Work in progress: Fusion can stop responding for a while when you save a large design (about 15 seconds for a 280 MB one).
Give it a moment. The upload after that runs in the background.

## Your files

**My files** in a sandbox's settings decides what programs in it can reach:

- **Only its own shared folder** (standard): nothing else of yours.
- **My Documents, Downloads, Pictures...**: these become the Windows Documents, Downloads, Music, Pictures and Videos
  folders, so programs open and save there directly. They are on drive **H:** too, with your desktop.
- **My home folder**: drive **H:** also has nearly everything else in your home folder. Hidden files and folders, `~/bin`, `~/snap`
  and other sandboxes stay out of reach, because they hold passwords, keys and things that run by themselves.

With the last two, a program can also change or delete those files, and saved copies of a sandbox do not include them.
Use them for programs you trust. The change applies the next time the sandbox starts.

Not every Windows program works. Winbox is new and has been used mostly on X11; the Wayland session is untested.

## Terminal commands

| Command | What it does |
|---|---|
| `winbox` | open the window |
| `winbox list` | sandboxes and their programs |
| `winbox config BOX network=off` | `internet` (home network blocked), `off` or `full`; also `files=shared`, `folders` or `home`, `sound=no`, `proton=NAME`, `env.NAME=value` |
| `winbox snapshot BOX` / `winbox undo BOX` | save a copy / go back to it |
| `winbox stop BOX` | force-close a frozen program |
| `winbox exec BOX regedit` | run something already inside (`winecfg`, `C:\...`) |
| `winbox add BOX dotnet8` | add a part of Microsoft's: `vc2022`, `vc2013`, `vc2012`, `vc2010`, `dotnet8`, `dotnet10`... |
| `winbox delete BOX` | delete it; files in its shared folder are kept |
| `winbox setup` | get the newest Proton. Existing sandboxes keep the version they were made with |

`proton=` also takes a plain Wine build: unpack it to `~/.local/share/winbox/runners/NAME`
(so `NAME/bin/wine` exists), with DXVK in `NAME/dxvk` if you want 3D. Pick it before the
sandbox's first run. For pages that programs show with Internet Explorer, it also needs Wine Gecko in `NAME/share/wine/gecko`.

A sandbox closes itself about a minute after its last window, once only background helpers are left.
Changed settings apply the next time a program starts with no windows open. `linger=yes` turns the
automatic closing off.

If something won't start, look at `~/.local/share/winbox/boxes/BOX/last.log`.

## Signing in with your normal browser

When a program opens a web page, Winbox asks, then opens it in your usual browser, so saved
logins and "Sign in with Google" work. Only `https` pages, and never from a `network=off` sandbox.
The answer comes back as a special link. When a program registers its kind of link with Windows, Winbox notices within
half a minute and sends those links to its sandbox, unless a program of your desktop already handles them. For a program
that doesn't register its links, name them yourself:

    winbox config BOX links=nameoflink

`browser=off` blocks this. `browser_sites=a.com,b.com` lists sites that open without asking.
It goes through `inside` as `xdg-open` (inside) -> `browser.cpp` (outside) -> `winbox link`.

## What the walls do and don't stop

Blocked: your files (unless you allow them, see above), other programs' processes, your desktop's message bus, this computer's
localhost and (unless `full`) the home network. The Proton files are read-only to every sandbox.
IPv6 is off inside. Name lookups go through this computer's normal DNS server.

Not blocked:
- **Screen and keyboard.** On X11, any program can read other windows, keys and the clipboard.
- **Microphone,** if sound is on.
- **Kernel and graphics driver bugs.** Use a virtual machine for anything you think is malware.

A running sandbox uses about 660 MB of memory for Proton's runtime, on top of the program.

## How it works

Everything is C++ in `src/`, built by `make`:

- `winbox` is the command. `core.cpp` looks after sandboxes and is the parent of each running one, `menu.cpp` turns Windows
  shortcuts into menu entries, `browser.cpp` passes web pages and sign-in links on, `setup.cpp` downloads Proton.
- `build/winbox-gui` (`gui.cpp`) has the windows. It is separate so that running sandboxes don't carry GTK along.
- `build/icon` reads icons out of programs, in a sandbox of its own.
- `build/inside` works inside the sandbox: firewall, starting programs, and standing in for `xdg-open`.
- `build/steady.so` (`steady.c`) is loaded into every Windows program.

Starting a sandbox goes `pasta` (private network) -> `inside walls` (firewall, shared memory off) -> `bwrap` -> Proton's container ->
`inside agent`, which launches programs. Later programs join the same agent, because two wineservers on one registry would corrupt it.

`windows.cpp` and `steady.c` work together: floating panels stay with their main window, slow programs are told where their window is
once it rests instead of at every step, and programs in the background can't pull themselves or their panels over the window you
are using. `steady.c` also keeps uploads from crawling and makes the mouse's back and forward buttons work in open/save windows.

## Tests

Use an invisible display (`Xvfb :8 -ac -screen 0 1000x700x24`, then `DISPLAY=:8`), or windows pop up.
The tests are Python scripts that drive the real `winbox` command; Winbox itself doesn't need Python.

    python3 tests/test_walls.py     # needs internet and a router page on port 80
    python3 tests/test_boxes.py     # opens Notepad briefly
    python3 tests/test_steady.py
    python3 tests/test_browser.py   # uses a stand-in browser
    make build/test-gui && build/test-gui      # drives the Winbox window
    python3 tests/test_front.py     # on an empty display of its own; needs muffin or metacity
    python3 tests/test_panels.py    # likewise

`tests/d3d.c` is a small Direct3D 11 check and `tests/filedialog.c` opens an open/save window; build them with any Windows cross-compiler.

## Licence

MIT, see [LICENSE](LICENSE). Written with the help of an AI assistant (Claude).
