#!/bin/sh
# Before the .deb or .rpm is removed, like the Arch package's pre_remove.
# Not on an upgrade: $1 is "remove" for a .deb (else "upgrade" etc.), and 0
# for an .rpm being erased (1 on an upgrade).

case "$1" in
    remove | 0) systemctl --global disable poe-waytrade-daemon.socket >/dev/null 2>&1 || true ;;
esac
