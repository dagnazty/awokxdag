#!/usr/bin/env python3
"""Compile and package a board-specific image; never opens or flashes a device."""
import argparse
from contextlib import nullcontext
import json
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory

from firmware_boards import BOARDS
from firmware_build_info import ROOT, SKETCH_DIR, firmware_version, sha256_file, source_identity


# Screen profiles trim unused BLE roles to reduce memory use. GATT audit keeps
# Central enabled, while bridge profiles keep Peripheral and Broadcaster.
DISABLE_CENTRAL = "-DCONFIG_BT_NIMBLE_ROLE_CENTRAL_DISABLED"
DISABLE_SERVER = (
    "-DCONFIG_BT_NIMBLE_ROLE_PERIPHERAL_DISABLED "
    "-DCONFIG_BT_NIMBLE_ROLE_BROADCASTER_DISABLED"
)
NIMBLE_FLAGS = {
    "observer": f"{DISABLE_CENTRAL} {DISABLE_SERVER}",
    "gatt-audit": DISABLE_SERVER,
    "bridge": DISABLE_CENTRAL,
}
LINKER_WRAP_FLAGS = (
    "-Wl,-z,muldefs "
    "-Wl,--wrap=esp_wifi_init -Wl,--wrap=esp_bt_controller_init"
)
SKETCH = SKETCH_DIR / "AWOKxDAG.ino"
COMPONENTS = {
    "merged.bin": f"{SKETCH.name}.merged.bin",
    "app.bin": f"{SKETCH.name}.bin",
    "bootloader.bin": f"{SKETCH.name}.bootloader.bin",
    "partitions.bin": f"{SKETCH.name}.partitions.bin",
    "boot_app0.bin": "boot_app0.bin",
}


def package_firmware(work, output, board_name, version, identity, command, release):
    board = BOARDS[board_name]
    prefix = (f"awokxdag-{board.release_variant}" if release
              else f"awokxdag-{version}-{board_name}")
    metadata_name = f"{prefix}-build-info.json" if release else "build-info.json"
    components = COMPONENTS if release else {**COMPONENTS, "elf": f"{SKETCH.name}.elf"}

    output.mkdir(parents=True, exist_ok=True)
    # Stage everything on the destination filesystem. Metadata is published
    # after the images so an interrupted copy cannot validate a partial package.
    with TemporaryDirectory(prefix=f".{prefix}-", dir=output) as staging:
        staged = Path(staging)
        checksums = {}
        for suffix, source in components.items():
            name = f"{prefix}-{suffix}"
            destination = staged / name
            shutil.copy2(work / source, destination)
            checksums[name] = sha256_file(destination)

        metadata = {
            "version": version,
            "board": board_name,
            "fqbn": board.fqbn,
            "experimental": board.experimental,
            "hardware_tested": board.hardware_tested,
            **identity,
            "merged_sha256": checksums[f"{prefix}-merged.bin"],
            "compile_command": command,
            "core": subprocess.check_output(["arduino-cli", "core", "list"], text=True),
            "libraries": subprocess.check_output(["arduino-cli", "lib", "list"], text=True),
        }
        metadata_file = staged / metadata_name
        metadata_file.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")

        if not release:
            checksums[metadata_name] = sha256_file(metadata_file)
            (staged / "SHA256SUMS").write_text("".join(
                f"{checksum}  {name}\n" for name, checksum in checksums.items()
            ), encoding="utf-8")

        if source_identity() != identity:
            raise ValueError("Firmware sources changed during the build. Build again.")
        for suffix in components:
            name = f"{prefix}-{suffix}"
            (staged / name).replace(output / name)
        if not release:
            (staged / "SHA256SUMS").replace(output / "SHA256SUMS")
        metadata_file.replace(output / metadata_name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=BOARDS)
    parser.add_argument("--build-path", type=Path, help="keep Arduino build files in this directory")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--compile-only", action="store_true", help="skip creating a firmware package")
    mode.add_argument("--release-dir", type=Path, help="stage binaries using GitHub release filenames")
    args = parser.parse_args()

    try:
        identity = source_identity()
        build_id = f"{identity['commit'][:12]}_{identity['source_sha256'][:12]}"
        version = firmware_version()
        board = BOARDS[args.board]
        build_root = ROOT / "build"
        build_root.mkdir(parents=True, exist_ok=True)
        # Use fresh object files even when the embedded version did not change.
        work_directory = (
            nullcontext(args.build_path.resolve()) if args.build_path else
            TemporaryDirectory(prefix=f"{args.board}-objects-", dir=build_root)
        )
        with work_directory as work_path:
            work = Path(work_path)
            command = [
                "arduino-cli", "compile", "--fqbn", board.fqbn, "--warnings", "all",
                "--build-path", str(work),
                "--build-property", f"compiler.c.elf.extra_flags={LINKER_WRAP_FLAGS}",
                "--build-property", (
                    f"compiler.cpp.extra_flags=-D{board.define} {NIMBLE_FLAGS[board.ble]} "
                    f"-DAWOK_BUILD_ID={build_id}"
                ),
                "--build-property", "build.code_debug=1",
            ]
            if args.build_path:
                command.append("--clean")
            subprocess.run([*command, str(SKETCH)], check=True)
            if args.compile_only:
                if source_identity() != identity:
                    raise ValueError("Firmware sources changed during the build. Build again.")
                print(f"Compiled {args.board} from {identity['commit']}")
                return

            output = args.release_dir or build_root / f"{args.board}-{version}"
            package_firmware(
                work, output, args.board, version, identity, [*command, str(SKETCH)],
                release=args.release_dir is not None,
            )
            print(f"Packaged firmware from {identity['commit']}: {output}")
    except (OSError, subprocess.CalledProcessError, ValueError) as error:
        raise SystemExit(str(error)) from error


if __name__ == "__main__":
    main()
