#!/bin/sh

if ! pkill -USR2 -u "$(id -u)" -x waybar; then
    exec waybar
fi
