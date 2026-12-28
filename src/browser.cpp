// Lets a box use the normal browser, for sign-in.
// Out: a program asks to open a web page. Only https, only with the user's OK, never from a box without network (an address can carry data out).
// In:  the page answers with a link such as name:/login?code=..., which the desktop gives to `winbox link`. It goes to the box set up
//      for that kind of link that opened a page last.
#include "core.hpp"
#include <algorithm>
#include <iostream>
#include <regex>
#include <set>

static bool legal(const string &s) {
    return !s.empty() && s.size() <= 8000 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c < 128 && (isalnum(c) || (c && strchr("-._~:/?#[]@!$&'()*+,;=%", c))); });
}

string browser::check_url(const string &url) {
    if (!legal(url) || lower(url.substr(0, 8)) != "https://") return "";
    string host = lower(url.substr(8, url.find_first_of("/?#", 8) - 8));       // with @ or [ in it, it does not match below
    if (size_t c = host.find(':'); c != string::npos) {
        string port = host.substr(c + 1);
        if (port.size() > 5 || port.find_first_not_of("0123456789") != string::npos || atoi(port.c_str()) > 65535) return "";
        host.resize(c);
    }
    size_t dot = host.rfind('.');
    if (dot == string::npos || !dot || host.size() > 253 || host.size() - dot < 3 || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz", dot + 1) != string::npos
        || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != string::npos) return "";
    return host;
}

static string ask(const Box &box, const string &host) {
    Result r = run({"zenity", "--question", "--no-markup", "--title=Winbox", "--width=380", "--ok-label=Open", "--cancel-label=Don't open", "--extra-button=Always for this site",
                    "--text=A program in the '" + box.name + "' sandbox wants to open your browser at:\n\n" + host}, "", 300);
    return !strip(r.text).empty() ? "always" : r.code == 0 ? "yes" : "no";
}

static void handle(const Box &box, const string &url) {
    Json c = box.config();
    string host = browser::check_url(url);
    if (host.empty() || c["browser"].text == "off" || c["network"].text == "off") {
        std::cout << "winbox: refused to open " << Json(url.substr(0, 80)).dump() << std::endl;
        return;
    }
    Json sites = c["browser_sites"];
    if (std::none_of(sites.list.begin(), sites.list.end(), [&](auto &s) { return s.text == host; })) {
        string answer = ask(box, host);
        if (answer == "no") return;
        if (answer == "always") { sites = box.config()["browser_sites"]; sites.list.push_back(host); box.configure(Map{{"browser_sites", sites}}); }
    }
    write_file(box.dir / "opened", std::to_string(now()));
    Start o;
    o.own_session = true;
    std::thread([pid = start({env_or("WINBOX_OPENER", "xdg-open"), url}, o)] { finish(pid); }).detach();
}

void browser::listen(const Box &box) {
    fs::remove(box.run / "host.sock");
    int s = unix_socket((box.run / "host.sock").string(), false);
    std::thread([s, box] {
        for (;;) {      // one at a time, so a program cannot bury the screen in questions
            int c = accept4(s, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) continue;
            Line conn(c, 2);
            try { handle(box, Json::parse(conn.hear(9000))["open"].text); }
            catch (const std::exception &e) { std::cout << "winbox: browser request failed: " << e.what() << std::endl; }
        }
    }).detach();
}

void browser::check_scheme(const string &s) {
    static const std::set<string> reserved{"http", "https", "file", "ftp", "mailto", "javascript", "data", "about", "tel", "sms", "ssh", "smb"};
    if (!std::regex_match(s, std::regex("[a-z][a-z0-9+.-]{2,30}")) || reserved.count(s)) throw Error("'" + s + "' links can't be sent to a sandbox.");
}

// Make the desktop hand these links to winbox.
void browser::register_links(const Args &schemes) {
    std::set<string> known(schemes.begin(), schemes.end());
    for (auto &b : all_boxes()) for (auto &s : b.config()["links"].list) known.insert(s.text);
    fs::path apps = env_or("HOME", "/") + "/.local/share/applications";
    fs::create_directories(apps);
    string mime;
    for (auto &s : known) mime += "x-scheme-handler/" + s + ";";
    write_file(apps / "winbox-link.desktop", "[Desktop Entry]\nType=Application\nName=Winbox sign-in\nNoDisplay=true\nExec=\"" + (ROOT / "winbox").string() + "\" link %u\nMimeType=" + mime + "\n");
    run({"update-desktop-database", apps});
    for (auto &s : schemes) if (run({"xdg-mime", "default", "winbox-link.desktop", "x-scheme-handler/" + s}).code) throw Error("Could not register '" + s + "' links.");
}

void browser::forget_links(const Json &links) {
    std::set<string> gone;
    for (auto &l : links.list) gone.insert("x-scheme-handler/" + l.text);
    for (auto &b : all_boxes()) for (auto &l : b.config()["links"].list) gone.erase("x-scheme-handler/" + l.text);
    if (gone.empty()) return;
    register_links({});
    fs::path list = env_or("XDG_CONFIG_HOME", env_or("HOME", "/") + "/.config") + "/mimeapps.list";
    if (!there(list)) return;
    string old = read_file(list), text;
    for (auto &line : split(old, '\n')) {
        size_t eq = line.find('=');
        if (eq == string::npos || !gone.count(line.substr(0, eq)) || !starts(line.substr(eq), "=winbox-link.desktop")) text += line + "\n";
    }
    if (text == old) return;
    list = fs::weakly_canonical(list);      // may be a link into someone's settings collection
    write_file(list.string() + ".winbox", text);
    fs::rename(list.string() + ".winbox", list);
}

// Programs that sign in through the browser tell Windows which links are theirs, by a "URL Protocol" value under Software\\Classes\\name.
void browser::sync_links(const Box &box) {
    static std::map<string, fs::file_time_type> seen;
    Json c = box.config(), links = c["links"];
    if (c["browser"].text == "off" || c["network"].text == "off") return;
    std::set<string> found;
    for (string name : {"system.reg", "user.reg"}) {
        fs::path file = box.home / "prefix/pfx" / name;
        std::error_code e;
        auto when = fs::last_write_time(file, e);
        if (e || fs::is_symlink(file) || seen[name] == when) continue;
        seen[name] = when;
        std::ifstream in(file);
        static const string at = "[Software\\\\Classes\\\\";
        string key;
        for (string line; std::getline(in, line); )
            if (line[0] == '[') { size_t end = line.find(']'); key = starts(line, at) && end != string::npos ? lower(line.substr(at.size(), end - at.size())) : ""; }
            else if (!key.empty() && starts(line, "\"URL Protocol\"")) found.insert(key);
    }
    Args fresh;
    for (auto &s : found) {
        if (std::any_of(links.list.begin(), links.list.end(), [&](auto &l) { return l.text == s; }) || links.list.size() + fresh.size() >= 20) continue;
        try { check_scheme(s); } catch (const Error &) { continue; }
        // Never take links away from a program of the desktop itself.
        string now = strip(run({"xdg-mime", "query", "default", "x-scheme-handler/" + s}).text);
        if (now.empty() || now == "winbox-link.desktop") fresh.push_back(s);
    }
    if (fresh.empty()) return;
    register_links(fresh);
    for (auto &s : fresh) { links.list.push_back(s); std::cout << "winbox: " << s << ": links now come to this sandbox" << std::endl; }
    box.configure(Map{{"links", links}});
}

int browser::deliver(const string &url) {
    if (!legal(url)) throw Error("That link has characters that don't belong in a link.");
    string scheme = lower(url.substr(0, url.find(':')));
    check_scheme(scheme);
    std::optional<Box> best;
    std::pair<bool, double> rank{};
    for (auto &b : all_boxes()) {
        auto links = b.config()["links"].list;
        if (std::none_of(links.begin(), links.end(), [&](auto &l) { return l.text == scheme; })) continue;
        std::pair r{b.running(), atof(read_file(b.dir / "opened").c_str())};
        if (!best || r > rank) best.emplace(b), rank = r;
    }
    if (!best) throw Error("No sandbox is set up for '" + scheme + "' links.");
    return best->request(Map{{"link", url}});
}
