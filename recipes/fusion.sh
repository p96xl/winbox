#!/usr/bin/env bash
# Installs Autodesk Fusion in its own sandbox, on Wine Staging 12 (plain Wine 12 also runs it, but loses the text in web panels).
# Settings follow https://github.com/gennro/F360-linux (MIT) and WeissLabNYU/Fusion360_on_linux.
# usage: fusion.sh [BOX]      WINBOX_DL=folder reuses downloaded installers
set -euo pipefail
box=${1:-fusion}; here=$(dirname "$(readlink -f "$0")"); wb="$here/../winbox"
dl=${WINBOX_DL:-$HOME/.cache/winbox-fusion}; share=$HOME/WinApps/$box; wine=${WINBOX_WINE:-wine-12.0-rc2-staging}
say() { printf '\n== %s  %s\n' "$(date +%T)" "$*"; }
get() { [ -s "$dl/$1" ] || { curl -fL --retry 3 -o "$dl/$1.part" "$2"; mv "$dl/$1.part" "$dl/$1"; }; }
x() { "$wb" exec "$box" "$@"; }
mkdir -p "$dl" "$share/setup"

say "Downloads"
get WebView2Setup.exe "https://go.microsoft.com/fwlink/?linkid=2124701"
get FusionAdminInstall.exe "https://dl.appstreaming.autodesk.com/production/installers/Fusion%20Admin%20Install.exe"
get vc_redist.x64.exe https://aka.ms/vs/17/release/vc_redist.x64.exe
get vc_redist.x86.exe https://aka.ms/vs/17/release/vc_redist.x86.exe
for f in WebView2Setup FusionAdminInstall vc_redist.x64 vc_redist.x86; do ln -f "$dl/$f.exe" "$share/setup/" 2>/dev/null || cp "$dl/$f.exe" "$share/setup/"; done

say "Sandbox"
"$wb" new "$box"
"$wb" config "$box" proton="$wine" links=adskidmgr env.QTWEBENGINE_DISABLE_SANDBOX=1 \
  env.QTWEBENGINE_CHROMIUM_FLAGS=--no-sandbox env.QT_QUICK_BACKEND=software >/dev/null
o='HKCU\Software\Wine\DllOverrides'
x reg add "$o" /v AdCefWebBrowser.exe /d builtin /f
x reg add "$o" /v msvcp140 /d native,builtin /f
x reg add "$o" /v mfc140u /d native /f
x reg add "$o" /v bcp47langs /d "" /f

say "Visual C++ runtimes"
x 'W:\setup\vc_redist.x64.exe' /install /quiet /norestart || echo "exit $?"
x 'W:\setup\vc_redist.x86.exe' /install /quiet /norestart || echo "exit $?"
say "WebView2"
timeout 240 "$wb" exec "$box" 'W:\setup\WebView2Setup.exe' /silent /install || echo "exit $?"
"$wb" stop "$box"      # its updater lingers

say "Fusion (takes a while)"
timeout 1500 "$wb" exec "$box" 'W:\setup\FusionAdminInstall.exe' --quiet || echo "exit $?"
"$wb" stop "$box"
find "$HOME/.local/share/winbox/boxes/$box/home/prefix/pfx/drive_c" -name Fusion360.exe -printf '%s %P\n'
say "Sign-in link and graphics settings"
c="$HOME/.local/share/winbox/boxes/$box/home/prefix/pfx/drive_c"
idm=$(find "$c/Program Files/Autodesk" -name AdskIdentityManager.exe | head -1)
win="C:\\$(printf %s "${idm#"$c"/}" | tr / '\\')"
k='HKLM\Software\Classes\adskidmgr'
x reg add "$k" /ve /d "URL:adskidmgr" /f
x reg add "$k" /v "URL Protocol" /d "" /f
x reg add "$k\\shell\\open\\command" /ve /d "\"$win\" \"%1\"" /f
# Fusion's OpenGL renderer; its Direct3D one shows an empty 3D view under Wine.
options="$c/users/winbox/AppData/Roaming/Autodesk/Neutron Platform/Options/NMachineSpecificOptions.xml"
tag='<driverOptionId ToolTip="The driver used to display the graphics" UserName="Graphics driver" Value="VirtualDeviceGLCore"/>'
mkdir -p "$(dirname "$options")"
if [ -f "$options" ]; then iconv -f UTF-16 -t UTF-8 "$options"; else cat <<'XML'
<?xml version="1.0" encoding="UTF-16" standalone="no" ?>
<OptionGroups>
  <BootstrapOptionsGroup SchemaVersion="2" ToolTip="Special preferences that require the application to be restarted after a change." UserName="Bootstrap">
  </BootstrapOptionsGroup>
</OptionGroups>
XML
fi > "$options.new"
if grep -q '<driverOptionId' "$options.new"; then sed -i "s|<driverOptionId[^>]*/>|$tag|g" "$options.new"
else sed -i "s|</BootstrapOptionsGroup>|  $tag\n  </BootstrapOptionsGroup>|" "$options.new"; fi
{ printf '\377\376'; iconv -f UTF-8 -t UTF-16LE "$options.new"; } > "$options"
rm "$options.new"
"$wb" stop "$box"
rm -r "$share/setup"
say "Finished"
