#!/usr/bin/env python3
import json
import subprocess
import sys

from gi.repository import Gio, GLib

instance, title = sys.argv[1:]
service = "org.mpris.MediaPlayer2." + instance
bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
pid, = bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus",
                     "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                     GLib.Variant("(s)", (service,)), None, 0, 1500, None).unpack()
windows = json.loads(subprocess.check_output(["niri", "msg", "-j", "windows"]))
matches = [w for w in windows if w.get("pid") == pid]
title_matches = [w for w in matches if title and title.casefold() in (w.get("title") or "").casefold()]
if len(matches) == 1 or len(title_matches) == 1:
    window = (title_matches or matches)[0]
    subprocess.run(["niri", "msg", "action", "focus-window", "--id", str(window["id"])], check=True)
else:
    bus.call_sync(service, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2",
                  "Raise", None, None, 0, 1500, None)
