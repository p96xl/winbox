// The winbox command.
#include "core.hpp"
#include <algorithm>
#include <iostream>

static const char *USAGE = R"(Run Windows programs in sandboxes.

  winbox                          open the Winbox window
  winbox open FILE                show the window that asks which sandbox to use
  winbox list                     list sandboxes and their programs
  winbox new BOX [--network internet|off|full] [--files shared|folders|home]
  winbox run [--with-folder] BOX FILE [ARGUMENTS]     run a program file in a sandbox and wait for it
  winbox exec [--no-wait] BOX COMMAND [ARGUMENTS]     run something already inside, such as regedit, winecfg or C:\...
  winbox config BOX [NAME=VALUE]  show or change settings: network=off files=folders sound=no env.NAME=value
  winbox log BOX                  why did a program fail? A report to read or share
  winbox add BOX PART             add a part of Microsoft's that a program needs: vc2022, dotnet8...
  winbox stop BOX                 force-close everything in a sandbox
  winbox snapshot BOX             save a copy to go back to
  winbox undo BOX                 go back to the last snapshot
  winbox delete BOX               delete a sandbox (its shared folder is kept if it has files)
  winbox setup                    download or update Proton
)";

struct Usage {};

static int window(Args args) {      // the windows are a program of their own, so sandboxes don't carry GTK along
    args.insert(args.begin(), ROOT / "build/winbox-gui");
    vector<char *> argv;
    for (auto &a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    execv(argv[0], argv.data());
    throw Error("The Winbox window is not installed. Run install.sh again.");
}

static string take(Args &a) { if (a.empty()) throw Usage(); string s = a[0]; a.erase(a.begin()); return s; }
static bool flag(Args &a, const string &name) { if (a.empty() || a[0] != name) return false; a.erase(a.begin()); return true; }

static int config(const Box &b, const Args &settings) {
    Json change = Map{}, env = b.config()["env"];
    for (auto &kv : settings) {
        size_t eq = kv.find('=');
        if (eq == string::npos) throw Error("Settings look like name=value");
        string k = kv.substr(0, eq), v = kv.substr(eq + 1);
        if (starts(k, "env.")) { if (v.empty()) env.drop(k.substr(4)); else env.set(k.substr(4), v); }
        else if (k == "sound" || k == "linger") { string x = lower(v); change.set(k, x == "yes" || x == "on" || x == "true" || x == "1"); }
        else if (k == "browser") { if (v != "ask" && v != "off") throw Error("browser must be ask or off"); change.set(k, v); }
        else if (k == "browser_sites" || k == "links") { Args l = split(lower(v), ','); std::erase(l, ""); change.set(k, l); }
        else if (k == "network" || k == "files" || k == "proton") change.set(k, v);
        else throw Error("Unknown setting: " + k);
    }
    if (change["links"]) {
        Args l;
        for (auto &x : change["links"].list) { browser::check_scheme(x.text); l.push_back(x.text); }
        browser::register_links(l);
    }
    if (!settings.empty()) {
        change.set("env", env);
        b.configure(change);
        if (b.running()) std::cout << "Takes effect the next time the sandbox starts.\n";
    }
    std::cout << b.config().dump(0) << "\n";
    return 0;
}

static int go(Args a) {
    if (a.empty()) return window({"manager"});
    string cmd = take(a);
    if (cmd == "manager") return window({"manager"});
    if (cmd == "open") return window({"open", take(a)});
    if (cmd == "setup") return setup();
    if (cmd == "link") return browser::deliver(take(a));
    if (cmd == "help" || cmd == "-h" || cmd == "--help") { std::cout << USAGE; return 0; }
    if (cmd == "list") {
        for (auto &b : all_boxes()) {
            std::cout << b.name << "  [" << b.config()["network"].text << "]" << (b.running() ? "  running" : "") << "\n";
            for (auto &[k, app] : b.apps().map) std::cout << "    " << app["name"].text << "\n";
        }
        return 0;
    }
    if (cmd == "_watch") { int pid = atoi(take(a).c_str()); string report = take(a); return watch(pid, report, take(a)); }
    if (cmd == "_count") { std::cout << count_windows(atoi(take(a).c_str())) << "\n"; return 0; }
    if (cmd == "_check-url") { string h = browser::check_url(take(a)); std::cout << h; return h.empty(); }
    if (cmd == "_check-scheme") { browser::check_scheme(take(a)); return 0; }
    static const char *known[] = {"new", "run", "exec", "log", "add", "start", "config", "stop", "snapshot", "undo", "delete", "_supervise", "_command"};
    if (std::none_of(std::begin(known), std::end(known), [&](auto k) { return cmd == k; })) throw Usage();
    bool folder = cmd == "run" && flag(a, "--with-folder"), quick = cmd == "exec" && flag(a, "--no-wait");
    Box b(take(a));
    if (cmd == "new") {
        Json c = Map{};
        while (!a.empty()) {
            if (flag(a, "--network")) c.set("network", take(a));
            else if (flag(a, "--files")) c.set("files", take(a));
            else throw Usage();
        }
        b.create(c);
        std::cout << "Made " << b.name << "\n";
        return 0;
    }
    b.need();
    if (cmd == "_supervise") return b.supervise();
    if (cmd == "_command") { for (auto &x : command(b, take(a))) std::cout << x << '\0'; return 0; }
    if (cmd == "log") { std::cout << report(b).text(b); return 0; }
    if (cmd == "add") { string part = take(a); parts::add(b, part); std::cout << parts::title(part) << " is in " << b.name << "\n"; return 0; }
    if (cmd == "run") {
        const string what = take(a);
        if (!b.used()) b.configure(engine::settings_for(what, [](const string &s) { std::cerr << s << std::endl; }));
        string f = b.add_program(what, folder); return b.launch(f, a, true); }
    if (cmd == "exec") {
        if (a.empty()) throw Error("Say what to run, for example: winbox exec " + b.name + " regedit");
        string what = take(a);
        return b.launch(what, a, !quick);
    }
    if (cmd == "start") {
        Json app = b.apps()[take(a)];
        if (!app) throw Error("That program is no longer in the sandbox.");
        return b.launch(app["target"].text);
    }
    if (cmd == "config") return config(b, a);
    if (cmd == "stop") b.stop();
    if (cmd == "snapshot") std::cout << "Saved " << b.snapshot().filename().string() << "\n";
    if (cmd == "undo") std::cout << "Went back to " << b.undo().filename().string() << "\n";
    if (cmd == "delete") { b.remove(); std::cout << "Deleted " << b.name << "\n"; }
    return 0;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    Args args(argv + 1, argv + argc);
    try {
        return go(args);
    } catch (const Usage &) {
        std::cerr << USAGE;
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "winbox: " << e.what() << std::endl;
        if (!args.empty() && (args[0] == "start" || args[0] == "link")) try { window({"error", e.what()}); } catch (const std::exception &) {}
        return 1;
    }
}
