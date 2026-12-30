#include "core.hpp"
#include <algorithm>
#include <iostream>
#include <mutex>
#include <regex>
#include <set>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>

static fs::path home_dir() { return env_or("HOME", "/"); }
const fs::path ROOT = [] { fs::path p = fs::read_symlink("/proc/self/exe").parent_path(); return p.filename() == "build" ? p.parent_path() : p; }();
const fs::path DATA = env_or("WINBOX_DATA", home_dir() / ".local/share/winbox"), SHARED = env_or("WINBOX_SHARED", home_dir() / "WinApps"),
               BOXES = DATA / "boxes", RUNTIME = DATA / "runtime/.local/share", PROTONS = RUNTIME / "Steam/compatibilitytools.d",
               RUNNERS = DATA / "runners",      // plain Wine builds: a folder with bin/wine, optionally dxvk/
               PASTA = DATA / "tools/passt/usr/bin/pasta", USER_HOME = env_or("WINBOX_HOME", home_dir());

static const Json DEFAULTS = Map{{"network", "internet"}, {"files", "shared"}, {"sound", true}, {"proton", {}}, {"browser", "ask"},
                                 {"browser_sites", Args{}}, {"links", Args{}}, {"linger", false}, {"env", Map{}}, {"temporary", false}};

// ---- Proton and Wine versions

static bool newer(const string &a, const string &b) {
    auto numbers = [](const string &s) {
        vector<long> out;
        for (size_t i = 0; i < s.size(); )
            if (isdigit((unsigned char)s[i])) { char *e; out.push_back(strtol(&s[i], &e, 10)); i = e - s.data(); } else i++;
        return out;
    };
    return numbers(a) > numbers(b);
}

static Args having(const fs::path &dir, const string &file) {
    Args out;
    std::error_code e;
    for (auto &d : fs::directory_iterator(dir, e)) if (there(d.path() / file)) out.push_back(d.path().filename());
    std::stable_sort(out.begin(), out.end(), newer);
    return out;
}

bool ready() { return there(PASTA) && there(RUNTIME / "umu/steamrt4/_v2-entry-point") && !having(PROTONS, "proton").empty(); }

string newest_proton() {
    auto all = having(PROTONS, "proton");
    if (all.empty()) throw Error("Proton is not installed yet. Run: winbox setup");
    return all[0];
}

Args runners() { Args all = having(PROTONS, "proton"); return all += having(RUNNERS, "bin/wine"); }

fs::path runner_dir(const string &name) {
    if (std::regex_match(name, std::regex("[\\w.+-]+")) && name.find_first_not_of('.') != string::npos) {
        if (there(PROTONS / name / "proton")) return PROTONS / name;
        if (there(RUNNERS / name / "bin/wine")) return RUNNERS / name;
    }
    throw Error("No such Proton or Wine version: " + name);
}

// ---- small things

void write_json(const fs::path &p, const Json &v) {
    fs::path tmp = p;
    tmp.replace_extension(".tmp");
    write_file(tmp, v.dump(0) + "\n");
    fs::rename(tmp, p);
}

string digest(const string &tool, const string &text) {
    static std::map<string, string> known;
    static std::mutex one;
    std::lock_guard hold(one);
    string &d = known[tool + text];
    if (d.empty()) d = run({tool}, text).text.substr(0, tool == "md5sum" ? 32 : tool == "sha1sum" ? 40 : 64);
    if (d.empty()) throw Error(tool + " did not work");
    return d;
}

Lock::Lock(const fs::path &file, double wait, const string &busy) {
    fd = open(file.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) throw fs::filesystem_error("open", file, std::error_code(errno, std::generic_category()));
    for (double end = now() + wait; flock(fd, LOCK_EX | LOCK_NB); pause_ms(100))
        if (now() >= end) { close(fd); fd = -1; throw Error(busy); }
}

static string stamp() { char b[32]; time_t t = time(nullptr); strftime(b, sizeof b, "%Y%m%d-%H%M%S", localtime(&t)); return b; }

static void copy_tree(const fs::path &from, const fs::path &to) {
    fs::remove_all(to);
    if (::run({"cp", "-a", "--reflink=auto", from, to}).code) throw Error("Could not copy " + from.filename().string() + ". Is the disk full?");
}

static bool chosen(const Choice *from, size_t n, const string &key) { return std::any_of(from, from + n, [&](auto &c) { return key == c.key; }); }

// ---- a box and its settings

Box::Box(const string &n) : name(n), dir(BOXES / n), home(dir / "home"), run(dir / "run"), shared(SHARED / n), log(dir / "last.log") {
    if (!std::regex_match(n, std::regex("[a-z0-9][a-z0-9-]{0,30}"))) throw Error("Sandbox names use lowercase letters, numbers and dashes (31 at most).");
}

const Box &Box::need() const {
    if (!exists()) throw Error("There is no sandbox called '" + name + "'.");
    return *this;
}

Json Box::config() const {
    Json c = DEFAULTS;
    for (auto &[k, v] : Json::parse(read_file(dir / "config.json")).map) c.set(k, v);
    return c;
}

void Box::configure(const Json &changes) const {
    Json c = exists() ? config() : DEFAULTS;
    for (auto &[k, v] : changes.map) c.set(k, v);
    if (!chosen(NETWORKS, std::size(NETWORKS), c["network"].text)) throw Error("network must be one of: internet, off, full");
    if (!chosen(FILES, std::size(FILES), c["files"].text)) throw Error("files must be one of: shared, folders, home");
    if (c["proton"]) runner_dir(c["proton"].text);
    write_json(dir / "config.json", c);
}

void Box::create(const Json &settings) const {
    if (exists()) throw Error("A sandbox called '" + name + "' already exists.");
    fs::create_directories(home);
    fs::create_directories(run);
    fs::permissions(dir, fs::perms::owner_all);
    Json c = Map{{"proton", newest_proton()}};      // pinned, so a newer one never changes a box that works
    for (auto &[k, v] : settings.map) c.set(k, v);
    configure(c);
}

Json Box::apps() const { return there(dir / "apps.json") ? Json::parse(read_file(dir / "apps.json")) : Json(Map{}); }

vector<Box> all_boxes() {
    vector<Box> out;
    std::error_code e;
    for (auto &d : fs::directory_iterator(BOXES, e))
        if (there(d.path() / "config.json")) try { out.emplace_back(d.path().filename()); } catch (const Error &) {}
    std::sort(out.begin(), out.end(), [](auto &a, auto &b) { return a.name < b.name; });
    return out;
}

Lock Box::stopped(double wait) const { return Lock(dir / "alive.lock", wait, "Sandbox '" + name + "' is running. Close its programs first."); }
bool Box::running() const { try { stopped(); return false; } catch (const Error &) { return true; } }

// ---- copies to go back to

static const string BEFORE = "-before-undo";
static bool before_undo(const fs::path &p) { string s = p.filename(); return s.size() > BEFORE.size() && s.substr(s.size() - BEFORE.size()) == BEFORE; }

vector<fs::path> Box::snapshots() const {
    vector<fs::path> out;
    std::error_code e;
    for (auto &d : fs::directory_iterator(dir / "snapshots", e)) out.push_back(d.path());
    std::sort(out.begin(), out.end());
    return out;
}

fs::path Box::snapshot() const {
    Lock hold = stopped(5);
    fs::create_directories(dir / "snapshots");
    fs::path to = dir / "snapshots" / stamp();
    copy_tree(home, dir / "snapshot.part");
    fs::rename(dir / "snapshot.part", to);
    return to;
}

fs::path Box::undo() const {
    fs::path last;
    {
        Lock hold = stopped(5);
        for (auto &s : snapshots()) if (!before_undo(s)) last = s;
        if (last.empty()) throw Error("This sandbox has no snapshot to go back to.");
        copy_tree(last, dir / "restore.part");
        for (auto &s : snapshots()) if (before_undo(s)) fs::remove_all(s);
        fs::rename(home, dir / "snapshots" / (stamp() + BEFORE));
        fs::rename(dir / "restore.part", home);
    }
    menu::sync(*this);
    return last;
}

void Box::remove() const {
    Json links;
    {
        Lock hold = stopped(5);
        links = config()["links"];
        menu::remove(*this);
        fs::remove_all(dir);
    }
    browser::forget_links(links);
    menu::write_entries();
    std::error_code e;
    fs::remove(shared, e);      // only if empty: files the user put there are kept
}

// ---- programs

static string ext_of(const string &p) { return lower(fs::path(p).extension()); }
bool is_program(const string &p) { string e = ext_of(p); return e == ".exe" || e == ".msi" || e == ".bat" || e == ".cmd"; }

static bool same_content(const fs::path &a, const fs::path &b) {
    if (fs::file_size(a) != fs::file_size(b)) return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    return std::equal(std::istreambuf_iterator<char>(x), {}, std::istreambuf_iterator<char>(y));
}

// ---- programs that come with more files

static bool is_installer(const fs::path &p) { return ext_of(p) != ".exe" || std::regex_search(p.stem().string(), std::regex("set-?up|install|update|autorun", std::regex::icase)); }

// A CD, DVD or opened .iso, or anything else that can't be written to.
static bool on_disc(const fs::path &p) {
    struct statvfs v;
    return !statvfs(p.c_str(), &v) && (v.f_flag & ST_RDONLY);
}

static bool has_autorun(const fs::path &dir) {
    std::error_code e;
    for (auto &q : fs::directory_iterator(dir, e)) if (lower(q.path().filename()) == "autorun.inf") return true;
    return false;
}

// Everything that belongs to a program: the whole disc, a copy of one, all of Disk1, Disk2..., else the folder it is in.
fs::path program_folder(const fs::path &program) {
    const fs::path dir = program.parent_path();
    struct stat a, b;
    if (on_disc(dir)) {
        fs::path top = dir;
        while (top != top.parent_path() && !stat(top.c_str(), &a) && !stat(top.parent_path().c_str(), &b) && a.st_dev == b.st_dev) top = top.parent_path();
        if (top != "/") return top;
    }
    fs::path up = dir;
    for (int i = 0; i < 4 && !is_common_folder(up); i++, up = up.parent_path()) if (has_autorun(up)) return up;
    if (std::regex_match(dir.filename().string(), std::regex("(disk|disc|cd|dvd)[ _-]?1", std::regex::icase)) && !is_common_folder(dir.parent_path())) return dir.parent_path();
    return dir;
}

// Will it most likely not work without them? Never for folders like Downloads, which hold much that is not the program's business.
bool needs_folder(const fs::path &program) {
    const fs::path root = program_folder(program);
    if (is_common_folder(root)) return false;
    if (on_disc(root) || root != program.parent_path() || has_autorun(root)) return true;
    // The top of a USB stick or drive, with whatever else is on it.
    if (struct stat a, b; !stat(root.c_str(), &a) && !stat(root.parent_path().c_str(), &b) && a.st_dev != b.st_dev) return false;
    std::error_code e;
    for (auto &q : fs::directory_iterator(root, e)) {
        string x = ext_of(q.path());
        if (q.path() == program || q.path().filename().string()[0] == '.') continue;
        if (x == ".dll" || x == ".cab" || x == ".bin" || x == ".msi" || x == ".pak" || x == ".hdr") return true;
        if (is_installer(program) && q.is_directory(e) && !q.is_symlink(e)) return true;
    }
    return false;
}

// In bytes; -1 if there are too many files to count quickly.
long long folder_size(const fs::path &dir) {
    long long sum = 0; int n = 0;
    std::error_code e, f;
    for (fs::recursive_directory_iterator i(dir, fs::directory_options::skip_permission_denied, e), end; !e && i != end; i.increment(e)) {
        if (++n > 50000) return -1;
        if (i->is_regular_file(f) && !i->is_symlink(f)) sum += i->file_size(f);
    }
    return sum;
}

static void copy_one(const fs::path &from, const fs::path &to) {
    fs::copy_file(from, to);
    fs::permissions(to, fs::perms::owner_write, fs::perm_options::add);
    fs::last_write_time(to, fs::last_write_time(from));       // some installers compare dates
}

// Discs hold read-only files and folders; the copies must be writable, or they can't be filled and later deleted.
static void copy_folder(const fs::path &from, const fs::path &to) {
    for (auto &q : fs::recursive_directory_iterator(from)) {
        const fs::path out = to / q.path().lexically_relative(from);
        if (q.is_symlink()) fs::copy_symlink(q.path(), out);
        else if (q.is_directory()) fs::create_directory(out);
        else if (q.is_regular_file()) copy_one(q.path(), out);
    }
}

// Copy a program into the box. The original is never exposed to it.
string Box::add_program(const string &path, bool whole_folder) const {
    std::error_code e;
    fs::path src = fs::canonical(path, e);
    if (e || !fs::is_regular_file(src) || !is_program(src)) throw Error("Not a Windows program: " + path);
    // Installers and scripts run once; only programs are kept.
    bool installer = is_installer(src);
    if (!installer && !whole_folder)
        for (auto &[key, a] : apps().map) {       // same file as last time: use the copy already there
            string t = a["target"].text;
            auto have = t[0] == '/' ? menu::host_path(*this, t) : std::nullopt;
            if (have && have->filename() == src.filename() && same_content(*have, src)) return t;
        }
    fs::path base = home / (installer ? "incoming" : "Programs");
    if (fs::is_symlink(base)) throw Error("The sandbox's program folder is not a real folder; refusing to write there.");
    fs::create_directories(base);
    const fs::path from = whole_folder ? program_folder(src) : src.parent_path();
    if (whole_folder && folder_size(from) > (long long)fs::space(base).available - (1LL << 30)) throw Error("There is not enough free disk space to copy " + from.string() + " into the sandbox.");
    string dest = base / "pXXXXXX";
    if (!mkdtemp(dest.data())) throw Error("Could not write to the sandbox.");
    try {
        if (whole_folder) copy_folder(from, dest);
        else {
            // Installers in parts: Setup.exe with Setup-1.bin, Setup-2.bin... Those come along by themselves.
            const string stem = lower(src.stem());
            for (auto &q : fs::directory_iterator(from)) {
                string x = ext_of(q.path()), n = lower(q.path().stem());
                if (q.path() == src || (q.is_regular_file() && !q.is_symlink() && (x == ".bin" || x == ".cab") && (n == stem || (starts(n, stem + "-") && n.find_first_not_of("0123456789", stem.size() + 1) == string::npos)))) {
                    fs::path out = fs::path(dest) / q.path().filename();
                    copy_one(q.path(), out);
                }
            }
        }
    } catch (const fs::filesystem_error &x) {
        fs::remove_all(dest, e);
        throw Error("Could not copy " + x.path1().string() + ": " + x.code().message());
    }
    string inside = H + "/" + (fs::path(base.filename()) / fs::path(dest).filename() / src.lexically_relative(from)).string();
    if (!installer && !config()["temporary"]) menu::add_portable(*this, src.stem(), inside);
    return inside;
}

// target: a path inside the box (/home/winbox/...) or a Windows path (C:\...) or command.
int Box::launch(const string &target, const Args &args, bool wait, const Status &status) const {
    if (!ready()) throw Error("Winbox is not set up yet. Run: winbox setup");
    bool path = target[0] == '/';
    string win = target;
    if (path) { std::replace(win.begin(), win.end(), '/', '\\'); win = "Z:" + win; }
    string e = win.find('.') == string::npos ? "" : lower(win.substr(win.rfind('.')));
    Args cmd = e == ".lnk" ? Args{"start", "/wait", win} : e == ".msi" ? Args{"msiexec", "/i", win} : e == ".bat" || e == ".cmd" ? Args{"cmd", "/c", win} : Args{target};
    return request(Map{{"args", cmd += args}, {"cwd", path ? Json(fs::path(target).parent_path().string()) : Json()}}, wait, status);
}

static const char *NOT_STARTED = "The sandbox did not start. Details: ";

int Box::request(const Json &what, bool wait, const Status &status) const {
    refresh();
    write_file(dir / "launched", "");       // its window may come to the front, see windows.cpp
    for (int i = 0; i < 3; i++) {
        Line conn(connect(status));
        conn.say(what);
        string line = conn.hear();
        if (line.empty()) continue;         // the box was just shutting down: start again
        Json m = Json::parse(line);
        if (m["status"].text == "error") throw Error(m["message"].text + ". Details: " + log.string());
        if (status) status("started");
        if (!wait) return 0;
        line = conn.hear();
        return line.empty() ? 1 : int(Json::parse(line)["code"].number);
    }
    throw Error(NOT_STARTED + log.string());
}

int Box::connect(const Status &status) const {
    Lock one(dir / "start.lock", 150, "The sandbox is still starting.");
    if (int s = dial(); s >= 0) return s;
    if (status) status("starting");
    { Lock hold = stopped(30); fs::remove(run / "agent.sock"); }
    // The last few logs stay: people often look only after trying again.
    std::error_code e;
    for (int i = 3; i > 0; i--) fs::rename(i > 1 ? dir / ("last." + std::to_string(i - 1) + ".log") : log, dir / ("last." + std::to_string(i) + ".log"), e);
    int out = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
    Start o;
    o.out = o.err = out;
    o.own_session = true;
    pid_t pid = start({ROOT / "winbox", "_supervise", name}, o);
    close(out);
    // Normally a second or two; longer when Windows is set up first.
    for (double end = now() + 120; now() < end && waitpid(pid, nullptr, WNOHANG) == 0; pause_ms(50))
        if (int s = dial(); s >= 0) return s;
    throw Error(NOT_STARTED + log.string());
}

Json Box::ask(const Json &what, double limit) const {
    int s = dial();
    if (s < 0) return {};
    Line conn(s, limit);
    conn.say(what);
    string line = conn.hear();
    try { return line.empty() ? Json() : Json::parse(line); } catch (const std::runtime_error &) { return {}; }
}

int Box::busy() const { Json n = ask(Map{{"busy", true}})["count"]; return n.type == Json::Number ? int(n.number) : -1; }

int Box::windows() const {
    std::error_code e;
    auto age = fs::file_time_type::clock::now() - fs::last_write_time(dir / "windows", e);
    string s = e ? "" : read_file(dir / "windows");
    return s.empty() || age > std::chrono::seconds(10) ? -1 : atoi(s.c_str());
}

// Before starting something: if settings or winbox itself changed and only helpers are left, start afresh.
void Box::refresh() const {
    std::error_code e;
    auto began = fs::last_write_time(dir / "pid", e);
    if (e) return;
    bool changed = false;
    for (auto &f : {dir / "config.json", ROOT / "winbox", ROOT / "build/inside", ROOT / "build/steady.so"}) changed |= fs::last_write_time(f, e) > began;
    if (changed && running() && ::run({ROOT / "winbox", "_count", read_file(dir / "pid")}).text == "0\n" && busy() <= 0) stop();
}

// Force-close everything in the box.
void Box::stop() const {
    if (!running()) return;
    write_file(dir / "stopped", "");
    int pid = atoi(read_file(dir / "pid").c_str());
    if (pid < 2 || read_file("/proc/" + std::to_string(pid) + "/cmdline").find("_supervise") == string::npos) throw Error("Could not find the running sandbox.");
    try {
        // Ask nicely first. Killing Wine outright loses registry changes from the last seconds.
        if (quit()) { stopped(10); return; }
    } catch (const std::exception &) {}
    kill(pid, SIGTERM);
    if (there(dir)) try { stopped(15); } catch (const fs::filesystem_error &) {}        // a throwaway box deletes itself
}

void Box::drop_unlisted_copies() const {
    fs::path progs = home / "Programs";
    if (!real_dir(progs)) return;
    Args keep;
    for (auto &[k, a] : apps().map) if (starts(a["target"].text, H + "/Programs/")) keep.push_back(split(a["target"].text, '/')[4]);
    for (auto &d : fs::directory_iterator(progs))
        if (real_dir(d.path()) && std::find(keep.begin(), keep.end(), d.path().filename()) == keep.end()) fs::remove_all(d.path());
}

// ---- the parent of one running sandbox

// Seconds of processor time used so far by a process and everything below it.
static double cpu_time(int pid) {
    std::multimap<int, int> kids;
    std::map<int, long> ticks;
    for (auto &d : fs::directory_iterator("/proc")) {
        int n = atoi(d.path().filename().c_str());
        string s = n ? read_file(d.path() / "stat") : "";
        if (s.empty()) continue;
        Args f = split(s.substr(s.rfind(')') + 2), ' ');
        kids.emplace(atoi(f[1].c_str()), n);
        ticks[n] = atol(f[11].c_str()) + atol(f[12].c_str());
    }
    long total = 0;
    for (vector<int> todo{pid}; !todo.empty(); ) {
        int n = todo.back();
        todo.pop_back();
        total += ticks[n];
        for (auto [a, b] = kids.equal_range(n); a != b; ++a) todo.push_back(a->second);
    }
    return double(total) / sysconf(_SC_CLK_TCK);
}

static volatile sig_atomic_t child = 0, told_to_stop = 0;

// Installers that go on after a restart leave a note for Windows. Those that need the files copied for them: what the notes say.
static string waiting_for_restart(const fs::path &home) {
    string out;
    for (auto f : {"user.reg", "system.reg"}) {
        bool here = false;
        std::istringstream in(read_file(home / "prefix/pfx" / f));
        for (string line; std::getline(in, line); ) {
            if (line[0] == '[') here = line.find("\\\\CurrentVersion\\\\RunOnce]") != string::npos;
            else if (here && line.find("\\\\incoming\\\\") != string::npos) out += line + "\n";
        }
    }
    return out;
}

// Many programs just vanish when they fail. Say so, if the log tells why.
static void tell_if_failed(const Box &b, size_t &seen) {
    std::error_code e;
    if (fs::file_size(b.log, e) <= seen || e) return;
    std::ifstream in(b.log, std::ios::binary);
    in.seekg(seen);
    const string part{std::istreambuf_iterator<char>(in), {}};
    static const std::regex ended("(?:^|\n)winbox: @\\d+ ended (-?\\d+) ([^\n]+)\n");
    bool any = false, bad = false;
    std::set<string> names;
    for (std::sregex_iterator i(part.begin(), part.end(), ended), end; i != end; ++i) { any = true; if ((*i)[1] != "0") { bad = true; names.insert((*i)[2]); } }
    if (!any) return;
    seen += part.size();
    if (Args why = bad ? problems(part) : Args{}; !why.empty())
        finish(start({"notify-send", "-a", "Winbox", "-i", "dialog-warning", (names.size() == 1 ? *names.begin() : string("A program")) + " stopped", why[0] + "\nMore in Winbox: " + b.name + ", Problems."}), 5);
}

// A program that repeats an error for hours must not fill the disk.
static void shorten(const fs::path &log) {
    const size_t most = 32 << 20, keep = 4 << 20;
    std::error_code e;
    size_t size = fs::file_size(log, e);
    if (e || size < most) return;
    std::ifstream in(log, std::ios::binary);
    in.seekg(size - keep);
    const string end{std::istreambuf_iterator<char>(in), {}};
    fs::resize_file(log, 0, e);
    std::ofstream(log, std::ios::binary | std::ios::app) << "winbox: the log got too long, its beginning was removed\n" << end;
}

int Box::supervise() const {
    fs::remove(dir / "stopped");
    bool go_on = false;
    const double quiet_limit = atof(env_or("WINBOX_QUIET", "60").c_str());      // seconds; tests use less
    const Json c = config();
    const bool temp = bool(c["temporary"]);
    int code = 1;
    {
        Lock hold = stopped(5);
        struct Tmp { string dir = fs::temp_directory_path() / "winbox-XXXXXX"; Tmp() { if (!mkdtemp(dir.data())) throw Error("no temporary folder"); } ~Tmp() { std::error_code e; fs::remove_all(dir, e); } } tmp;
        struct sigaction act{};
        act.sa_handler = [](int) { told_to_stop = 1; if (child) kill(child, SIGTERM); };
        sigaction(SIGTERM, &act, nullptr);
        fs::path page = run / "steady", report = dir / "windows", settled = home / ".settled";
        fs::remove(page);
        write_file(page, string(4096, '\0'));
        // If this process dies, however abruptly, the kernel closes the sandbox too.
        auto box_process = [&](bool setup) { Start o; o.die_with_us = true; return start(command(*this, tmp.dir, setup), o); };
        string wine = c["proton"] ? c["proton"].text : newest_proton();
        if (c["files"].text != "shared" && (fs::is_symlink(settled) || read_file(settled) != wine)) {
            // Setting up or updating Windows creates folders of its own in Documents. Let that happen before
            // the user's real folders are laid over them.
            fs::remove(settled);
            child = box_process(true);
            code = finish(child, 110);
            child = 0;
            if (told_to_stop) return 1;
            if (code) throw Error("Windows setup failed");
            write_file(settled, wine);
        }
        pid_t p = box_process(false);
        child = p;
        if (told_to_stop) kill(p, SIGTERM);
        browser::listen(*this);
        write_file(dir / "pid", std::to_string(getpid()));
        fs::remove(report);
        auto start_watch = [&] { return start({ROOT / "winbox", "_watch", std::to_string(getpid()), report, page}); };
        pid_t watcher = start_watch();
        int fd = syscall(SYS_pidfd_open, p, 0), st;
        double quiet = now(), cpu = 0;
        size_t told = 0;
        while (waitpid(p, &st, WNOHANG) == 0) {
            pollfd w{fd, POLLIN, 0};
            if (poll(&w, 1, 5000) != 0) continue;
            try { if (!temp) menu::sync(*this); browser::sync_links(*this); } catch (const std::exception &e) { std::cout << "winbox: " << e.what() << std::endl; }
            try { tell_if_failed(*this, told); } catch (const std::exception &) {}
            if (fs::file_size(log) >= (32 << 20)) { shorten(log); told = fs::file_size(log); }
            if (waitpid(watcher, nullptr, WNOHANG) != 0) watcher = start_watch();
            // Helpers and updaters often stay behind and would keep the box open for ever. Once there
            // has been no window, no launched program and hardly any work for a minute, close it.
            double used = cpu_time(p);
            if (config()["linger"] || windows() != 0 || busy() != 0 || used - cpu > 0.15) quiet = now();
            else if (now() - quiet > quiet_limit) {
                std::cout << "winbox: only background helpers left, closing the sandbox" << std::endl;
                quit();
                quiet = now();
            }
            cpu = used;
        }
        child = 0;
        code = code_of(st);
        kill(watcher, SIGTERM);
        finish(watcher);
        try { tell_if_failed(*this, told); } catch (const std::exception &) {}
        // Setup wants to go on after a restart: keep its files and start again, unless the user closed the sandbox or it got nowhere last time.
        const string note = waiting_for_restart(home);
        go_on = !note.empty() && !told_to_stop && !there(dir / "stopped") && note != read_file(dir / "restarted");
        if (note.empty()) fs::remove(dir / "restarted"); else write_file(dir / "restarted", note);
        if (note.empty() && real_dir(home / "incoming")) fs::remove_all(home / "incoming");
        if (!temp) { menu::sync(*this, true); browser::sync_links(*this); drop_unlisted_copies(); }
    }
    if (go_on) request(Map{{"args", Args{"cmd", "/c", "exit"}}}, false);
    else if (temp) remove();
    return code;
}

// ---- for the dialog

string suggest_name(const string &path) {
    using std::regex;
    string s = fs::path(path).stem();
    s = std::regex_replace(s, regex("[-_ .]*(set-?up|install(er)?|x?(64|86|32)([-_ ]?bit)?|win(dows|64|32)?)(?![a-z])", regex::icase), "");
    s = std::regex_replace(s, regex("[-_ .]*v?\\d+([._]\\d+)+.*$"), "");
    s = std::regex_replace(lower(s), regex("[^a-z0-9]+"), "-");
    auto trim = [](string x) { while (!x.empty() && x[0] == '-') x.erase(0, 1); while (!x.empty() && x.back() == '-') x.pop_back(); return x; };
    s = trim(trim(s).substr(0, 24));
    if (s.empty()) s = "app";
    string name = s;
    for (int n = 2; there(BOXES / name); n++) name = s + "-" + std::to_string(n);
    return name;
}

