#!/bin/sh
# After the .deb or .rpm is installed or upgraded, like the Arch package's
# post_install: the price daemon is socket-activated, so enabling the socket
# for every user means nothing has to be started by hand, and nothing runs
# until the game asks for a price.
# $1 is "configure" for a .deb (with the old version in $2 on an upgrade),
# and 1 (install) or 2 (upgrade) for an .rpm.

systemctl --global enable poe-waytrade-daemon.socket >/dev/null 2>&1 || true

if { [ "$1" = configure ] && [ -z "${2:-}" ]; } || [ "$1" = 1 ]; then
    echo "The price daemon starts automatically from your next login."
    echo "To use it right away:  systemctl --user start poe-waytrade-daemon.socket"
else
    echo "Restart the price daemon to pick up the new version:"
    echo "  systemctl --user stop poe-waytrade-daemon.service"
fi
