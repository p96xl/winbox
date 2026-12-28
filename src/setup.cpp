// Downloads everything into winbox's own folder. Needs no root. Run again to update.
#include "core.hpp"
#include <iostream>

static const string UMU = "https://github.com/Open-Wine-Components/umu-launcher/releases/download/1.4.4/umu-launcher-1.4.4-zipapp.tar",
                    UMU_SHA = "eb590691841f7fad3fc3ad8fd5db4ccb87849fe7948e62b28ece7a4ee48cc851";

static void must(const Args &cmd, const string &what, Start o = {}) { if (finish(start(cmd, o))) throw Error(what + " did not work. Is the internet connection up?"); }

int setup() {
    const fs::path umu = DATA / "tools/umu", home = DATA / "runtime", part = DATA / "tools/part";
    fs::create_directories(home);
    fs::remove_all(part);
    fs::create_directories(part);
    if (!there(umu / "umu/umu-run")) {
        std::cout << "Getting umu-launcher..." << std::endl;
        must({"curl", "-fsSL", "--retry", "3", "-o", part / "umu.tar", UMU}, "The download");
        if (!starts(run({"sha256sum", part / "umu.tar"}).text, UMU_SHA)) throw Error("The umu-launcher download did not match its checksum.");
        fs::create_directories(umu);
        must({"tar", "-xf", part / "umu.tar", "-C", umu}, "Unpacking");
    }
    if (!there(PASTA)) {
        std::cout << "Getting pasta (network isolation) from your distribution..." << std::endl;
        Start o;
        o.cwd = part;
        must({"apt-get", "download", "passt"}, "The download", o);
        for (auto &f : fs::directory_iterator(part)) if (f.path().extension() == ".deb") must({"dpkg", "-x", f.path(), DATA / "tools/passt"}, "Unpacking");
    }
    std::cout << "Getting Proton and its runtime (about 1 GB the first time)..." << std::endl;
    write_file(part / "passwd", "winbox:x:1000:1000:winbox:" + H + ":/bin/sh\n");
    Args cmd = base_sandbox();
    cmd += {"--unshare-ipc", "--ro-bind", "/etc/resolv.conf", "/etc/resolv.conf", "--ro-bind", "/etc/nsswitch.conf", "/etc/nsswitch.conf", "--ro-bind-try", "/run/systemd/resolve", "/run/systemd/resolve",
            "--ro-bind", "/sys", "/sys", "--dir", "/run/user/1000", "--bind", home, H, "--ro-bind", umu / "umu", "/opt/umu", "--setenv", "HOME", H, "--setenv", "XDG_RUNTIME_DIR", "/run/user/1000",
            "--setenv", "PROTONPATH", "GE-Proton", "--setenv", "GAMEID", "umu-default", "--setenv", "WINEPREFIX", "/tmp/prefix", "--ro-bind", part / "passwd", "/etc/passwd",
            "--chdir", H, "/opt/umu/umu-run", "cmd", "/c", "ver"};
    // umu-launcher ends well even when a download came out damaged, so look at what is there. What did arrive is kept for the next try.
    for (int tries = 1; ; tries++) {
        int code = finish(start(cmd));
        if (!code && ready()) break;
        if (tries == 3) { fs::remove_all(part); throw Error("Part of the download is missing or damaged. Please try again."); }
        std::cout << "Something is missing. Trying again..." << std::endl;
    }
    fs::remove_all(part);
    std::cout << "Ready, using " << newest_proton() << std::endl;
    return 0;
}
