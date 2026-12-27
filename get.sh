#!/bin/sh
# Installs or updates Winbox on Ubuntu and systems based on it:
#   curl -fsSL https://raw.githubusercontent.com/p96xl/winbox/main/get.sh | sh
# Everything is in a function, so a download that breaks off halfway does nothing.
set -eu
main() {
    repo=${WINBOX_REPO:-https://github.com/p96xl/winbox.git}; app=$HOME/.local/share/winbox/app
    [ "$(id -u)" != 0 ] || { echo "Run this as your normal user, without sudo."; exit 1; }
    command -v apt-get >/dev/null || { echo "This installer is for Ubuntu, Mint and other systems with apt."; exit 1; }
    if ! command -v git >/dev/null; then
        echo "Winbox needs git. Your password may be asked for."
        sudo apt-get update -qq; sudo apt-get install -y git
    fi
    if [ -d "$app/.git" ]; then
        echo "Updating Winbox..."
        git -C "$app" pull --ff-only --quiet
    else
        echo "Getting Winbox..."
        mkdir -p "$(dirname "$app")"
        git clone --quiet --depth 1 "$repo" "$app"
    fi
    exec "$app/install.sh"
}
main
