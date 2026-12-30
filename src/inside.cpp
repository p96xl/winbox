// The parts of winbox that work in and around the sandbox, in one program without dependencies:
//   inside walls NETWORK COMMAND...   just before the sandbox starts: firewall, shared memory off, then become COMMAND
//   inside agent [setup]              in the sandbox: starts Windows programs when asked to over a socket
//   xdg-open URL                      in the sandbox: Wine calls it for web pages; asks the host, which decides
#include "json.hpp"
#include <atomic>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <poll.h>
#include <sched.h>
#include <spawn.h>
#include <sstream>
#include <sys/prctl.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
using std::string, std::vector, std::runtime_error;
using Env = std::map<string, string>;

static const string HOME = "/home/winbox", PREFIX = HOME + "/prefix", RUN = HOME + "/.winbox";
static string proton_dir;
static bool plain;      // a plain Wine build instead of Proton

static double now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
static void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static string getenv_or(const char *name, const string &other = "") { const char *v = getenv(name); return v ? v : other; }

// ---- processes

static pid_t start(const vector<string> &args, const string &cwd = HOME, const Env &extra = {}, int out = -1) {
    vector<char *> argv, envp;
    for (auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    vector<string> env;
    for (char **e = environ; *e; e++) if (string s = *e; !extra.count(s.substr(0, s.find('=')))) env.push_back(s);
    for (auto &[k, v] : extra) env.push_back(k + "=" + v);
    for (auto &e : env) envp.push_back(e.data());
    envp.push_back(nullptr);
    posix_spawn_file_actions_t todo;
    posix_spawn_file_actions_init(&todo);
    posix_spawn_file_actions_addopen(&todo, 0, "/dev/null", O_RDONLY, 0);
    if (out >= 0) posix_spawn_file_actions_adddup2(&todo, out, 1);
    posix_spawn_file_actions_addclosefrom_np(&todo, 3);
    posix_spawn_file_actions_addchdir_np(&todo, cwd.c_str());
    pid_t pid;
    int bad = posix_spawn(&pid, argv[0], &todo, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&todo);
    if (bad) throw runtime_error("Could not start " + args[0] + ": " + strerror(bad));
    return pid;
}

static int finish(pid_t pid, double secs = 0) {
    int st = 0;
    for (double end = now() + secs; waitpid(pid, &st, secs ? WNOHANG : 0) == 0; pause_ms(50))
        if (now() > end) { kill(pid, SIGKILL); waitpid(pid, &st, 0); throw runtime_error("Windows did not answer"); }
    return WIFSIGNALED(st) ? -WTERMSIG(st) : WEXITSTATUS(st);
}

static pid_t proton(const string &verb, vector<string> args, const string &cwd = HOME, const Env &extra = {}, int out = -1) {
    args.insert(args.begin(), proton_dir + (plain ? "/bin/wine" : "/proton"));
    if (!plain) args.insert(args.begin() + 1, verb);
    return start(args, cwd, extra, out);
}

static bool wineserver_alive() {
    std::error_code e;
    for (auto &d : fs::directory_iterator("/proc", e)) {
        string name;
        if (isdigit(d.path().filename().string()[0]) && std::getline(std::ifstream(d.path() / "comm"), name) && name.rfind("wineserver", 0) == 0) return true;
    }
    return false;
}

// The clean way to end everything: wineserver saves the registry, then exits.
static void end_windows() {
    finish(start({proton_dir + (plain ? "/bin/wineserver" : "/files/bin/wineserver"), "-k"}, HOME, {{"WINEPREFIX", PREFIX + "/pfx"}}), 10);
}

// ---- the agent

// Direct3D through Vulkan. Proton brings its own; plain Wine needs it copied in.
static void install_dxvk() {
    for (auto [from, to] : {std::pair{"x86_64-windows", "system32"}, {"i386-windows", "syswow64"}})
        for (string dll : {"d3d9", "d3d10core", "d3d11", "dxgi", "d3d12", "d3d12core", "d3d12_vkd3d"})
            if (fs::path f = proton_dir + "/dxvk/" + from + "/" + dll + ".dll"; fs::exists(f))
                fs::copy_file(f, PREFIX + "/pfx/drive_c/windows/" + to + "/" + dll + ".dll", fs::copy_options::overwrite_existing);
}

// Programs that asked to go on after a restart (RunOnce). Windows starts them at sign-in; Wine does so only for those
// registered for all users. Read from the file, because the registry isn't running yet.
static vector<std::pair<string, string>> after_restart() {
    vector<std::pair<string, string>> out;
    std::ifstream in(PREFIX + "/pfx/user.reg");
    bool here = false;
    auto text = [](const string &s, size_t &i) {        // "..." with \\, \" and \x20ac inside
        string t;
        for (i++; i < s.size() && s[i] != '"'; i++) {
            if (s[i] != '\\' || i + 1 >= s.size()) { t += s[i]; continue; }
            if (s[++i] != 'x') { t += s[i]; continue; }
            unsigned c = 0; int n = 0;
            while (n < 4 && i + 1 < s.size() && isxdigit((unsigned char)s[i + 1])) { c = c * 16 + std::stoi(string(1, s[++i]), nullptr, 16); n++; }
            if (c < 0x80) t += char(c);
            else if (c < 0x800) { t += char(0xc0 | c >> 6); t += char(0x80 | (c & 63)); }
            else { t += char(0xe0 | c >> 12); t += char(0x80 | (c >> 6 & 63)); t += char(0x80 | (c & 63)); }
        }
        i++;
        return t;
    };
    for (string line; std::getline(in, line); ) {
        if (line[0] == '[') here = line.rfind("[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\RunOnce]", 0) == 0;
        if (!here || line[0] != '"') continue;
        size_t i = 0;
        string name = text(line, i);
        if (i = line.find('"', i); i != string::npos) out.push_back({name, text(line, i)});
    }
    return out;
}

static void go_on(const vector<std::pair<string, string>> &what) {
    for (size_t i = 0; i < what.size(); i++) {
        const auto &[name, command] = what[i];
        finish(proton("run", {"reg", "delete", "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce", "/v", name, "/f"}));     // first, as Windows does: once is once
        if (command.empty()) continue;
        const string bat = RUN + "/once" + std::to_string(i) + ".bat";       // a file, so that all quotes arrive as they are
        std::ofstream(bat) << "@echo off\r\nchcp 65001 >nul\r\n" << command << "\r\n";
        std::thread([bat] { try { finish(proton("run", {"cmd", "/c", bat})); } catch (const std::exception &) {} }).detach();
    }
}

// Create the Windows folder and registry on first use, and the shared drives.
static void prepare() {
    static std::mutex one;
    static bool booted = false;
    std::lock_guard hold(one);
    const string dos = PREFIX + "/pfx/dosdevices";
    if (!fs::exists(HOME + "/.ready")) {
        Env quiet;
        if (plain) {
            // Without its .NET (mono) or browser (gecko), Wine stops to ask about downloading them. With them, they must be set up now, or never work.
            auto have = [](const char *what) { std::error_code e; return fs::is_directory(proton_dir + "/share/wine/" + what, e); };
            quiet["WINEDLLOVERRIDES"] = string(have("mono") ? "" : "mscoree=;") + (have("gecko") ? "" : "mshtml=;") + "winemenubuilder.exe=d";
        }
        int code = finish(proton("waitforexitandrun", {"cmd", "/c", "exit"}, HOME, quiet));
        if (code || !fs::is_directory(dos)) throw runtime_error("Windows setup failed (code " + std::to_string(code) + ")");
        if (plain) install_dxvk();
        // What else this Wine wants done once, see engine.cpp.
        if (plain && fs::exists(proton_dir + "/setup.bat") && finish(proton("waitforexitandrun", {"cmd", "/c", "Z:\\opt\\winbox\\proton\\setup.bat"}, HOME, quiet))) throw runtime_error("Windows setup failed");
        std::ofstream(HOME + "/.ready");
    }
    auto exists = [](const string &p) { return fs::symlink_status(p).type() != fs::file_type::not_found; };
    if (!exists(dos + "/w:")) fs::create_symlink(HOME + "/Shared", dos + "/w:");
    // H: is the user's own files, when the sandbox may see them.
    const string mine = HOME + "/Linux", h = dos + "/h:";
    if (fs::is_directory(mine) && !fs::is_empty(mine)) {
        if (!exists(h)) fs::create_symlink(mine, h);
    } else if (fs::is_symlink(h) && fs::read_symlink(h) == mine) fs::remove(h);
    if (booted) return;
    const auto once = after_restart();
    // Windows raises BootId at every start; Wine never does. Programs using Boost.Interprocess
    // otherwise trip over state left behind by the previous run.
    finish(proton("run", {"reg", "add", "HKLM\\System\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters",
                          "/v", "BootId", "/t", "REG_DWORD", "/d", std::to_string(long(now()) - 1700000000), "/f"}));
    booted = true;
    go_on(once);
}

// What Windows would run for a link like name:/... Looked up here because Wine's own lookup
// misses handlers registered for one user only (HKCU).
static vector<string> link_command(const string &url) {
    for (string root : {"HKCU", "HKLM"}) {
        int p[2];
        if (pipe2(p, O_CLOEXEC)) throw runtime_error("no pipe");
        pid_t pid = proton("runinprefix", {"reg", "query", root + "\\Software\\Classes\\" + url.substr(0, url.find(':')) + "\\shell\\open\\command", "/ve"}, HOME, {}, p[1]);
        close(p[1]);
        string text, line;
        char buf[4096];
        for (ssize_t n; (n = read(p[0], buf, sizeof buf)) > 0; ) text.append(buf, n);
        close(p[0]);
        finish(pid);
        for (std::istringstream in(text); std::getline(in, line); ) {
            size_t at = line.find("REG_");
            if (at == string::npos || (at = line.find("SZ", at)) == string::npos) continue;
            line = line.substr(at + 2);
            while (!line.empty() && isspace((unsigned char)line.back())) line.pop_back();
            vector<string> words;
            for (size_t i = 0; (i = line.find_first_not_of(" \t", i)) != string::npos; ) {
                bool q = line[i] == '"';
                size_t end = std::min(line.find_first_of(q ? "\"" : " \t", i + q), line.size());
                string w = line.substr(i + q, end - i - q);
                words.push_back(w == "%1" || w == "%L" || w == "%l" ? url : w);
                i = end + q;
            }
            if (!words.empty()) return words;
        }
    }
    throw runtime_error("Nothing in this sandbox handles that kind of link");
}

static std::mutex lock;
static int active = 0;
static double last_busy = 0;

static string read_line(int fd) {
    string s;
    char c[4096];
    for (ssize_t n; s.size() < 1 << 20 && (n = recv(fd, c, sizeof c, 0)) > 0; )
        if (s.append(c, n); s.find('\n') != string::npos) return s.substr(0, s.find('\n'));
    return s;
}

static void serve(int fd) {
    auto say = [fd](const Json &m) { string s = m.dump() + "\n"; (void)!send(fd, s.data(), s.size(), MSG_NOSIGNAL); };
    using M = vector<std::pair<string, Json>>;
    bool only_asking = false;
    try {
        Json req = Json::parse(read_line(fd));
        if (req["busy"]) {
            only_asking = true;
            std::unique_lock hold(lock);
            int n = active - 1;
            hold.unlock();
            say(M{{"status", "busy"}, {"count", n}});
        } else if (req["quit"]) {
            end_windows();
            say(M{{"status", "quit"}});
        } else {
            prepare();
            vector<string> args;
            if (req["link"]) args = link_command(req["link"].text);
            else for (auto &a : req["args"].list) args.push_back(a.text);
            if (args.empty()) throw runtime_error("Nothing to start");
            // For the Problems page, see report.cpp. Only the name: links to open may hold sign-in codes.
            string name = args[0] == "msiexec" || args[0] == "cmd" || args[0] == "start" ? args[std::min<size_t>(2, args.size() - 1)] : args[0];
            name = name.substr(name.find_last_of("\\/") + 1);
            std::erase_if(name, [](unsigned char c) { return c < 32; });
            auto note = [&](const string &what) { dprintf(1, "winbox: @%ld %s %s\n", long(time(nullptr)), what.c_str(), name.c_str()); };
            pid_t pid = proton("run", args, req["cwd"] ? req["cwd"].text : HOME);
            if (!req["link"]) note("started");
            say(M{{"status", "started"}});
            const int code = finish(pid);
            if (!req["link"]) note("ended " + std::to_string(code));
            say(M{{"status", "exit"}, {"code", code}});
        }
    } catch (const std::exception &e) {
        say(M{{"status", "error"}, {"message", e.what()}});
    }
    close(fd);
    std::lock_guard hold(lock);
    active--;
    if (!only_asking) last_busy = now();
}

static int listen_on(const string &path, bool connect_instead = false) {
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un a{AF_UNIX, {}};
    path.copy(a.sun_path, sizeof a.sun_path - 1);
    if (connect_instead ? connect(s, (sockaddr *)&a, sizeof a) : bind(s, (sockaddr *)&a, sizeof a) || listen(s, 8))
        throw runtime_error(path + ": " + strerror(errno));
    return s;
}

// One per sandbox: several programs can then share one wineserver, which keeps the registry
// consistent. Ends, and the sandbox with it, once every Windows program is gone.
static int agent(bool only_setup) {
    proton_dir = getenv_or("WINBOX_PROTON");
    unsetenv("WINBOX_PROTON");
    plain = !fs::exists(proton_dir + "/proton");
    if (fs::exists("/opt/winbox/steady.so")) {
        string old = getenv_or("LD_PRELOAD");
        setenv("LD_PRELOAD", (old + (old.empty() ? "" : ":") + "/opt/winbox/steady.so").c_str(), 1);
    }
    string path = "/opt/winbox/bin:" + (plain ? proton_dir + "/bin:" : "") + getenv_or("PATH");     // our xdg-open first
    setenv("PATH", path.c_str(), 1);
    if (plain) {
        setenv("WINEPREFIX", (PREFIX + "/pfx").c_str(), 1);
        setenv("WINEDEBUG", "fixme-all", 0);
        // OpenGL inside a window: Wine copies the picture before it has arrived, so the last one stays up (UPSTREAM.md, 12).
        // Costs the limit to the screen's refresh rate. Proton doesn't have the problem.
        setenv("vblank_mode", "0", 0);
        if (fs::is_directory(proton_dir + "/dxvk") && !fs::exists(proton_dir + "/setup.bat")) setenv("WINEDLLOVERRIDES", "d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core=n,b;winemenubuilder.exe=d", 0);
    }
    fs::create_directories(plain ? PREFIX + "/pfx" : PREFIX);
    fs::create_directories(HOME + "/.steam");
    if (only_setup) {       // only get Windows ready, see core.cpp
        prepare();
        end_windows();
        for (double end = now() + 15; wineserver_alive() && now() < end; ) pause_ms(100);
        return 0;
    }
    const string sock = RUN + "/agent.sock";
    int s = listen_on(sock);
    const double limit = now() + 30;        // nobody ever asked for anything
    bool used = false;
    last_busy = now();
    for (pollfd p{s, POLLIN, 0};;) {
        if (poll(&p, 1, 500) > 0) {
            int c = accept4(s, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) continue;
            used = true;
            { std::lock_guard hold(lock); active++; }
            std::thread(serve, c).detach();
            continue;
        }
        std::unique_lock hold(lock);
        bool busy = active > 0;
        hold.unlock();
        busy = busy || wineserver_alive();
        hold.lock();
        if (busy) last_busy = now();
        else if (used ? now() - last_busy > 3 : now() > limit) { unlink(sock.c_str()); _exit(0); }
    }
}

// ---- the walls

static const char *LAN = "0.0.0.0/8, 10.0.0.0/8, 100.64.0.0/10, 127.0.0.0/8, 169.254.0.0/16, 172.16.0.0/12, "
                         "192.0.0.0/24, 192.168.0.0/16, 198.18.0.0/15, 224.0.0.0/3";
static const char *THIS_PC = "127.0.0.0/8, 169.254.0.0/16";     // even with "full", never this computer's localhost

static void firewall(const string &network) {
    if (network != "internet" && network != "full") throw runtime_error("unknown network setting " + network);
    const string rules = string("table inet winbox { chain out {\n"
        "type filter hook output priority 0; policy accept;\n"
        "oif lo accept\n"
        "ip daddr 169.254.1.53 udp dport 53 accept\n"
        "ip daddr 169.254.1.53 tcp dport 53 accept\n"
        "ip daddr { ") + (network == "full" ? THIS_PC : LAN) + " } reject\n"
        "meta nfproto ipv6 reject\n}\n}\n";
    int p[2];
    if (pipe2(p, O_CLOEXEC)) throw runtime_error("no pipe");
    pid_t pid = fork();
    if (pid == 0) { dup2(p[0], 0); execl("/usr/sbin/nft", "nft", "-f", "-", nullptr); _exit(127); }
    close(p[0]);
    bool sent = write(p[1], rules.data(), rules.size()) == ssize_t(rules.size());
    close(p[1]);
    if (pid < 0 || !sent || finish(pid)) throw runtime_error("could not set up the firewall");
}

// X11's MIT-SHM passes SysV memory IDs to the X server, which looks them up among the HOST's segments. From a
// box with its own IDs, that hits other programs' memory or crashes the caller. With no segments allowed,
// programs fall back to sending pictures over the X connection.
static void no_shared_memory() {
    if (unshare(CLONE_NEWIPC)) throw runtime_error(string("unshare ipc: ") + strerror(errno));
    std::ofstream f("/proc/sys/kernel/shmmni");
    if (!(f << "0" << std::flush) || shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0600) != -1) throw runtime_error("shared memory is still available");
}

int main(int argc, char **argv) try {
    const string me = fs::path(argv[0]).filename(), what = argc > 1 ? argv[1] : "";
    if (me == "xdg-open") {
        string s = Json(vector<std::pair<string, Json>>{{"open", argv[argc - 1]}}).dump() + "\n";
        return send(listen_on(RUN + "/host.sock", true), s.data(), s.size(), MSG_NOSIGNAL) < 0;
    }
    if (what == "agent") return agent(argc > 2 && string(argv[2]) == "setup");
    if (what == "walls" && argc > 3) {      // root of a private user namespace only; any failure stops the launch
        if (string(argv[2]) != "off") firewall(argv[2]);
        no_shared_memory();
        prctl(PR_SET_PDEATHSIG, SIGKILL);   // still end with our parent (changing namespace resets this)
        execv(argv[3], argv + 3);
        throw runtime_error(string(argv[3]) + ": " + strerror(errno));
    }
    std::cerr << "This program is started by winbox.\n";
    return 2;
} catch (const std::exception &e) {
    std::cerr << "winbox: " << e.what() << "\n";
    return 1;
}
