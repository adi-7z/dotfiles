#!/usr/bin/env python3
import html
import json
import re
import subprocess


def props(interfaces, name):
    return {key: value["data"] for key, value in interfaces.get("org.bluez." + name, {}).items()}


def device_icon(name, icon):
    if re.search(r"earbuds?|\bbuds|airpods|enco|in.ear|galaxy buds", name, re.I):
        return "󱡏"
    return {
        "audio-headphones": "", "audio-headset": "󰋎",
        "audio-card": "󰓃", "audio-speakers": "󰓃",
        "input-mouse": "󰍽", "input-keyboard": "󰌌",
        "input-gaming": "󰊴", "phone": "󰏲",
    }.get(icon, "󰂱")


def status(objects):
    devices = []
    powered = False
    for interfaces in objects.values():
        powered |= bool(props(interfaces, "Adapter1").get("Powered"))
        device = props(interfaces, "Device1")
        if device.get("Connected"):
            name = device.get("Alias") or device.get("Name") or "Bluetooth device"
            icon = device_icon(name, device.get("Icon", ""))
            level = props(interfaces, "Battery1").get("Percentage")
            devices.append((name, icon, level))
    if not devices:
        return dict(text="", tooltip="Bluetooth on" if powered else "Bluetooth off",
                    **{"class": "on" if powered else "off"})
    devices.sort(key=lambda d: (d[2] is None, d[1] not in ("󱡏", "", "󰋎"), d[0].casefold()))
    _, icon, level = devices[0]
    lines = [html.escape(n) + (f" · {v}%" if v is not None else "") for n, _, v in devices]
    classes = ["connected"] if level is None else ["connected", "meter", f"charge-{level}"]
    return dict(text=icon, tooltip="\n".join(lines), **{"class": classes})


if __name__ == "__main__":
    try:
        raw = subprocess.check_output(["busctl", "--system", "--json=short", "--timeout=2",
            "call", "org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"],
            stderr=subprocess.DEVNULL)
        objects = json.loads(raw)["data"][0]
        if not isinstance(objects, dict):
            objects = {}
    except (OSError, subprocess.CalledProcessError, ValueError, KeyError, IndexError, TypeError):
        objects = {}
    print(json.dumps(status(objects)))
