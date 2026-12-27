#!/bin/sh
# Undoes install.sh. Sandboxes in ~/.local/share/winbox and files in ~/WinApps are kept.
data=~/.local/share/winbox
[ -e "$data/old-defaults" ] && while read -r t d; do [ -n "$d" ] && xdg-mime default "$d" "$t"; done < "$data/old-defaults"
for f in ~/.config/mimeapps.list ~/.local/share/applications/mimeapps.list; do
    [ -e "$f" ] && sed -i "/=winbox.desktop;*$/d" "$f"
done
rm -f ~/.local/share/applications/winbox.desktop ~/.local/share/applications/io.github.p96xl.Winbox.desktop ~/.local/bin/winbox "$data/old-defaults"
if [ -e /etc/apparmor.d/winbox ]; then
    echo "Removing the AppArmor exception..."
    sudo apparmor_parser -R /etc/apparmor.d/winbox; sudo rm -f /etc/apparmor.d/winbox
fi
echo "Winbox is removed. Your sandboxes are still in $data. To delete them too: rm -r $data"
