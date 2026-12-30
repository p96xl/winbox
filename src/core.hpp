// Sandboxes ("boxes"): their settings, programs and life.
#pragma once
#include "util.hpp"
#include <functional>
#include <optional>

extern const fs::path ROOT, DATA, SHARED, BOXES, RUNTIME, PROTONS, RUNNERS, PASTA, USER_HOME;
inline const string H = "/home/winbox";         // home folder inside a box

struct Choice { const char *key, *label, *hint; };
inline const Choice NETWORKS[] = {{"internet", "Internet only (home network blocked)", ""}, {"off", "No network", ""}, {"full", "Internet and home network", ""}};
inline const Choice FILES[] = {
    {"shared", "Only its own shared folder", "Programs can't see your other files."},
    {"folders", "My Documents, Downloads, Pictures...", "Programs can read, change and delete files in these folders."},
    {"home", "My home folder", "Programs can read, change and delete nearly everything you have. Hidden files stay hidden."}};

struct Lock {       // held until it goes away; other processes wait or are told no
    int fd = -1;
    Lock(const fs::path &file, double wait, const string &busy);
    Lock(Lock &&o) : fd(o.fd) { o.fd = -1; }
    ~Lock() { if (fd >= 0) close(fd); }
};

using Status = std::function<void(const string &)>;

struct Box {
    string name;
    fs::path dir, home, run, shared, log;

    explicit Box(const string &name);
    bool exists() const { return there(dir / "config.json"); }
    const Box &need() const;
    Json config() const;
    void configure(const Json &changes) const;
    void create(const Json &settings = {}) const;
    Json apps() const;

    Lock stopped(double wait = 0) const;        // proves it is not running and keeps it that way
    bool running() const;
    bool used() const { return there(home / ".ready"); }        // Windows is set up in it, so the engine must stay
    vector<fs::path> snapshots() const;
    fs::path snapshot() const;
    fs::path undo() const;
    void remove() const;

    string add_program(const string &path, bool whole_folder = false) const;
    int launch(const string &target, const Args &args = {}, bool wait = false, const Status &status = {}) const;
    int request(const Json &what, bool wait = false, const Status &status = {}) const;
    void stop() const;
    int supervise() const;

private:
    int dial() const { return unix_socket((run / "agent.sock").string(), true, false); }
    int connect(const Status &status) const;
    Json ask(const Json &what, double limit = 3) const;
    bool quit() const { return ask(Map{{"quit", true}}, 12)["status"].text == "quit"; }
    int busy() const;       // launched programs still running, -1 if unknown
    int windows() const;    // windows open, -1 if unknown
    void refresh() const;
    void drop_unlisted_copies() const;
};

bool ready();
string newest_proton();
fs::path runner_dir(const string &name);
Args runners();
vector<Box> all_boxes();
string suggest_name(const string &path);
fs::path program_folder(const fs::path &program);
bool needs_folder(const fs::path &program);
long long folder_size(const fs::path &dir);
bool is_common_folder(const fs::path &dir);
bool is_program(const string &path);

// Why did it fail? report.cpp
struct Report {
    Args causes;        // in plain words
    Args parts;         // of Microsoft's, that Winbox can add to solve it
    string details;
    bool ran = false;
    string text(const Box &b) const;
};
Report report(const Box &b);
Args problems(const string &log, const Box *b = nullptr, Args *parts = nullptr);
string without_secrets(string s);
void write_json(const fs::path &p, const Json &v);
string digest(const string &tool, const string &text);      // md5sum, sha1sum or sha256sum

// parts.cpp: Microsoft's Visual C++ and .NET, added to a sandbox when a program needs them
namespace parts {
string title(const string &part);
string for_dll(const string &dll);              // the part this file belongs to, or empty
string for_address(const string &line);         // the .NET a program asks for in its error message, or empty
bool present(const Box &b, const string &part);
void add(const Box &b, const string &part);     // takes a while
}

// engine.cpp: another engine than Proton for programs that need one
namespace engine {
string for_program(const string &path);         // its name, or empty for Proton
Json settings_for(const string &path, const Status &status = {});       // downloads it the first time
}

// sandbox.cpp
Args base_sandbox();
Args command(const Box &box, const fs::path &tmp, bool setup = false);

// menu.cpp: app menu entries. Everything read there was written by sandboxed programs.
namespace menu {
std::optional<fs::path> host_path(const Box &box, const string &win);
void add_portable(const Box &box, const string &name, const string &path);
void sync(const Box &box, bool final = false);
void remove(const Box &box);
void write_entries();
}

// browser.cpp
namespace browser {
string check_url(const string &url);        // the site's name if we would open this address, else empty
void check_scheme(const string &scheme);
void listen(const Box &box);
void register_links(const Args &schemes);
void forget_links(const Json &links);        // after a sandbox is deleted
void sync_links(const Box &box);     // hook up the kinds of links its programs have registered with Windows
int deliver(const string &url);
}

int watch(int supervisor, const string &report, const string &page);        // windows.cpp
int count_windows(int supervisor);
int setup();        // setup.cpp
