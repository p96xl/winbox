// Programs that need another engine than Proton. Only Adobe's so far: LinDobe is a Wine made for them (github.com/le-birnes/LinDobe).
// Everything is fetched from the projects that make it, in exactly the versions below.
#include "core.hpp"
#include <algorithm>
#include <cstring>

namespace engine {

static const string LINDOBE = "adobe-lindobe-0.9.3";
struct Piece { const char *url, *sha; };
static const Piece WINE = {"https://github.com/le-birnes/LinDobe/releases/download/v0.9.3/lindobe-0.9.3-x86_64.tar.zst", "f91593d714a32ef76145c9e6a09908fdfa7f9eacaf307a3b02bc78e1d0db467d"},
    DXVK = {"https://github.com/doitsujin/dxvk/releases/download/v3.1.1/dxvk-3.1.1.tar.gz", "40565b4a724aadc4433fa4e010b4b23916d9b1f1baeee64e17186db94f54e608"},
    VKD3D = {"https://github.com/HansKristian-Work/vkd3d-proton/releases/download/v3.0.1/vkd3d-proton-3.0.1.tar.zst", "3cf2315522af5e43605ef6d3c41dad91387040bf97199934f3f7ab76caaa2f0c"};
// Wine's browser and .NET. Proton often has the same ones; then they are copied from there.
static const struct { const char *kind, *name; Piece piece; } EXTRAS[] = {
    {"gecko", "wine-gecko-2.47.4-x86", {"https://dl.winehq.org/wine/wine-gecko/2.47.4/wine-gecko-2.47.4-x86.tar.xz", "2cfc8d5c948602e21eff8a78613e1826f2d033df9672cace87fed56e8310afb6"}},
    {"gecko", "wine-gecko-2.47.4-x86_64", {"https://dl.winehq.org/wine/wine-gecko/2.47.4/wine-gecko-2.47.4-x86_64.tar.xz", "fd88fc7e537d058d7a8abf0c1ebc90c574892a466de86706a26d254710a82814"}},
    {"mono", "wine-mono-11.3.0", {"https://dl.winehq.org/wine/wine-mono/11.3.0/wine-mono-11.3.0-x86.tar.xz", "54a1b0111c3fe4b785eae688af94d27e64995707ad648b6fee8000381b80d298"}}};

// Run once in each new sandbox. The settings LinDobe's own setup makes (scripts/setup-prefix.sh), as far as they matter for every Adobe program.
static const char *SETUP = R"(@echo off
winecfg /v win11
regsvr32 /s windows.ui.dll
set K=HKCU\Software\Wine
for %%D in (d3d9 d3d10core d3d11 dxgi d3d12 d3d12core) do reg add %K%\DllOverrides /v %%D /d native,builtin /f
rem Photoshop divides by zero on Windows 11
reg add %K%\AppDefaults\Photoshop.exe /v Version /d win10 /f
rem Start screens drawn by WebView2, and Product Manager, need Wine's own Direct3D
for %%D in (dxgi d3d11) do reg add %K%\AppDefaults\msedgewebview2.exe\DllOverrides /v %%D /d builtin /f
for %%D in (dxgi d3d11 d3d10core) do reg add %K%\AppDefaults\ProductManager.exe\DllOverrides /v %%D /d builtin /f
reg add %K%\AppDefaults\ProductManager.exe\Direct3D /v renderer /d vulkan /f
rem These start maximized and draw their own title bars; with the desktop's, panels stay undrawn
for %%A in (Photoshop Illustrator InDesign AfterFX "Adobe Premiere Pro" "Adobe Media Encoder" "Adobe Audition" Animate Bridge Lightroom) do reg add "%K%\AppDefaults\%%~A.exe\X11 Driver" /v Decorated /d N /f
reg add %K%\WineDbg /v ShowCrashDialog /t REG_DWORD /d 0 /f
rem Acrobat's own sandbox can't work inside this one
for %%V in (bProtectedMode bEnableProtectedModeAppContainer) do reg add "HKCU\Software\Adobe\Adobe Acrobat\DC\Privileged" /v %%V /t REG_DWORD /d 0 /f
rem The font of Adobe's windows; Selawik is Microsoft's free one with the same widths
reg add %K%\Fonts\Replacements /v "Segoe UI" /d Selawik /f
reg add %K%\Fonts\Replacements /v "Segoe UI Semibold" /d "Selawik Semibold" /f
reg add %K%\Fonts\Replacements /v "Segoe UI Light" /d "Selawik Light" /f
exit 0
)";

// Who signed this program? The certificate names them in plain text. Only to choose the engine; it proves nothing.
static bool signed_by_adobe(const string &path) {
    std::ifstream f(path, std::ios::binary);
    auto number = [&](std::streamoff at) { unsigned char b[4] = {}; f.seekg(at); f.read((char *)b, 4); return f ? b[0] | b[1] << 8 | b[2] << 16 | (unsigned)b[3] << 24 : 0u; };
    char mz[2] = {};
    f.read(mz, 2);
    if (mz[0] != 'M' || mz[1] != 'Z') return false;
    const std::streamoff pe = number(60);
    if (number(pe) != 0x4550) return false;
    const std::streamoff table = pe + 24 + ((number(pe + 24) & 0xffff) == 0x20b ? 112 : 96) + 4 * 8;      // the fifth entry: signatures
    const unsigned at = number(table), size = number(table + 4);
    if (!at || size < 100 || size > (4 << 20)) return false;
    string s(size, 0);
    f.seekg(at);
    f.read(s.data(), size);
    return f && (s.find("Adobe Inc.") != string::npos || s.find("Adobe Systems") != string::npos);
}

string for_program(const string &path) { return signed_by_adobe(path) ? LINDOBE : ""; }

static bool installed() { return there(RUNNERS / LINDOBE / "bin/wine") && there(RUNNERS / LINDOBE / "setup.bat"); }

static void must(const Args &cmd, const string &what) { if (finish(start(cmd))) throw Error(what); }

static void install(const Status &status) {
    fs::create_directories(RUNNERS);
    Lock one(RUNNERS / ".lock", 1800, "Another Winbox is still getting LinDobe. Please try again later.");
    if (installed()) return;
    std::error_code e;
    if (fs::space(RUNNERS).available < (6ULL << 30)) throw Error("Adobe programs need more free disk space: at least 6 GB for a start, and Adobe's apps are big.");
    const fs::path part = RUNNERS / ".part", wine = part / "opt/lindobe/runtime", fonts = wine / "share/wine/fonts";
    fs::remove_all(part);
    fs::create_directories(part);
    struct Clean { fs::path p; ~Clean() { std::error_code e; fs::remove_all(p, e); } } clean{part};
    int step = 0;
    auto get = [&](const Piece &p, const fs::path &to, const Args &only = {}) {
        if (status) status("Getting LinDobe, which runs Adobe's programs. One time only. Step " + std::to_string(++step) + "...");
        const fs::path file = part / "download";
        must({"curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https", "--retry", "3", "--connect-timeout", "20", "--speed-limit", "1000", "--speed-time", "60", "-o", file, p.url},
             "Could not download LinDobe, which Adobe's programs need. Is the internet connection up?");
        if (!starts(run({"sha256sum", file}).text, p.sha)) throw Error("A download for LinDobe came out damaged. Please try again.");
        fs::create_directories(to);
        Args unpack{"tar", "-xf", file, "-C", to, "--exclude=*.a", "--exclude=*/include"};
        must(unpack += only, "Could not unpack LinDobe. Is the disk full?");
        fs::remove(file);
    };
    get(WINE, part, {"opt/lindobe/runtime", "opt/lindobe/lib", "opt/lindobe/fonts/selawik", "opt/lindobe/LICENSE"});
    get(DXVK, part);
    get(VKD3D, part);
    for (auto &x : EXTRAS) {
        const fs::path to = wine / "share/wine" / x.kind;
        fs::create_directories(to);
        bool have = false;
        for (auto &p : fs::directory_iterator(PROTONS, e))
            if (const fs::path from = p.path() / "files/share/wine" / x.kind / x.name; real_dir(from) && !finish(start({"cp", "-a", "--reflink=auto", from, to}))) { have = true; break; }
        if (!have) get(x.piece, to);
    }
    const fs::path ours = part / "opt/lindobe/lib", dx = part / "dxvk-3.1.1", vk = part / "vkd3d-proton-3.0.1";
    for (auto [to, d, v] : {std::tuple{"x86_64-windows", "x64", "x64"}, {"i386-windows", "x32", "x86"}}) {
        const fs::path dir = wine / "dxvk" / to;
        fs::create_directories(dir);
        for (string n : {"d3d9", "d3d10core", "d3d11", "dxgi"}) fs::copy_file(dx / d / (n + ".dll"), dir / (n + ".dll"));
        for (string n : {"d3d12", "d3d12core"}) fs::copy_file(vk / v / (n + ".dll"), dir / (n + ".dll"));
    }
    // LinDobe's own builds of three of them; its d3d12 goes in front of the other.
    const fs::path dir = wine / "dxvk/x86_64-windows";
    fs::rename(dir / "d3d12.dll", dir / "d3d12_vkd3d.dll");
    fs::copy_file(ours / "d3d12.dll", dir / "d3d12.dll");
    for (auto n : {"d3d11.dll", "d3d12core.dll"}) fs::copy_file(ours / "adobewine-gpu/x64" / n, dir / n, fs::copy_options::overwrite_existing);
    for (auto &f : fs::directory_iterator(part / "opt/lindobe/fonts/selawik")) if (f.path().extension() == ".ttf") fs::copy_file(f.path(), fonts / f.path().filename());
    // Adobe's windows crash without the usual fonts; Proton has free ones under their names. Not those with serifs: Wine's browser
    // takes them for every font it doesn't have.
    for (auto &p : fs::directory_iterator(PROTONS, e))
        for (auto &f : fs::directory_iterator(p.path() / "files/share/fonts", e))
            if (const string n = f.path().filename(); n != "times.ttf" && n != "georgia.ttf" && (f.path().extension() == ".ttf" || f.path().extension() == ".ttc")) fs::copy_file(f.path(), fonts / f.path().filename(), fs::copy_options::skip_existing, e);
    fs::copy_file(part / "opt/lindobe/LICENSE", wine / "LICENSE");
    string bat;
    for (const char *c = SETUP; *c; c++) bat += *c == '\n' ? "\r\n" : string(1, *c);
    write_file(wine / "setup.bat", bat);
    fs::remove_all(RUNNERS / LINDOBE);
    fs::rename(wine, RUNNERS / LINDOBE);
}

// The settings a new sandbox for this program needs, after getting what they ask for. Empty for nearly every program.
Json settings_for(const string &path, const Status &status) {
    if (for_program(path).empty()) return Map{};
    if (!installed()) install(status);
    return Map{{"proton", LINDOBE}, {"env", Map{{"WINE_HEAP_QUARANTINE", "Creative Cloud.exe;Creative Cloud Helper.exe;Creative Cloud UI Helper.exe;Adobe Desktop Service.exe;node.exe;CCXProcess.exe;CoreSync.exe;"
                                                                         "CRLogTransport.exe;HDHelper.exe;AdobeIPCBroker.exe;AdobeUpdateService.exe"}}}};
}
}
