#!/bin/sh
# Sets Winbox up for this user: needed packages, app menu entry, and opening .exe files by double-click.
# Asks for sudo only if a package is missing or Ubuntu's sandbox restriction needs an exception.
set -eu
here=$(dirname "$(readlink -f "$0")"); apps=~/.local/share/applications; data=~/.local/share/winbox
types="application/x-ms-dos-executable application/vnd.microsoft.portable-executable application/x-msdownload application/x-msi application/x-bat"
[ "$(id -u)" != 0 ] || { echo "Run this as your normal user, without sudo."; exit 1; }
[ "$(uname -m)" = x86_64 ] || { echo "Winbox needs a 64-bit Intel or AMD computer."; exit 1; }

missing=
for p in bubblewrap nftables zenity xauth xdg-utils desktop-file-utils ca-certificates curl zstd xz-utils g++ libc6-dev make pkg-config libgtk-3-dev libx11-dev libxext-dev libxres-dev libpng-dev; do
    [ "$(dpkg-query -W -f '${db:Status-Status}' "$p" 2>/dev/null || true)" = installed ] || missing="$missing $p"
done
if [ -n "$missing" ]; then
    echo "Installing:$missing"
    sudo apt-get update -qq
    # shellcheck disable=SC2086
    sudo apt-get install -y --no-install-recommends $missing
fi

echo "Building Winbox..."
make -C "$here" -s -j"$(nproc)"

# Ubuntu lets only listed programs make sandboxes. Winbox is one, so list it.
if [ "$(cat /proc/sys/kernel/apparmor_restrict_unprivileged_userns 2>/dev/null || echo 0)" = 1 ]; then
    profile="abi <abi/4.0>,
include <tunables/global>
profile winbox $(printf '"%s/winbox"' "$here") flags=(unconfined) {
  userns,
}"
    if [ "$(cat /etc/apparmor.d/winbox 2>/dev/null || true)" != "$profile" ]; then
        echo "Allowing Winbox to make sandboxes (AppArmor)..."
        printf '%s\n' "$profile" | sudo tee /etc/apparmor.d/winbox >/dev/null
        sudo apparmor_parser -r /etc/apparmor.d/winbox
    fi
fi

mkdir -p ~/.local/bin "$apps" "$data"
[ -e "$data/old-defaults" ] || for t in $types; do echo "$t $(xdg-mime query default "$t" 2>/dev/null || true)"; done > "$data/old-defaults"
ln -sfn "$here/winbox" ~/.local/bin/winbox
cat > "$apps/winbox.desktop" <<D
[Desktop Entry]
Type=Application
Name=Run in a sandbox (Winbox)
Exec="$here/winbox" open %f
Icon=application-x-executable
NoDisplay=true
MimeType=$(echo "$types" | tr ' ' ';');
D
cat > "$apps/io.github.p96xl.Winbox.desktop" <<D
[Desktop Entry]
Type=Application
Name=Winbox
Comment=Run Windows programs in sandboxes
Exec="$here/winbox"
Icon=application-x-executable
Categories=Utility;
Keywords=windows;exe;wine;proton;sandbox;
D
for t in $types; do xdg-mime default winbox.desktop "$t" 2>/dev/null || true; done
update-desktop-database "$apps" 2>/dev/null || true
"$here/winbox" setup
echo
echo "Winbox is ready. Open it from your app menu, or double-click a Windows program."
