// Finds out why a program failed, from the sandbox's log and the logs the program wrote itself.
#include "core.hpp"
#include <algorithm>
#include <cstring>
#include <ctime>
#include <regex>
#include <set>
#include <sstream>
#include <sys/stat.h>

static bool has(const string &s, const char *part) { return s.find(part) != string::npos; }

// Lines that are there every time and mean nothing to anyone looking for a cause.
static bool noise(const string &l) {
    for (auto p : {"pressure-vessel-wrap", "/opt/winbox/steady.so", "winebth", "openxr", "fsync: up", "ProtonFixes[", "Xalia.", "accRole returned", "WARNING: Exception ignored", "TaskCanceledException",
                   "elf_search_auxv", "Proton: ", "reg: The operation"}) if (has(l, p)) return true;
    return strip(l).empty();
}

static Args lines_of(const string &text) {
    Args out;
    std::istringstream in(text);
    for (string l; std::getline(in, l); ) { if (!l.empty() && l.back() == '\r') l.pop_back(); out.push_back(l); }
    return out;
}

static string clean(const string &text) {
    string out, last;
    int again = 0;
    auto flush = [&] { if (again) out += "  (the same line " + std::to_string(again) + " more times)\n"; again = 0; };
    for (auto &l : lines_of(text)) {
        if (noise(l)) continue;
        if (l == last) { again++; continue; }
        flush();
        out += l + "\n";
        last = l;
    }
    flush();
    return out;
}

static string file_name(string p) { size_t i = p.find_last_of("\\/"); return i == string::npos ? p : p.substr(i + 1); }

// Causes in plain words, the first one found first.
Args problems(const string &log, const Box *b, Args *parts) {
    Args out;
    std::smatch m;
    static const std::regex missing(R"re(import_dll Library (.+?) \(which is needed by L"(.+?)"\) not found)re"), fatal(R"re(Importing dlls for L"(.+?)" failed)re"),
        where(R"re(^=>0 .* in ([^ ]+) )re"), lacking(R"re(unimplemented function ([^ ,]+))re", std::regex::icase), driver(R"re(ZwLoadDriver failed to create driver L"(?:.*\\)?([^\\"]+)")re"),
        stopped(R"re(^winbox: @\d+ ended (-?\d+) (.+)$)re");
    auto add = [&](const string &s) { if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s); };
    auto lacks = [&](const string &who, const string &part) {
        const bool now = b && parts::present(*b, part);
        add(who + " needs " + parts::title(part) + (now ? ", which is in this sandbox now. Open the program again." : ", which isn't in this sandbox yet. Winbox can add it for you: see Problems in the Winbox window."));
        if (!now && parts && std::find(parts->begin(), parts->end(), part) == parts->end()) parts->push_back(part);
    };
    std::map<string, Args> wants;
    bool crashed = false;
    for (auto &l : lines_of(log)) {
        if (l.size() > 2000 || noise(l)) continue;
        if (std::regex_search(l, m, missing)) wants[file_name(m[2])].push_back(m[1]);
        else if (std::regex_search(l, m, fatal)) {
            const string prog = file_name(m[1]);
            for (auto &dll : wants[prog]) {
                if (string part = parts::for_dll(dll); !part.empty()) { lacks(prog, part); continue; }
                bool runtime = std::regex_search(dll, std::regex("^(msvc|vcruntime|mfc|concrt|ucrt|atl)", std::regex::icase));
                add(prog + " could not start: the file " + dll + " is missing. " + (runtime ? "It belongs to Microsoft's Visual C++ Redistributable. Install that in the same sandbox, then try again."
                                                                              : "If the program came in a folder or on a disc, open it again and tick \"Also copy the files that come with it\"."));
            }
        }
        else if (string part = parts::for_address(l); !part.empty()) lacks("A program", part);
        else if (has(l, "Unhandled exception: ") || has(l, "wine: Unhandled ")) crashed = true;
        else if (crashed && std::regex_search(l, m, where)) { add("A program crashed. The error happened in " + string(m[1]) + "."); crashed = false; }
        else if (std::regex_search(l, m, lacking)) add("A program needs a part of Windows that Proton doesn't have yet (" + string(m[1]) + "). A newer Proton may help.");
        else if (std::regex_search(l, m, driver)) add("A program tried to add a Windows driver (" + string(m[1]) + "). Drivers can't work in a sandbox; the rest of the program may.");
        else if (has(l, "System.NotImplementedException") || has(l, "is not implemented.") || has(l, "Wine Mono is not installed")) add("A program needs a part of Microsoft .NET that Proton's replacement doesn't have.");
        else if (has(l, "No space left on device") || has(l, "Disk quota exceeded")) add("The disk is full.");
        else if (has(l, "No adapters found") || has(l, "Failed to create Vulkan instance") || has(l, "VK_ERROR_INITIALIZATION_FAILED")) add("Windows graphics could not start: no usable graphics card or driver was found.");
        else if (has(l, "VK_ERROR_OUT_OF_DEVICE_MEMORY")) add("The graphics card ran out of memory.");
        else if (std::regex_search(l, m, stopped) && lower(string(m[2])).ends_with(".msi")) {
            // Only the last 8 bits of Windows' code get through: 1603 arrives as 67.
            int c = atoi(string(m[1]).c_str());
            if (c == (1603 & 255)) add(string(m[2]) + ": Windows Installer stopped with a serious error (1603).");
            if (c == (1633 & 255)) add(string(m[2]) + " is made for another kind of processor (1633).");
            if (c == (1618 & 255)) add(string(m[2]) + ": another installation is still running (1618).");
        }
    }
    if (crashed) add("A program crashed.");
    return out;
}

// A sandbox may not lead us to files outside it, so links are not followed.
static string read_own(const fs::path &p, size_t most) {
    int fd = open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return "";
    string s;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode)) {
        off_t from = std::max<off_t>(0, st.st_size - off_t(most)) & ~1;
        s.resize(std::min<size_t>(most, st.st_size));
        ssize_t n = pread(fd, s.data(), s.size(), from);
        s.resize(std::max<ssize_t>(n, 0));
    }
    close(fd);
    if (std::count(s.begin(), s.end(), '\0') > long(s.size() / 4)) std::erase_if(s, [](unsigned char c) { return !c || c > 126; });      // 16 bit text
    std::erase(s, '\0');
    return s;
}

// Logs that programs in the box wrote since then, with the lines that sound like trouble.
static string own_logs(const Box &b, fs::file_time_type since, string &newest) {
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    const fs::path c = b.home / "prefix/pfx/drive_c";
    int seen = 0;
    for (auto top : {"users", "windows/temp", "ProgramData"}) {
        std::error_code e, f;
        if (!real_dir(c / top)) continue;
        for (fs::recursive_directory_iterator i(c / top, fs::directory_options::skip_permission_denied, e), end; !e && i != end && ++seen < 200000; i.increment(e)) {
            const string n = lower(i->path().filename()), x = lower(i->path().extension());
            if (i->is_symlink(f) || !i->is_regular_file(f) || !(x == ".log" || (x == ".txt" && has(n, "log")))) continue;
            if (auto t = i->last_write_time(f); !f && t >= since) found.push_back({t, i->path()});
        }
    }
    std::sort(found.rbegin(), found.rend());
    static const std::regex bad(R"re(\b(error|errors|failed|failure|fatal|exception|insufficient|denied|could not|cannot|unable to)\b|\w+Error: )re", std::regex::icase),
        fine(R"re(\b(no|0|without) (errors?|failures?)\b|errors?\s*[:=]\s*0\b|failed\s*[:=]\s*0\b)re", std::regex::icase);
    string out;
    int shown = 0;
    for (auto &[t, p] : found) {
        Args hits;
        std::set<string> kinds;         // the same but for times and numbers counts once
        for (auto &l : lines_of(read_own(p, 1 << 20))) {
            string s = l.substr(0, 400);
            if (std::regex_search(s, bad) && !std::regex_search(s, fine) && !has(s, " INFO") && !has(s, " info ") && kinds.insert(std::regex_replace(s, std::regex("[0-9a-fA-F]*[0-9][0-9a-fA-F]*"), "#")).second) hits.push_back(s);
        }
        if (hits.empty()) continue;
        if (newest.empty()) newest = "\"" + strip(hits.back()) + "\" (" + p.filename().string() + ")";
        out += p.lexically_relative(c).string() + "\n";
        for (size_t i = hits.size() > 6 ? hits.size() - 6 : 0; i < hits.size(); i++) out += "    " + strip(hits[i]) + "\n";
        if (++shown == 5) break;
    }
    return out;
}

static string when(time_t t) { char s[40]; strftime(s, sizeof s, "%Y-%m-%d %H:%M:%S", localtime(&t)); return s; }

static string replaced(string s, const string &from, const string &to) {
    if (from.size() > 2) for (size_t i = 0; (i = s.find(from, i)) != string::npos; i += to.size()) s.replace(i, from.size(), to);
    return s;
}

// Reports get shared: no names, e-mail addresses or sign-in codes.
string without_secrets(string s) {
    s = replaced(s, USER_HOME, "~");
    const char *user = getenv("USER");
    if (user && strlen(user) > 1) s = std::regex_replace(s, std::regex("\\b" + std::regex_replace(string(user), std::regex(R"([^\w])"), "\\$&") + "\\b"), "USER");
    s = std::regex_replace(s, std::regex(R"re([\w.+%-]+(@|%40)[\w-]+\.[\w.-]+)re"), "[e-mail]");
    s = std::regex_replace(s, std::regex(R"re(\beyJ[\w-]{10,}[\w.-]*)re"), "[code]");
    return std::regex_replace(s, std::regex(R"re((\b\w*(?:token|password|passwd|secret|apikey|api_key|code_verifier|signature|bearer)\w*["']?\s*[=: ]\s*["']?|[?&]code=)[\w.~+/%-]{8,})re", std::regex::icase), "$1[code]");
}

Report report(const Box &b) {
    Report r;
    string log = read_own(b.log, 8 << 20);
    static const std::regex event(R"re(^winbox: @(\d+) (started|ended (-?\d+)) (.+)$)re");
    std::smatch m;
    time_t first = 0;
    string runs, rest;
    int bad_end = 0;
    for (auto &l : lines_of(log)) {
        if (!std::regex_match(l, m, event)) { rest += l + "\n"; continue; }
        time_t t = atoll(string(m[1]).c_str());
        if (!first) first = t;
        int code = atoi(string(m[3]).c_str());
        const bool ended = m[3].matched;
        if (ended && code) bad_end = code;
        runs += when(t) + "  " + string(m[4]) + (ended ? code ? " ended with error code " + std::to_string(code) : " ended normally" : " started") + "\n";
        rest += "--- " + string(m[4]) + (ended ? " ended" : " started") + "\n";
    }
    r.causes = problems(log, &b, &r.parts);
    std::error_code e;
    if (auto s = fs::space(b.dir, e); !e && s.available < (1ULL << 30)) r.causes.insert(r.causes.begin(), "The disk is almost full. Free some space, then try again.");
    if (bad_end && b.config()["network"].text == "off") r.causes.push_back("The network is off for this sandbox. If the program needs the internet, turn it on under Settings.");
    string says;
    const string own = log.empty() ? "" : own_logs(b, first ? fs::file_time_type::clock::from_sys(std::chrono::system_clock::from_time_t(first)) : fs::last_write_time(b.log, e) - std::chrono::hours(1), says);
    if (bad_end && !says.empty()) r.causes.push_back("The program's own log says: " + says);
    r.ran = !log.empty();
    string earlier;
    for (int i = 1; i <= 3; i++) for (auto &p : problems(read_own(b.dir / ("last." + std::to_string(i) + ".log"), 8 << 20), &b))
        if (std::find(r.causes.begin(), r.causes.end(), p) == r.causes.end() && !has(earlier, p.c_str())) earlier += "- " + p + "\n";
    string &d = r.details;
    if (!runs.empty()) d += "PROGRAMS\n" + runs + "\n";
    if (!own.empty()) d += "FROM THE PROGRAMS' OWN LOGS\n" + own + "\n";
    if (!earlier.empty()) d += "EARLIER RUNS OF THIS SANDBOX\n" + earlier + "\n";
    if (string t = clean(rest); !t.empty()) d += "TECHNICAL LOG\n" + (t.size() > 200000 ? "(only the end)\n" + t.substr(t.size() - 200000) : t);
    d = without_secrets(d);
    for (auto &c : r.causes) c = without_secrets(c);
    return r;
}

string Report::text(const Box &b) const {
    string s = "Winbox report for \"" + b.name + "\"\n";
    string wine = b.config()["proton"].text, os = "?";
    for (auto &l : lines_of(read_file("/etc/os-release"))) if (starts(l, "PRETTY_NAME=")) { os = l.substr(12); std::erase(os, '"'); }
    s += "Runs with " + (wine.empty() ? ready() ? newest_proton() : "?" : wine) + " on " + os + "\n\nWHAT WENT WRONG\n";
    if (causes.empty()) s += "Winbox recognised no cause. The details below may help.\n";
    for (auto &c : causes) s += "- " + c + "\n";
    return s + "\n" + details;
}
