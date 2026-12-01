"""Identify firmware inputs and verify a locally packaged merged image."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


ROOT = Path(__file__).resolve().parents[1]
SKETCH_DIR = ROOT / "AWOKxDAG"
BUILD_SCRIPTS = (
    "scripts/build_firmware.py",
    "scripts/firmware_boards.py",
    "scripts/firmware_build_info.py",
)


def firmware_version() -> str:
    source = (SKETCH_DIR / "awok_common.h").read_text(encoding="utf-8")
    version = re.search(r'kVersion\[\]\s*=\s*"([^"]+)"', source)
    if not version:
        raise ValueError("Cannot locate kVersion in awok_common.h")
    return version.group(1)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for chunk in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def source_identity() -> dict:
    try:
        # Source archives have no checkout commit. They still validate exact inputs.
        commit = "unknown"
        if (ROOT / ".git").exists():
            commit = subprocess.check_output(
                ["git", "rev-parse", "--verify", "HEAD"], cwd=ROOT, text=True,
            ).strip()

        inputs = [*SKETCH_DIR.rglob("*"), *(ROOT / name for name in BUILD_SCRIPTS)]
        digest = hashlib.sha256()
        for path in sorted(inputs):
            if not path.is_file() or path.name in {".DS_Store", "wardrive_upload.txt"}:
                continue
            digest.update(os.fsencode(path.relative_to(ROOT).as_posix()) + b"\0")
            digest.update(bytes.fromhex(sha256_file(path)))
        return {"commit": commit, "source_sha256": digest.hexdigest()}
    except (OSError, subprocess.CalledProcessError) as error:
        raise ValueError(f"Cannot identify firmware sources: {error}") from error


def verified_image(board: str, version: str, snapshot_dir: Path) -> tuple[Path, str]:
    directory = ROOT / "build" / f"{board}-{version}"
    merged = directory / f"awokxdag-{version}-{board}-merged.bin"
    try:
        metadata = json.loads((directory / "build-info.json").read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise ValueError(f"Build metadata is missing or unreadable in {directory}") from error

    if (not isinstance(metadata, dict) or metadata.get("board") != board or
            metadata.get("version") != version):
        raise ValueError(f"Build metadata is for a different board or firmware version than {board} {version}")
    identity = source_identity()
    if metadata.get("commit") != identity["commit"]:
        raise ValueError("Packaged image is from a different checkout commit")
    if metadata.get("source_sha256") != identity["source_sha256"]:
        raise ValueError("Packaged image is from different firmware sources")

    # Give esptool the same bytes we verified even if another build replaces the package.
    image = snapshot_dir / merged.name
    try:
        shutil.copyfile(merged, image)
        checksum = sha256_file(image)
    except OSError as error:
        raise ValueError(f"Could not read and stage merged image {merged}: {error}") from error
    if metadata.get("merged_sha256") != checksum:
        raise ValueError(f"Merged image checksum does not match its build metadata: {merged}")
    return image, identity["commit"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", choices=("version",))
    parser.parse_args()
    print(firmware_version())
