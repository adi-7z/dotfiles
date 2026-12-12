#!/bin/sh
case "${1-}" in
    restart|shutdown) timeout 2 "$HOME/.local/libexec/niri-session-state" save ;;
esac
case "${1-}" in
    lock|logout) exec "$HOME/.local/libexec/session-transition" "$1" ;;
    sleep) exec systemctl suspend ;;
    restart) exec systemctl --quiet --no-wall reboot ;;
    shutdown) exec systemctl --quiet --no-wall poweroff ;;
    *) exit 2 ;;
esac
