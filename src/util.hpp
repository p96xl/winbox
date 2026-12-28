// Files and processes, shared by all of winbox's programs.
#pragma once
#include "json.hpp"
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <poll.h>
#include <sstream>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
using std::string, std::vector;
using Args = vector<string>;
using Map = vector<std::pair<string, Json>>;

struct Error : std::runtime_error { using runtime_error::runtime_error; };

inline double now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
inline void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
inline string env_or(const char *name, const string &other = "") { const char *v = getenv(name); return v && *v ? v : other; }
inline bool starts(const string &s, const string &with) { return s.compare(0, with.size(), with) == 0; }
inline string lower(string s) { for (char &c : s) if (c >= 'A' && c <= 'Z') c |= 32; return s; }
inline string strip(string s) {
    while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
    return s.substr(std::min(s.find_first_not_of(" \t\r\n"), s.size()));
}
inline Args split(const string &s, char at) { Args out; string x; for (std::istringstream in(s); std::getline(in, x, at); ) out.push_back(x); return out; }
inline Args &operator+=(Args &a, const Args &b) { a.insert(a.end(), b.begin(), b.end()); return a; }

inline string read_file(const fs::path &p) { std::ifstream f(p, std::ios::binary); std::ostringstream s; s << f.rdbuf(); return s.str(); }
inline void write_file(const fs::path &p, const string &text) {
    std::ofstream f(p, std::ios::binary);
    if (!(f << text << std::flush)) throw Error("Could not write " + p.string());
}
inline bool there(const fs::path &p) { std::error_code e; return fs::exists(p, e); }
inline bool real_dir(const fs::path &p) { std::error_code e; return fs::is_directory(fs::symlink_status(p, e)); }

struct Start {
    string cwd;
    std::map<string, string> env;
    int in = -1, out = -1, err = -1;        // -1: /dev/null for in, otherwise the same as ours
    bool die_with_us = false, own_session = false;
};

inline pid_t start(const Args &args, const Start &o = {}) {
    vector<char *> argv, envp;
    for (auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    Args env;
    for (char **e = environ; *e; e++) if (string s = *e; !o.env.count(s.substr(0, s.find('=')))) env.push_back(s);
    for (auto &[k, v] : o.env) env.push_back(k + "=" + v);
    for (auto &e : env) envp.push_back(e.data());
    envp.push_back(nullptr);
    int tell[2], bad = 0, us = getpid();
    if (pipe2(tell, O_CLOEXEC)) throw Error("Too many open files");
    pid_t pid = fork();
    if (pid == 0) {     // only simple system calls from here: other threads may have held locks
        if (o.die_with_us && (prctl(PR_SET_PDEATHSIG, SIGKILL), getppid() != us)) _exit(1);
        if (o.own_session) setsid();
        signal(SIGPIPE, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        dup2(o.in >= 0 ? o.in : open("/dev/null", O_RDONLY), 0);
        if (o.out >= 0) dup2(o.out, 1);
        if (o.err >= 0) dup2(o.err, 2);
        dup3(tell[1], 3, O_CLOEXEC);
        close_range(4, ~0u, 0);
        if (o.cwd.empty() || !chdir(o.cwd.c_str())) execvpe(argv[0], argv.data(), envp.data());
        bad = errno;
        (void)!write(3, &bad, sizeof bad);
        _exit(127);
    }
    close(tell[1]);
    if (pid > 0 && read(tell[0], &bad, sizeof bad) <= 0) bad = 0;
    close(tell[0]);
    if (bad) waitpid(pid, nullptr, 0);
    if (pid < 0 || bad) throw Error("Could not start " + args[0] + ": " + strerror(bad ? bad : errno));
    return pid;
}

inline int code_of(int st) { return WIFSIGNALED(st) ? -WTERMSIG(st) : WEXITSTATUS(st); }

// Wait for a process; with a limit in seconds, kill it when that is over.
inline int finish(pid_t pid, double secs = 0) {
    int st = 0;
    for (double end = now() + secs; waitpid(pid, &st, secs ? WNOHANG : 0) <= 0; ) {
        if (!secs) { if (errno == EINTR) continue; return -1; }
        if (now() > end) { kill(pid, SIGKILL); waitpid(pid, &st, 0); throw Error("It did not answer in time"); }
        pause_ms(20);
    }
    return code_of(st);
}

struct Result { int code; string text; };

// Run a program and collect what it prints.
inline Result run(const Args &args, const string &input = "", double secs = 0, Start o = {}) {
    int out[2], in[2];
    if (pipe2(out, O_CLOEXEC) || pipe2(in, O_CLOEXEC)) throw Error("Too many open files");
    o.out = out[1];
    if (!input.empty()) o.in = in[0];
    int quiet = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (o.err < 0) o.err = quiet;
    pid_t pid;
    try { pid = start(args, o); } catch (...) { for (int f : {out[0], out[1], in[0], in[1], quiet}) close(f); throw; }
    close(out[1]); close(in[0]); close(quiet);
    std::thread feed([&] { for (size_t at = 0; at < input.size(); ) { ssize_t n = write(in[1], input.data() + at, input.size() - at); if (n <= 0) break; at += n; } close(in[1]); });
    string text;
    char buf[65536];
    bool late = false;
    for (double end = now() + secs;;) {
        pollfd p{out[0], POLLIN, 0};
        if (secs && poll(&p, 1, std::max(0, int((end - now()) * 1000))) == 0) { late = true; kill(pid, SIGKILL); break; }
        ssize_t n = read(out[0], buf, sizeof buf);
        if (n <= 0) break;
        text.append(buf, n);
    }
    close(out[0]);
    feed.join();
    int code = finish(pid);
    if (late) throw Error(args[0] + " took too long");
    return {code, text};
}

// ---- local sockets that carry one JSON message per line

inline int unix_socket(const string &path, bool dial, bool must = true) {
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un a{AF_UNIX, {}};
    path.copy(a.sun_path, sizeof a.sun_path - 1);
    if (dial ? connect(s, (sockaddr *)&a, sizeof a) : bind(s, (sockaddr *)&a, sizeof a) || listen(s, 8)) {
        int e = errno;
        close(s);
        if (must) throw Error(path + ": " + strerror(e));
        return -1;
    }
    return s;
}

struct Line {       // one end of such a connection; closes itself
    int fd;
    string rest;
    explicit Line(int f, double limit = 0) : fd(f) {
        timeval t{long(limit), long((limit - long(limit)) * 1e6)};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
    }
    Line(const Line &) = delete;
    ~Line() { close(fd); }
    bool say(const Json &m) { string s = m.dump() + "\n"; return send(fd, s.data(), s.size(), MSG_NOSIGNAL) == ssize_t(s.size()); }
    string hear(size_t most = 1 << 20) {        // empty: closed, too long or too late
        char buf[4096];
        while (rest.find('\n') == string::npos) {
            ssize_t n = recv(fd, buf, sizeof buf, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0 || rest.size() > most) return "";
            rest.append(buf, n);
        }
        string s = rest.substr(0, rest.find('\n'));
        rest.erase(0, s.size() + 1);
        return s;
    }
};
