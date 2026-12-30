// The command line that builds the walls around a box: pasta or unshare -> inside walls -> bwrap -> Proton's container -> inside agent.
#include "core.hpp"
#include <algorithm>
#include <regex>
#include <set>

static const string DNS = "169.254.1.53", THIS_PC = "169.254.1.1";    // pasta maps its gateway to this computer's localhost; inside.cpp blocks it

static bool under(const fs::path &p, const fs::path &base) { auto r = p.lexically_relative(base); return !r.empty() && *r.begin() != ".."; }

// This user's Documents, Downloads and so on, as Windows name -> folder, whatever they are called here.
static std::map<string, fs::path> user_folders() {
    std::map<string, fs::path> out;
    for (auto [win, key] : {std::pair{"Desktop", "DESKTOP"}, {"Documents", "DOCUMENTS"}, {"Downloads", "DOWNLOAD"}, {"Music", "MUSIC"}, {"Pictures", "PICTURES"}, {"Videos", "VIDEOS"}}) {
        string s;
        try { s = strip(run({"xdg-user-dir", key}).text); } catch (const Error &) {}
        fs::path d = fs::weakly_canonical(s.empty() ? USER_HOME / win : fs::path(s));
        // A folder that isn't set up is reported as the home folder itself.
        if (fs::is_directory(d) && d != fs::weakly_canonical(USER_HOME) && d != fs::weakly_canonical(env_or("HOME", "/")) && d != "/") out[win] = d;
    }
    return out;
}

// Home, Downloads and the like, and folders above them.
bool is_common_folder(const fs::path &dir) {
    static const std::vector<fs::path> all = [] {
        std::vector<fs::path> v{fs::weakly_canonical(USER_HOME), fs::weakly_canonical(env_or("HOME", "/")), "/tmp"};
        for (auto &[n, d] : user_folders()) v.push_back(d);
        return v;
    }();
    for (auto &d : all) if (dir == d || under(d, dir)) return true;
    return false;
}

// Mounts for the "files" setting. Laid over the Windows folders only while the box runs: what those hold themselves
// is untouched and comes back when the setting is turned off. Snapshots never include your files.
static Args files_for(const Box &box, const string &mode) {
    if (mode == "shared") return {};
    auto mine = user_folders();
    std::map<string, fs::path> show;
    if (mode == "home")
        // Not the home folder itself: a program that can write .bashrc or .config is out of its sandbox. Also left out
        // are ~/bin, whose programs you run by name, and the shared folders of other sandboxes.
        for (auto &d : fs::directory_iterator(USER_HOME)) {
            string n = d.path().filename();
            fs::path real = fs::weakly_canonical(d.path());
            if (n[0] != '.' && n != "bin" && n != "snap" && real != fs::weakly_canonical(SHARED) && there(real)
                && std::none_of(real.begin(), real.end(), [](const fs::path &x) { return x.string()[0] == '.'; })) show[n] = real;
        }
    for (auto &[win, d] : mine) { string n = d.filename(); show.emplace(!show.count(n) || show[n] == d ? n : win, d); }
    Args a{"--tmpfs", H + "/Linux"};        // a temporary place, so no empty folders are left behind in the box
    vector<std::pair<fs::path, fs::path>> places;
    auto add = [&](const fs::path &d, const fs::path &in) { a += {"--bind-try", d, in}; places.emplace_back(d, in); };
    for (auto &[n, d] : show) add(d, H + "/Linux/" + n);
    for (string user : {"steamuser", "winbox"})
        for (auto &[win, d] : mine)         // not the desktop: installers would litter it with shortcuts that don't work
            if (fs::path in = fs::path("prefix/pfx/drive_c/users") / user / win; win != "Desktop" && real_dir(box.home / in)) add(d, H / in);
    // Winbox itself and its data must not be changeable from inside, wherever they are.
    for (auto &keep : {fs::weakly_canonical(ROOT), fs::weakly_canonical(DATA), fs::weakly_canonical(SHARED)})
        for (auto &[d, in] : places)
            if (there(keep) && under(keep, d)) {
                fs::path at = in / keep.lexically_relative(d);
                a += keep == fs::weakly_canonical(ROOT) ? Args{"--ro-bind", keep, at} : Args{"--tmpfs", at};
            }
    return a;
}

// Device nodes of the graphics cards with a monitor attached (all cards if unsure).
static Args display_gpus() {
    std::set<string> cards;
    std::error_code e;
    for (auto &d : fs::directory_iterator("/sys/class/drm", e))
        if (strip(read_file(d.path() / "status")) == "connected") cards.insert(split(d.path().filename(), '-')[0]);
    Args nodes;
    for (auto &c : cards)
        for (auto &n : fs::directory_iterator("/sys/class/drm/" + c + "/device/drm", e))
            if (string s = n.path().filename(); starts(s, "card") || starts(s, "render")) nodes.push_back("/dev/dri/" + s);
    return nodes.empty() ? Args{"/dev/dri"} : nodes;
}

// A system program, or on systems that restrict sandboxes (Ubuntu) our own copy of it. There, the system one may have AppArmor
// rules of its own that don't allow a sandbox inside a sandbox; a copy keeps Winbox's permission instead.
static string own(const string &name) {
    fs::path src = "/usr/bin/" + name, dest = DATA / "tools/bin" / name;
    if (strip(read_file("/proc/sys/kernel/apparmor_restrict_unprivileged_userns")) != "1") return src;
    if (!there(dest) || fs::file_size(dest) != fs::file_size(src) || fs::last_write_time(dest) != fs::last_write_time(src)) {
        fs::create_directories(dest.parent_path());
        fs::path part = dest.string() + "." + std::to_string(getpid());
        fs::copy_file(src, part, fs::copy_options::overwrite_existing);
        fs::last_write_time(part, fs::last_write_time(src));
        fs::rename(part, dest);
    }
    return dest;
}

Args base_sandbox() {
    Args a{own("bwrap"), "--unshare-user", "--uid", "1000", "--gid", "1000", "--unshare-pid", "--unshare-uts", "--hostname", "winbox",
           "--unshare-cgroup-try", "--cap-drop", "ALL", "--die-with-parent", "--new-session", "--clearenv", "--ro-bind", "/usr", "/usr",
           "--symlink", "usr/lib", "/lib", "--symlink", "usr/lib64", "/lib64", "--symlink", "usr/bin", "/bin", "--symlink", "usr/sbin", "/sbin",
           "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", "--setenv", "PATH", "/usr/bin:/bin", "--setenv", "LANG", "C.UTF-8"};
    for (string f : {"ld.so.cache", "ld.so.conf", "ld.so.conf.d", "alternatives", "fonts", "ssl", "ca-certificates", "localtime", "os-release", "glvnd", "vulkan", "drirc"})
        if (there("/etc/" + f)) a += {"--ro-bind", "/etc/" + f, "/etc/" + f};
    return a;
}

Args command(const Box &box, const fs::path &tmp, bool setup) {
    const Json c = box.config();
    const string net = c["network"].text, inside = ROOT / "build/inside";
    const std::pair<const char *, string> files[] = {
        {"passwd", "winbox:x:1000:1000:winbox:" + H + ":/bin/sh\nnobody:x:65534:65534::/:/bin/false\n"},
        {"group", "winbox:x:1000:\nnogroup:x:65534:\n"},
        {"hosts", "127.0.0.1 localhost winbox\n"},
        {"nsswitch.conf", "passwd: files\ngroup: files\nhosts: files dns\n"},
        {"resolv.conf", net == "off" ? "" : "nameserver " + DNS + "\n"},
        {"machine-id", digest("md5sum", "winbox-" + box.name) + "\n"}};
    Args a = base_sandbox();        // memory shared between processes (IPC) is already private, see inside.cpp
    for (auto &[n, text] : files) { write_file(tmp / n, text); a += {"--ro-bind", tmp / n, string("/etc/") + n}; }
    fs::create_directories(box.shared);
    a += {"--ro-bind", "/sys", "/sys", "--dir", "/run/user/1000", "--chmod", "0700", "/run/user/1000",
          "--bind", box.home, H, "--bind", box.shared, H + "/Shared", "--bind", box.run, H + "/.winbox",
          "--ro-bind", inside, "/opt/winbox/inside", "--ro-bind", inside, "/opt/winbox/bin/xdg-open",
          "--ro-bind", RUNTIME / "umu", "/opt/winbox/runtime/umu",
          "--ro-bind", runner_dir(c["proton"] ? c["proton"].text : newest_proton()), "/opt/winbox/proton"};
    if (!setup) a += files_for(box, c["files"].text);
    a += {"--ro-bind", ROOT / "build/steady.so", "/opt/winbox/steady.so"};
    // Proton's container locks this file; give each box its own so the runtime stays read-only.
    for (auto &d : fs::directory_iterator(RUNTIME / "umu/steamrt4"))
        if (starts(d.path().filename(), "steamrt4_platform_") && there(d.path() / "files/.ref")) {
            write_file(tmp / "ref", "");
            a += {"--bind", tmp / "ref", "/opt/winbox/runtime/umu/steamrt4" / d.path().filename() / "files/.ref"};
        }
    for (auto &n : display_gpus()) if (there(n)) a += {"--dev-bind", n, n};     // virtual machines may have no graphics card: Mesa then draws on the CPU
    if (there("/dev/ntsync")) a += {"--dev-bind", "/dev/ntsync", "/dev/ntsync"};
    std::map<string, string> env{
        {"HOME", H}, {"USER", "winbox"}, {"XDG_RUNTIME_DIR", "/run/user/1000"}, {"WINBOX_PROTON", "/opt/winbox/proton"},
        {"STEAM_COMPAT_DATA_PATH", H + "/prefix"}, {"STEAM_COMPAT_CLIENT_INSTALL_PATH", H + "/.steam"}, {"STEAM_COMPAT_APP_ID", "0"},
        {"SteamAppId", "default"}, {"SteamGameId", "default"}, {"UMU_ID", "umu-default"}, {"STEAM_COMPAT_INSTALL_PATH", H},
        {"PROTONFIXES_DISABLE", "1"}, {"PROTON_CRASH_REPORT_DIR", "/tmp/crashes"}, {"PRESSURE_VESSEL_VARIABLE_DIR", "/tmp/pv"},
        {"WINEDEBUG", "fixme-all,err+all"},    // Proton hides all errors otherwise, see report.cpp
        {"MESA_VK_WSI_PRESENT_MODE", "immediate"}};     // without this, 3D panels inside a window show the previous frame (see UPSTREAM.md)
    std::smatch m;
    if (string d = env_or("DISPLAY"); std::regex_match(d, m, std::regex("(?:unix)?:(\\d+)(?:\\.\\d+)?"))) {
        string n = m[1], x = "/tmp/.X11-unix/X" + n;
        fs::path auth = tmp / "xauth";
        a += {"--ro-bind", x, x, "--ro-bind", auth, "/run/winbox-xauth"};
        env["DISPLAY"] = ":" + n;
        env["XAUTHORITY"] = "/run/winbox-xauth";
        // Same cookie, marked valid for any hostname because the box has its own.
        string cookies;
        for (auto &l : split(run({"xauth", "nlist", ":" + n}).text, '\n')) if (l.size() > 4) cookies += "ffff" + l.substr(4) + "\n";
        close(open(auth.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
        if (!cookies.empty()) run({"xauth", "-f", auth, "nmerge", "-"}, cookies);
    }
    if (string pulse = "/run/user/" + std::to_string(getuid()) + "/pulse/native"; c["sound"] && there(pulse)) {
        a += {"--ro-bind", pulse, "/run/user/1000/pulse/native"};
        env["PULSE_SERVER"] = "unix:/run/user/1000/pulse/native";
    }
    for (auto &[k, v] : c["env"].map) env[k] = v.text;
    for (auto &[k, v] : env) a += {"--setenv", k, v};
    a += {"--chdir", H};
    if (net == "off") a += Args{"--unshare-net"};
    // Online, the box gets its own network stack, which pasta relays as an ordinary user process.
    Args all = net == "off" ? Args{own("unshare"), "--user", "--map-root-user", "--"}
                            : Args{PASTA, "--quiet", "-4", "--config-net", "-a", "169.254.1.2", "-n", "16", "-g", THIS_PC, "--dns-forward", DNS,
                                   "-t", "none", "-u", "none", "-T", "none", "-U", "none", "--"};
    all += {inside, "walls", net};
    all += a;
    all += {"/opt/winbox/runtime/umu/steamrt4/_v2-entry-point", "--verb=waitforexitandrun", "--", "/opt/winbox/inside", "agent"};
    if (setup) all += Args{"setup"};
    return all;
}
