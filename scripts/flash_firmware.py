#!/usr/bin/env python3
"""Flash a packaged firmware image to a board over USB, from the terminal.

Companion to build_firmware.py (which only compiles/packages, never flashes).
This verifies that the packaged *merged* image matches the current checkout
before writing it at 0x0 with esptool. It rebuilds missing or invalid images.

Ports on the AWOK Dual C5:
  * White USB port  -> CP2102 UART bridge, enumerates as /dev/ttyUSB* (Linux),
    /dev/cu.usbserial-* (macOS), COM* (Windows). Hold SCREEN BOOT while applying
    power / resetting so the chip enters download mode.
  * Orange USB port -> the C5's native USB-Serial-JTAG, enumerates as
    /dev/ttyACM* (Linux), /dev/cu.usbmodem* (macOS), COM* (Windows), and only
    while the chip is in download mode. Put it in download mode first (hold its
    BOOT button, tap RESET or replug) or esptool will not find it.

Examples:
  python3 scripts/flash_firmware.py dual-c5-touch                 # autodetect port
  python3 scripts/flash_firmware.py dual-c5-touch --port /dev/ttyACM0   # orange
  python3 scripts/flash_firmware.py dual-c5-touch --port /dev/ttyUSB0   # white
  python3 scripts/flash_firmware.py dual-c5-touch --build         # build then flash
  python3 scripts/flash_firmware.py pancake-c5 --port /dev/ttyACM0
  python3 scripts/flash_firmware.py nm-cyd-c5 --port /dev/ttyUSB0
  python3 scripts/flash_firmware.py cyd-2432s028 --port /dev/ttyUSB0
  python3 scripts/flash_firmware.py lilygo-t-dongle-c5-bridge --port /dev/ttyACM0
"""
import argparse
import glob
import shutil
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from firmware_boards import BOARDS
from firmware_build_info import ROOT, firmware_version, verified_image


def find_esptool() -> str:
    candidates = sorted(
        glob.glob(str(Path.home() /
                      ".arduino15/packages/esp32/tools/esptool_py/*/esptool")) +
        glob.glob(str(Path.home() /
                      "Library/Arduino15/packages/esp32/tools/esptool_py/*/esptool")))
    if candidates:
        return candidates[-1]  # newest installed
    esptool = shutil.which("esptool")
    if esptool:
        return esptool
    raise SystemExit(
        "esptool not found. Install the ESP32 Arduino core or install esptool "
        "and add it to PATH.")


def autodetect_port() -> str:
    # Native USB (orange, download mode) first, then UART bridges (white).
    acm = sorted(glob.glob("/dev/ttyACM*") + glob.glob("/dev/cu.usbmodem*"))
    uart = sorted(glob.glob("/dev/ttyUSB*") + glob.glob("/dev/cu.usbserial*") +
                  glob.glob("/dev/cu.wchusbserial*"))
    found = acm + uart
    if not found:
        raise SystemExit(
            "No serial port found. Plug the board in (and for the orange/native "
            "USB port, put the chip in download mode: hold BOOT, tap RESET), "
            "then pass --port explicitly.")
    if len(found) > 1:
        raise SystemExit(
            "Multiple serial ports found: " + ", ".join(found) +
            ".\nPass --port to pick one (ttyACM* = orange/native USB, "
            "ttyUSB* = white/UART).")
    return found[0]


def prepare_image(board: str, version: str, force_build: bool, snapshot_dir: Path) -> tuple[Path, str]:
    if not force_build:
        try:
            return verified_image(board, version, snapshot_dir)
        except ValueError as error:
            print(f"{error}\nRebuilding firmware for {board}.", file=sys.stderr)

    try:
        subprocess.run([sys.executable, str(ROOT / "scripts/build_firmware.py"), board],
                       check=True)
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"Firmware build failed for {board} (exit {error.returncode}).") from None
    try:
        return verified_image(board, version, snapshot_dir)
    except ValueError as error:
        raise SystemExit(f"Could not verify the rebuilt firmware. {error}") from None


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("board", choices=tuple(BOARDS))
    parser.add_argument("--port", help="serial port (autodetected if omitted)")
    parser.add_argument("--baud", type=int, default=921600)
    parser.add_argument("--build", action="store_true",
                        help="always rebuild the firmware before flashing")
    args = parser.parse_args()

    with TemporaryDirectory(prefix="awokxdag-flash-") as snapshot:
        merged, commit = prepare_image(args.board, firmware_version(), args.build, Path(snapshot))
        port = args.port or autodetect_port()
        chip = BOARDS[args.board].chip
        command = [find_esptool(), "--chip", chip, "--port", port,
                   "--baud", str(args.baud), "--before", "default_reset",
                   "--after", "hard_reset", "write_flash", "0x0", str(merged)]
        print(f"Verified firmware for checkout {commit}")
        print(f"Flashing {merged.name} -> {port} ({chip})")
        print(" ".join(command), flush=True)
        subprocess.run(command, check=True)
    print("Done. Reset the board to run the new firmware.")


if __name__ == "__main__":
    main()
