// Menu entries for programs installed in a box. Everything read here was written by sandboxed programs, so names are
// cleaned, links that lead out of the box are refused, and icons are decoded in a locked-down sandbox.
#include "core.hpp"
#include <algorithm>
#include <regex>
#include <set>

static const fs::path APPS = env_or("WINBOX_MENU", env_or("HOME", "/") + "/.local/share/applications");

static std::optional<fs::path> inside_box(const Box &box, const fs::path &p) {
    std::error_code e, e2;
    fs::path real = fs::canonical(p, e), home = fs::canonical(box.home, e2);
    if (e || e2) return {};
    auto r = real.lexically_relative(home);
    if (r.empty() || *r.begin() == "..") return {};
    return real;
}

std::optional<fs::path> menu::host_path(const Box &box, const string &win) {
    if (starts(win, H + "/")) return inside_box(box, box.home / win.substr(H.size() + 1));
    if (lower(win.substr(0, 3)) != "c:\\") return {};
    fs::path p = box.home / "prefix/pfx/drive_c";
    for (auto &part : split(win.substr(3), '\\')) {     // Windows paths ignore case
        if (part.empty() || part == "." || part == "..") return {};
        fs::path q = p / part;
        if (!there(q)) {
            q.clear();
            std::error_code e;
            for (auto &d : fs::directory_iterator(p, e)) if (lower(d.path().filename()) == lower(part)) { q = d.path(); break; }
            if (q.empty()) return {};
        }
        p = q;
    }
    return inside_box(box, p);
}

static void put(string &out, unsigned c) { if (c < 128) out += char(c); else if (c < 0x800) { out += 0xc0 | c >> 6; out += 0x80 | (c & 63); } else { out += 0xe0 | c >> 12; out += 0x80 | (c >> 6 & 63); out += 0x80 | (c & 63); } }

// Programs and icons a shortcut mentions, icons first. Shortcuts hold paths in 8 and 16 bit text.
static Args link_targets(const fs::path &lnk) {
    if (fs::file_size(lnk) > 1 << 20) return {};
    string raw = read_file(lnk), texts[3];
    for (unsigned char c : raw) put(texts[0], c);
    for (int odd : {0, 1}) for (size_t i = odd; i + 1 < raw.size(); i += 2) put(texts[1 + odd], (unsigned char)raw[i] | (unsigned char)raw[i + 1] << 8);
    Args icons, programs;
    for (auto &t : texts)
        for (size_t i = 0; (i = t.find(":\\", i)) != string::npos; i++) {
            if (!i || !isalpha((unsigned char)t[i - 1])) continue;
            size_t end = i + 2;
            for (; end < t.size() && end < i + 260 && (unsigned char)t[end] >= 32 && !strchr("\"<>|*?:", t[end]); end++) {
                string e = lower(t.substr(end, 4));
                if (end > i + 2 && (e == ".exe" || e == ".ico")) {
                    Args &to = e == ".ico" ? icons : programs;
                    if (string f = t.substr(i - 1, end + 5 - i); std::find(to.begin(), to.end(), f) == to.end()) to.push_back(f);
                    break;
                }
            }
        }
    return icons += programs;
}

static string make_icon(const Box &box, const string &key, const Args &candidates) {
    fs::path out = box.dir / "icons" / (key + ".png");
    if (there(out)) return out;
    for (auto &win : candidates) {
        auto src = menu::host_path(box, win);
        if (!src || !fs::is_regular_file(*src)) continue;
        Args cmd = base_sandbox();
        cmd += {"--unshare-net", "--unshare-ipc", "--ro-bind", *src, "/in", "--ro-bind", ROOT / "build/icon", "/icon", "/icon", "/in"};
        try {
            Result r = run(cmd, "", 20);
            if (r.code || !starts(r.text, "\x89PNG")) continue;
            fs::create_directories(out.parent_path());
            write_file(out, r.text);
            return out;
        } catch (const Error &) {}
    }
    return "application-x-executable";
}

static string clean(const string &name) {
    string out;
    int n = 0;
    for (unsigned char c : name) {
        if ((c & 0xc0) != 0x80 && ++n > 60) break;
        out += c >= 128 || isalnum(c) || (c && strchr("_ .,+&()'!#-", c)) ? char(c) : ' ';
    }
    out = strip(out);
    return out.empty() ? "Windows program" : out;
}

static fs::path entry(const Box &box, const string &key) { return APPS / ("winbox-" + box.name + "-" + key + ".desktop"); }

static void write_entry(const Box &box, const string &key, const Json &app, bool twin) {
    string text = "[Desktop Entry]\nType=Application\nName=" + app["name"].text + (twin ? " (" + box.name + ")" : "") + "\nComment=Runs in the '" + box.name + "' sandbox\nExec=\"" + (ROOT / "winbox").string()
                  + "\" start " + box.name + " " + key + "\nIcon=" + app["icon"].text + "\nCategories=X-Winbox;Utility;\n";
    fs::create_directories(APPS);
    if (read_file(entry(box, key)) != text) write_file(entry(box, key), text);
}

static Lock lock(const Box &box) { return Lock(box.dir / "apps.lock", 60, "The sandbox's program list is in use."); }

// Writes every sandbox's menu entries. A program that several sandboxes have gets the sandbox's name behind its own.
void menu::write_entries() {
    std::map<string, int> count;
    auto boxes = all_boxes();
    for (auto &b : boxes) try { for (auto &[k, a] : b.apps().map) count[a["name"].text]++; } catch (const std::exception &) {}
    for (auto &b : boxes) try {
        Lock hold = lock(b);
        for (auto &[k, a] : b.apps().map) write_entry(b, k, a, count[a["name"].text] > 1);
    } catch (const std::exception &) {}         // deleted meanwhile, or damaged: no reason to fail the sandbox that asked
}

static string key_for(const string &path) { return digest("sha1sum", path).substr(0, 10); }

// Menu entry for a program that runs without installing. "fresh" until its first run ends: if shortcuts
// appear meanwhile, it was really an installer and is dropped.
void menu::add_portable(const Box &box, const string &name, const string &path) {
    {
        Lock hold = lock(box);
        Json apps = box.apps();
        string key = key_for(path);
        apps.set(key, Map{{"name", clean(name)}, {"target", path}, {"icon", make_icon(box, key, {path})}, {"fresh", true}});
        write_json(box.dir / "apps.json", apps);
    }
    write_entries();
}

static void shortcuts(const fs::path &dir, vector<fs::path> &out) {
    vector<fs::path> dirs, files;
    std::error_code e;
    for (auto &d : fs::directory_iterator(dir, e)) if (!d.is_symlink(e)) (d.is_directory(e) ? dirs : files).push_back(d.path());
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());
    for (auto &f : files) if (lower(f.extension()) == ".lnk") out.push_back(f);
    for (auto &d : dirs) shortcuts(d, out);
}

void menu::sync(const Box &box, bool final) {
    static const std::regex skip("uninstall|readme|release notes|website|\\bhelp\\b|license", std::regex::icase);
    {
        Lock hold = lock(box);
        Json old = box.apps(), apps = Map{};
        std::set<string> names;
        Args places{"ProgramData/Microsoft/Windows/Start Menu", "users/Public/Desktop"};
        for (string u : {"steamuser", "winbox"})        // the Windows user name under Proton / plain Wine
            places += {"users/" + u + "/AppData/Roaming/Microsoft/Windows/Start Menu", "users/" + u + "/Desktop"};
        bool installed = false;
        for (auto &place : places) {
            auto top = inside_box(box, box.home / "prefix/pfx/drive_c" / place);
            vector<fs::path> found;
            if (top) shortcuts(*top, found);
            for (auto &lnk : found) {
                string name = clean(lnk.stem());
                if (std::regex_search(name, skip) || apps.map.size() >= 60 || !names.insert(name).second) continue;
                string win = "C:\\" + (place / lnk.lexically_relative(*top)).string();
                std::replace(win.begin(), win.end(), '/', '\\');
                string key = key_for(win);
                if (!old[key]) installed = true;
                apps.set(key, old[key] ? old[key] : Map{{"name", name}, {"target", win}, {"icon", make_icon(box, key, link_targets(lnk))}});
            }
        }
        for (auto [k, a] : old.map)         // portable programs stay as long as their copy does
            if (a["target"].text[0] == '/' && host_path(box, a["target"].text) && !(installed && a["fresh"])) { if (final) a.drop("fresh"); apps.set(k, a); }
        if (apps.dump() != old.dump()) write_json(box.dir / "apps.json", apps);
        for (auto &[k, a] : old.map) if (!apps[k]) fs::remove(entry(box, k));
    }
    write_entries();
}

void menu::remove(const Box &box) { for (auto &[k, a] : box.apps().map) fs::remove(entry(box, k)); }
