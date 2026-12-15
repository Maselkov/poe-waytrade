#!/bin/sh
# Installs Waytrade from the release tarball, on distros without a package.
#
#   sudo ./install.sh              into /usr/local
#   ./install.sh --user            into ~/.local (no root; works on SteamOS
#                                  and other read-only-/usr distros)
#   sudo ./install.sh --prefix DIR
#   ... --uninstall                removes what an earlier install put there
#
# The files come from the usr/ folder beside this script, the same files the
# Arch package installs under /usr. The ones that name their own path (the
# Vulkan layer's manifest, the daemon's systemd unit) are pointed at the
# prefix. What was installed is listed in share/poe-waytrade/installed, which
# --uninstall and the next install read. A copy of this script stays in
# share/poe-waytrade/, so uninstalling doesn't need the tarball.
set -eu

usage() {
    sed -n '3,8p' "$0" | sed 's/^# \{0,1\}//' >&2
    exit 2
}

prefix=/usr/local
user=0
uninstall=0
while [ $# -gt 0 ]; do
    case "$1" in
        --user) user=1; prefix="$HOME/.local" ;;
        --prefix) [ $# -ge 2 ] || usage; prefix="$2"; shift ;;
        --prefix=*) prefix="${1#--prefix=}" ;;
        --uninstall) uninstall=1 ;;
        -h | --help) usage ;;
        *) echo "install.sh: unknown option $1" >&2; usage ;;
    esac
    shift
done
case "$prefix" in
    /*) prefix="${prefix%/}" ;;
    *) echo "install.sh: the prefix must be an absolute path: $prefix" >&2; exit 2 ;;
esac
if [ "$prefix" = /usr ] || [ -z "$prefix" ]; then
    echo "install.sh: /usr belongs to your distro's package manager: use /usr/local or --user" >&2
    exit 2
fi
if [ "$user" = 1 ] && [ "$(id -u)" = 0 ]; then
    echo "install.sh: --user installs for you, so run it without sudo" >&2
    exit 2
fi
existing="$prefix"
while [ ! -e "$existing" ]; do existing="${existing%/*}"; done
if [ ! -w "${existing:-/}" ]; then
    echo "install.sh: $prefix needs root: run it with sudo, or use --user to install into ~/.local" >&2
    exit 1
fi

data="$prefix/share/poe-waytrade"
list="$data/installed"
unit_dir="$prefix/share/systemd/user"

# systemctl for the units: every user's for a system prefix, this user's for
# --user. Quiet, and never fatal: there may be no systemd, or no session bus.
units() {
    if [ "$user" = 1 ]; then
        systemctl --user "$@" >/dev/null 2>&1 || true
    else
        systemctl --global "$@" >/dev/null 2>&1 || true
    fi
}

# Removes the files an earlier install listed, and Waytrade's own folders
# (never shared ones like bin/, even if they end up empty).
remove_listed() {
    [ -f "$list" ] || return 0
    while IFS= read -r f; do
        case "$f" in
            "$prefix"/*) rm -f -- "$f" ;;
        esac
    done <"$list"
    rmdir -- "$data/ocrs" "$data" "$prefix/share/licenses/poe-waytrade" 2>/dev/null || true
}

if [ "$uninstall" = 1 ]; then
    if [ ! -f "$list" ]; then
        echo "install.sh: no Waytrade install in $prefix (no $list)" >&2
        exit 1
    fi
    if [ "$user" = 1 ]; then
        units disable --now poe-waytrade-daemon.socket
        units stop poe-waytrade-daemon.service
    else
        units disable poe-waytrade-daemon.socket
    fi
    remove_listed
    echo "Removed Waytrade from $prefix."
    exit 0
fi

src="$(cd "$(dirname "$0")" && pwd)/usr"
if [ ! -x "$src/bin/poe-waytrade-daemon" ]; then
    echo "install.sh: run it from the unpacked release tarball (no $src/bin/poe-waytrade-daemon)" >&2
    exit 1
fi

remove_listed
mkdir -p "$data"
new_list="$(mktemp)"
trap 'rm -f "$new_list"' EXIT

# put MODE SOURCE DEST: installs one file and lists it.
put() {
    mkdir -p "${3%/*}"
    install -m "$1" "$2" "$3"
    echo "$3" >>"$new_list"
}
# Same, with every /usr/ in the file pointed at the prefix.
put_edited() {
    mkdir -p "${3%/*}"
    sed "s|/usr/|$prefix/|g" "$2" >"$3.new"
    chmod "$1" "$3.new"
    mv -f "$3.new" "$3"
    echo "$3" >>"$new_list"
}

put 755 "$src/bin/waytrade" "$prefix/bin/waytrade"
put 755 "$src/bin/poe-waytrade-daemon" "$prefix/bin/poe-waytrade-daemon"
put 755 "$src/lib/libVkLayer_poe_waytrade.so" "$prefix/lib/libVkLayer_poe_waytrade.so"
put_edited 644 "$src/share/vulkan/implicit_layer.d/VkLayer_poe_waytrade.json" \
    "$prefix/share/vulkan/implicit_layer.d/VkLayer_poe_waytrade.json"
put_edited 644 "$src/lib/systemd/user/poe-waytrade-daemon.service" "$unit_dir/poe-waytrade-daemon.service"
put 644 "$src/lib/systemd/user/poe-waytrade-daemon.socket" "$unit_dir/poe-waytrade-daemon.socket"
for f in "$src"/share/poe-waytrade/ocrs/*; do
    put 644 "$f" "$data/ocrs/${f##*/}"
done
for f in "$src"/share/licenses/poe-waytrade/*; do
    put 644 "$f" "$prefix/share/licenses/poe-waytrade/${f##*/}"
done
put 755 "$0" "$data/install.sh"
echo "$list" >>"$new_list"
install -m 644 "$new_list" "$list"

units daemon-reload
echo "Installed Waytrade into $prefix."
echo
if [ -e /usr/share/vulkan/implicit_layer.d/VkLayer_poe_waytrade.json ]; then
    echo "Warning: Waytrade is also installed in /usr, from a package. Remove one of the two."
    echo
fi

# Steam's PATH has /usr/local/bin but not always ~/.local/bin.
launcher="$prefix/bin/waytrade"
[ "$prefix" = /usr/local ] && launcher=waytrade
echo "Set the game's Steam launch options to:"
echo
echo "    $launcher %command%"
echo
if [ "$user" = 1 ]; then
    echo "To uninstall:  $data/install.sh --user --uninstall"
else
    echo "To uninstall:  sudo $data/install.sh --prefix $prefix --uninstall"
fi
