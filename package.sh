#!/bin/sh
# Builds dist/winbox_VERSION_amd64.deb. Build on the oldest Ubuntu it should run on. usage: package.sh VERSION
set -eu; umask 022
cd "$(dirname "$(readlink -f "$0")")"; v=${1:?version}; r=dist/root; lib=$r/usr/lib/winbox; apps=$r/usr/share/applications
make -s
rm -rf "$r"; mkdir -p "$lib/build" "$apps" "$r/usr/bin" "$r/etc/apparmor.d" "$r/usr/share/doc/winbox" "$r/DEBIAN"
cp winbox "$lib/"; for f in inside steady.so icon winbox-gui; do cp "build/$f" "$lib/build/"; done
ln -s ../lib/winbox/winbox "$r/usr/bin/winbox"
cp LICENSE "$r/usr/share/doc/winbox/copyright"
cat > "$apps/winbox.desktop" <<D
[Desktop Entry]
Type=Application
Name=Run in a sandbox (Winbox)
Exec=/usr/lib/winbox/winbox open %f
Icon=application-x-executable
NoDisplay=true
MimeType=application/x-ms-dos-executable;application/vnd.microsoft.portable-executable;application/x-msdownload;application/x-msi;application/x-bat;
D
cat > "$apps/io.github.p96xl.Winbox.desktop" <<D
[Desktop Entry]
Type=Application
Name=Winbox
Comment=Run Windows programs in sandboxes
Exec=/usr/lib/winbox/winbox
Icon=application-x-executable
Categories=Utility;
Keywords=windows;exe;wine;proton;sandbox;
D
# Ubuntu lets only listed programs make sandboxes. Winbox is one, so list it.
cat > "$r/etc/apparmor.d/winbox-package" <<D
abi <abi/4.0>,
include <tunables/global>
profile winbox-package /usr/lib/winbox/winbox flags=(unconfined) {
  userns,
}
D
echo /etc/apparmor.d/winbox-package > "$r/DEBIAN/conffiles"
cat > "$r/DEBIAN/postinst" <<'D'
#!/bin/sh
set -e
if [ "$1" = configure ] && [ -e /proc/sys/kernel/apparmor_restrict_unprivileged_userns ] && command -v apparmor_parser >/dev/null; then
    apparmor_parser -r /etc/apparmor.d/winbox-package || true
fi
D
cat > "$r/DEBIAN/prerm" <<'D'
#!/bin/sh
set -e
if [ "$1" = remove ] && command -v apparmor_parser >/dev/null; then apparmor_parser -R /etc/apparmor.d/winbox-package 2>/dev/null || true; fi
D
chmod 755 "$r/DEBIAN/postinst" "$r/DEBIAN/prerm"
cat > "$r/DEBIAN/control" <<D
Package: winbox
Version: $v
Architecture: amd64
Maintainer: p96xl <23285374+p96xl@users.noreply.github.com>
Installed-Size: $(du -sk "$r/usr" | cut -f1)
Depends: libc6 (>= 2.38), libstdc++6 (>= 13), libgtk-3-0t64 | libgtk-3-0, libx11-6, libxext6, libxres1, libpng16-16t64 | libpng16-16, bubblewrap, nftables, zenity, xauth, xdg-utils, desktop-file-utils, ca-certificates, curl, zstd, xz-utils
Recommends: libnotify-bin
Section: utils
Priority: optional
Homepage: https://github.com/p96xl/winbox
Description: Run Windows programs in simple sandboxes
 Double-click a Windows program or installer, pick a sandbox, and it runs.
 Proton does the translating and is downloaded on first use.
D
dpkg-deb --root-owner-group --build "$r" "dist/winbox_${v}_amd64.deb"
rm -r "$r"
