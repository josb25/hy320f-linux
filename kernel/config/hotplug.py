#!/usr/bin/env python3
"""Plug-in hardware works by default, as on a desktop distribution.

Writes a config fragment that builds as modules every driver for hardware
people plug in or pair: HID devices (game controllers, keyboards, remotes),
joysticks, tablets, USB serial adapters, USB storage, USB network and Wi-Fi
adapters, USB Bluetooth adapters, USB audio and webcams, and the usual
file systems of USB sticks. udev loads each module when its device appears
(modalias), so nothing is loaded for hardware that isn't there, and the
Image only grows by the few built-in parts these need.

Usage: hotplug.py KERNEL_TREE .config BOARD_FRAGMENT > fragment

What the board fragment sets stays. Tristates become m, also those the
defconfig had as m that build.sh turned into y (KEEP: cores that stay). Bools become y only where they are
sub-options of these drivers (BOOL_DIRS) or one of the menus that gate
them (MENUS); elsewhere a bool can change built-in behaviour. Debug and
test options stay off. Kconfig drops whatever has unmet dependencies (PCI,
x86, ...) on the olddefconfig that follows.
"""

import re
import sys
from pathlib import Path

# Directories whose tristate drivers all become modules.
DIRS = [
    "drivers/hid",
    "drivers/input/joystick",
    "drivers/input/tablet",
    "drivers/usb/class",
    "drivers/usb/serial",
    "drivers/usb/storage",
    "drivers/usb/image",
    "drivers/net/usb",
    "drivers/net/wireless",
    "drivers/bluetooth",
    "drivers/media/usb",
    "sound/usb",
    "fs/nls",
]
# Of those, where bools are only sub-options of the drivers themselves.
BOOL_DIRS = [
    "drivers/hid",
    "drivers/input/joystick",
    "drivers/input/tablet",
    "drivers/usb/serial",
    "drivers/usb/storage",
    "drivers/net/usb",
    "drivers/net/wireless",
    "drivers/media/usb",
    "sound/usb",
]
# Menus and cores these drivers sit behind, and single drivers elsewhere.
MENUS = {
    "INPUT_JOYSTICK": "y",
    "INPUT_TABLET": "y",
    "INPUT_JOYDEV": "m",
    "INPUT_FF_MEMLESS": "m",
    "LEDS_CLASS": "y",
    "LEDS_CLASS_MULTICOLOR": "m",
    "WLAN": "y",
    "MAC80211": "m",
    "MAC80211_LEDS": "y",
    "SOUND": "m",
    "SND": "m",
    "SND_USB": "y",
    "MEDIA_CAMERA_SUPPORT": "y",
    "MEDIA_USB_SUPPORT": "y",
    "USB_GSPCA": "m",
    "USB_UAS": "m",
    "NTFS3_FS": "m",
    "ISO9660_FS": "m",
    "JOLIET": "y",
    "UDF_FS": "m",
    "HFSPLUS_FS": "m",
    "FUSE_FS": "m",
}
# Cores that stay built in when they are: the board's built-in HID, vfat
# and USB network drivers depend on them.
KEEP = {
    "HID",
    "USB_HID",
    "NLS",
    "NLS_CODEPAGE_437",
    "NLS_ISO8859_1",
    "NLS_UTF8",
    "USB_USBNET",
    "USB_STORAGE",
    "BT_HCIUART",
}
# Options that only help developers.
SKIP = re.compile(r"DEBUG|TEST|KUNIT|VERBOSE|EXPERIMENTAL|DEPRECATED|TRACE|DUMP|SELFTEST")
# Bools outside BOOL_DIRS that are still just sub-options (wireless vendor menus).
BOOL_NAMES = re.compile(r"^WLAN_VENDOR_")


def symbols(tree: Path, directory: str):
    """(name, type) of each config defined in `directory`'s Kconfig files,
    leaving out choice members (only one of those may be y)."""
    for kconfig in sorted((tree / directory).rglob("Kconfig*")):
        name = None
        in_choice = 0
        for line in kconfig.read_text(errors="replace").splitlines():
            stripped = line.strip()
            if stripped.startswith("choice"):
                in_choice += 1
            elif stripped.startswith("endchoice"):
                in_choice = max(0, in_choice - 1)
            # A definition is the whole line (help text can start with "config").
            match = re.fullmatch(r"(?:menu)?config\s+(\w+)", stripped)
            if match:
                name = None if in_choice else match.group(1)
                continue
            if name:
                kind = stripped.split()[0] if stripped else ""
                if kind in ("tristate", "bool"):
                    yield name, kind
                    name = None


def settings(path: Path) -> dict:
    """CONFIG_X=v lines of a .config or fragment, as {X: v}."""
    found = {}
    for line in path.read_text().splitlines():
        if match := re.match(r"CONFIG_(\w+)=(.*)", line):
            found[match.group(1)] = match.group(2)
    return found


def main() -> None:
    tree, config, board = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    current = settings(config)
    # The board fragment's choices and the cores built-in code depends on stay.
    keep = set(settings(board)) | KEEP
    wanted = {}
    for directory in DIRS:
        bools = directory in BOOL_DIRS
        for name, kind in symbols(tree, directory):
            if SKIP.search(name) or name in wanted:
                continue
            if kind == "tristate":
                wanted[name] = "m"
            elif bools or BOOL_NAMES.match(name):
                wanted[name] = "y"
    wanted.update(MENUS)
    for name, value in sorted(wanted.items()):
        have = current.get(name)
        # Off: switch on. Built in (build.sh turns defconfig's m into y):
        # a module again, unless the board or a core needs it built in.
        if have == value or have == "m" or (have == "y" and (value == "y" or name in keep)):
            continue
        print(f"CONFIG_{name}={value}")


if __name__ == "__main__":
    main()
