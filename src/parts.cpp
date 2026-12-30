// Microsoft's own parts that many programs expect to find: Visual C++ and .NET. Fetched from Microsoft when asked for.
#include "core.hpp"
#include <algorithm>
#include <regex>

namespace parts {

struct Known { const char *year, *dll; Args urls; };
static const string OLD = "https://download.microsoft.com/download/1/6/";
static const Known VC[] = {
    {"2022", "140", {"https://aka.ms/vs/17/release/vc_redist.x64.exe", "https://aka.ms/vs/17/release/vc_redist.x86.exe"}},
    {"2013", "120", {"https://aka.ms/highdpimfc2013x64enu", "https://aka.ms/highdpimfc2013x86enu"}},
    {"2012", "110", {OLD + "B/16B06F60-3B20-4FF2-B699-5E9B7962F9AE/VSU_4/vcredist_x64.exe", OLD + "B/16B06F60-3B20-4FF2-B699-5E9B7962F9AE/VSU_4/vcredist_x86.exe"}},
    {"2010", "100", {OLD + "5/165255E7-1014-4D0A-B094-B6A430A6BFFC/vcredist_x64.exe", OLD + "5/165255E7-1014-4D0A-B094-B6A430A6BFFC/vcredist_x86.exe"}}};

// Names: vc2022, dotnet8, dotnet8-x86, aspnet8
struct Which { const Known *vc = nullptr; string kind, version, arch; };

static Which look_up(const string &part) {
    Which w;
    std::smatch m;
    for (auto &k : VC) if (part == string("vc") + k.year) { w.vc = &k; return w; }
    static const std::regex net("(dotnet|aspnet)([1-9][0-9]?)(-x86)?");
    if (!std::regex_match(part, m, net)) throw Error("Unknown part: " + part + ". Winbox can add vc2022, vc2013, vc2012, vc2010, and .NET as dotnet8, dotnet10 and so on.");
    w.kind = m[1]; w.version = m[2]; w.arch = m[3].matched ? "x86" : "x64";
    return w;
}

string title(const string &part) {
    const Which w = look_up(part);
    if (w.vc) return string("Microsoft Visual C++ ") + (w.vc == VC ? "2015-2022" : w.vc->year);
    return string(w.kind == "aspnet" ? "Microsoft ASP.NET Core " : "Microsoft .NET ") + w.version + (w.arch == "x86" ? " (32-bit)" : "");
}

string for_dll(const string &dll) {
    std::smatch m;
    const string l = lower(dll);
    static const std::regex name("(?:msvc[pr]|mfc|mfcm|vcomp|vcamp|vccorlib|vcruntime|concrt|atl)(100|110|120|140)[^0-9].*");
    if (std::regex_match(l, m, name)) for (auto &k : VC) if (m[1] == k.dll) return string("vc") + k.year;
    return "";
}

// The address a .NET program shows when it doesn't find its .NET. Written by the program, so take nothing over unchecked.
string for_address(const string &line) {
    std::smatch m;
    static const std::regex version("[?&](?:framework|apphost)_version=([1-9][0-9]?)\\."), arch("[?&]arch=(x64|x86)(?![a-z0-9])");
    if (line.find("aka.ms/dotnet-core-applaunch?") == string::npos || !std::regex_search(line, m, version)) return "";
    const string v = m[1];
    if (!std::regex_search(line, m, arch)) return "";
    return (line.find("framework=Microsoft.AspNetCore.App") != string::npos ? "aspnet" : "dotnet") + v + (m[1] == "x86" ? "-x86" : "");
}

bool present(const Box &b, const string &part) {
    const Which w = look_up(part);
    std::error_code e;
    auto at = [&](const string &win) { return menu::host_path(b, win); };
    if (w.vc) {
        for (auto dir : {"system32", "syswow64"}) if (auto p = at(string("C:\\windows\\") + dir + "\\mfc" + w.vc->dll + ".dll"); !p || !fs::exists(*p, e)) return false;
        return true;
    }
    auto dir = at(string(w.arch == "x86" ? "C:\\Program Files (x86)" : "C:\\Program Files") + "\\dotnet\\shared\\" + (w.kind == "aspnet" ? "Microsoft.AspNetCore.App" : "Microsoft.WindowsDesktop.App"));
    if (dir) for (auto &q : fs::directory_iterator(*dir, e)) if (starts(q.path().filename(), w.version + ".")) return true;
    return false;
}

static bool from_microsoft(const string &url) {
    static const std::regex host("https://(?:[a-z0-9-]+\\.)*(?:microsoft\\.com|visualstudio\\.com)/.*");
    return std::regex_match(url, host);
}

void add(const Box &b, const string &part) {
    const Which w = look_up(part);
    const string what = title(part);
    if (present(b, part)) return;
    Args urls;
    if (w.vc) urls = w.vc->urls;
    else urls = {"https://aka.ms/dotnet/" + w.version + ".0/" + (w.kind == "aspnet" ? "aspnetcore" : "windowsdesktop") + "-runtime-win-" + w.arch + ".exe"};
    string dir = fs::temp_directory_path() / "winbox-XXXXXX";
    if (!mkdtemp(dir.data())) throw Error("Could not make a folder for the download.");
    struct Clean { string d; ~Clean() { std::error_code e; fs::remove_all(d, e); } } clean{dir};
    Args files;
    for (auto &url : urls) {
        // "Install" in the name makes it an installer for add_program: not kept, and not in the app menu.
        files.push_back(dir + "/Install " + part + (files.empty() ? "" : " 32-bit") + ".exe");
        Result r = run({"curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https", "--retry", "3", "--connect-timeout", "20", "--speed-limit", "1000", "--speed-time", "60", "-o", files.back(), "-w", "%{url_effective}", url});
        if (r.code) throw Error("Could not download " + what + ". Is the internet connection up?");
        // For versions it doesn't have, Microsoft's short address leads to a search page.
        char mz[2] = {};
        std::ifstream(files.back(), std::ios::binary).read(mz, 2);
        if (!from_microsoft(strip(r.text)) || mz[0] != 'M' || mz[1] != 'Z') throw Error("Microsoft does not offer " + what + " for download any more.");
    }
    for (auto &f : files) {
        // By its Windows path (X: is the sandbox's home). Otherwise Proton waits until everything in the sandbox has closed,
        // also the error message that says this part is missing.
        string win = "X:" + b.add_program(f).substr(H.size());
        std::replace(win.begin(), win.end(), '/', '\\');
        const int code = b.launch(win, w.vc && w.vc->dll == string("100") ? Args{"/q", "/norestart"} : Args{"/install", "/quiet", "/norestart"}, true);
        // Only the last 8 bits get through. 3010: fine after a restart of Windows; 1638: a newer one is there already.
        if (code && code != (3010 & 255) && code != (1638 & 255)) throw Error(what + " could not be added (error " + std::to_string(code) + "). Problems may show why.");
    }
    if (!present(b, part)) throw Error(what + " could not be added: its setup ended without an error, but its files are not there.");
}
}
