"""Exercise the firmware tools in a temporary checkout with fake USB and Arduino tools."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from textwrap import dedent
import unittest


ROOT = Path(__file__).resolve().parents[2]
BOARD = "pancake-c5"
VERSION = "9.8.7"
IMAGE = b"dummy merged firmware image\n"


class FirmwareToolsTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.repo = Path(temporary.name) / "repo"
        self.tools = self.repo.parent / "tools"
        self.tools.mkdir()
        scripts = self.repo / "scripts"
        scripts.mkdir(parents=True)
        for script in ("build_firmware.py", "flash_firmware.py", "firmware_boards.py",
                       "firmware_build_info.py"):
            shutil.copy2(ROOT / "scripts" / script, scripts / script)

        self.source = self.repo / "AWOKxDAG" / "AWOKxDAG.ino"
        self.source.parent.mkdir()
        self.source.write_text("void setup() {}\nvoid loop() {}\n")
        self.source.with_name("awok_common.h").write_text(
            f'constexpr char kVersion[] = "{VERSION}";\n')
        (self.repo / ".gitignore").write_text("/build/\n__pycache__/\n")
        self.git("init", "--quiet")
        self.git("add", ".")
        self.git("commit", "--quiet", "-m", "Test checkout")

        self.env = dict(os.environ, PATH=os.pathsep.join([str(self.tools), *os.get_exec_path()]))
        self.write_tool("arduino-cli", f"""
            import json
            import os
            from pathlib import Path
            import sys

            args = sys.argv[1:]
            if args in (["core", "list"], ["lib", "list"]):
                print("Fake tool inventory")
                sys.exit(0)
            assert args[0] == "compile", args
            fqbn = args[args.index("--fqbn") + 1]
            assert fqbn.startswith(("esp32:esp32:esp32c5:",
                                    "esp32:esp32:esp32s3:")), args
            with Path(__file__).with_name("compile.jsonl").open("a") as log:
                log.write(json.dumps(args) + "\\n")
            if os.environ.get("AXD_TEST_FAIL_COMPILE"):
                sys.exit(2)
            output = Path(args[args.index("--build-path") + 1])
            output.mkdir(parents=True, exist_ok=True)
            for name in ("AWOKxDAG.ino.merged.bin", "AWOKxDAG.ino.bin",
                         "AWOKxDAG.ino.bootloader.bin", "AWOKxDAG.ino.partitions.bin",
                         "boot_app0.bin", "AWOKxDAG.ino.elf"):
                (output / name).write_bytes({IMAGE!r})
            if os.environ.get("AXD_TEST_MODIFY_SOURCE_DURING_COMPILE"):
                sketch = Path("AWOKxDAG/AWOKxDAG.ino")
                with sketch.open("a") as source:
                    source.write("// edit during build\\n")
        """)
        self.write_tool("esptool", """
            import json
            from pathlib import Path
            import sys

            args = sys.argv[1:]
            assert args[args.index("--port") + 1] == "FAKE_USB_PORT", args
            image = Path(args[-1]).read_bytes()
            with Path(__file__).with_name("flash.jsonl").open("a") as log:
                log.write(json.dumps({"args": args, "image": image.hex()}) + "\\n")
        """)

        self.package = self.repo / "build" / f"{BOARD}-{VERSION}"
        self.merged = self.package / f"awokxdag-{VERSION}-{BOARD}-merged.bin"

    def git(self, *args):
        return subprocess.check_output([
            "git", "-c", "commit.gpgSign=false", "-c", "core.hooksPath=/dev/null",
            "-c", "user.name=Firmware tools test", "-c", "user.email=tests@example.invalid",
            *args,
        ], cwd=self.repo, text=True).strip()

    def write_tool(self, name, source):
        tool = self.tools / name
        tool.write_text("#!/usr/bin/env python3\n" + dedent(source))
        tool.chmod(0o755)

    def run_python(self, *args, expect_success=True):
        result = subprocess.run([sys.executable, "-B", *args], cwd=self.repo, env=self.env,
                                capture_output=True, text=True)
        if expect_success:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def build(self, *options):
        return self.run_python("scripts/build_firmware.py", BOARD, *options)

    def flash(self, *, board=BOARD, expect_success=True, replace_package=False):
        # Replace discovery so this process can only ever open the fake esptool.
        runner = dedent("""
            from pathlib import Path
            import sys
            from unittest.mock import patch

            sys.path.insert(0, "scripts")
            import flash_firmware

            esptool = sys.argv.pop(1)
            package_to_replace = sys.argv.pop(1)

            def find_esptool():
                if package_to_replace:
                    package = Path(package_to_replace)
                    replacement = package.with_suffix(".replacement")
                    replacement.write_bytes(b"replacement image")
                    replacement.replace(package)
                return esptool

            with patch.object(flash_firmware, "find_esptool", side_effect=find_esptool):
                flash_firmware.main()
        """)
        package = str(self.merged) if replace_package else ""
        return self.run_python("-c", runner, str(self.tools / "esptool"), package, board,
                               "--port", "FAKE_USB_PORT", expect_success=expect_success)

    def log(self, name):
        path = self.tools / f"{name}.jsonl"
        return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []

    def build_info(self):
        return json.loads((self.package / "build-info.json").read_text())

    def test_pancake_compile_and_release_use_shared_profile(self):
        matrix = json.loads(self.run_python("scripts/firmware_boards.py", "matrix").stdout)
        profile = next(item for item in matrix["include"] if item["board"] == BOARD)
        self.assertEqual(profile["variant"], "pancake")

        self.build("--compile-only")
        self.assertFalse(self.package.exists())

        self.build("--release-dir", "release")
        release = self.repo / "release"
        self.assertEqual((release / "awokxdag-pancake-merged.bin").read_bytes(), IMAGE)
        metadata = json.loads((release / "awokxdag-pancake-build-info.json").read_text())
        self.assertEqual(metadata["board"], BOARD)
        self.assertEqual(metadata["commit"], self.git("rev-parse", "HEAD"))

    def test_cardputer_adv_uses_s3_profile_for_build_flash_and_release(self):
        matrix = json.loads(self.run_python("scripts/firmware_boards.py", "matrix").stdout)
        profiles = {item["board"]: item for item in matrix["include"]}
        self.assertTrue(profiles["cardputer-adv"]["cardputer"])
        self.assertTrue(profiles["cardputer-v11"]["cardputer"])
        self.assertEqual(profiles["cardputer-adv"]["variant"], "cardputer-adv")

        self.run_python("scripts/build_firmware.py", "cardputer-adv")
        compile_args = self.log("compile")[-1]
        self.assertEqual(compile_args[compile_args.index("--fqbn") + 1],
                         "esp32:esp32:esp32s3:FlashSize=8M,PartitionScheme=default_8MB,"
                         "PSRAM=disabled,CDCOnBoot=cdc")
        cpp_flags = next(arg for arg in compile_args
                         if arg.startswith("compiler.cpp.extra_flags="))
        self.assertIn("-DAWOK_CARDPUTER_ADV", cpp_flags)
        self.assertEqual(json.loads((self.repo / "build/cardputer-adv-9.8.7/build-info.json")
                                    .read_text())["board"], "cardputer-adv")

        self.flash(board="cardputer-adv")
        flash_args = self.log("flash")[-1]["args"]
        self.assertEqual(flash_args[flash_args.index("--chip") + 1], "esp32s3")

        self.run_python("scripts/build_firmware.py", "cardputer-adv", "--release-dir", "release")
        release = self.repo / "release"
        self.assertEqual((release / "awokxdag-cardputer-adv-merged.bin").read_bytes(), IMAGE)
        self.assertEqual(json.loads((release / "awokxdag-cardputer-adv-build-info.json")
                                    .read_text())["board"], "cardputer-adv")

    def test_pancake_flashes_verified_image_without_rebuild(self):
        self.build()
        info = self.build_info()
        build_id = f"{info['commit'][:12]}_{info['source_sha256'][:12]}"
        compile_args = self.log("compile")[0]
        cpp_flags = next(arg for arg in compile_args if arg.startswith("compiler.cpp.extra_flags="))
        self.assertIn(f'AWOK_BUILD_ID={build_id}', cpp_flags)
        self.flash()
        self.assertEqual(len(self.log("compile")), 1)
        flash = self.log("flash")
        self.assertEqual(len(flash), 1)
        args = flash[0]["args"]
        self.assertEqual(args[args.index("--chip") + 1], "esp32c5")
        self.assertEqual(args[-3:-1], ["write_flash", "0x0"])
        self.assertEqual(bytes.fromhex(flash[0]["image"]), IMAGE)

    def test_replacing_package_after_verification_does_not_change_flashed_bytes(self):
        self.build()

        self.flash(replace_package=True)

        self.assertNotEqual(self.merged.read_bytes(), IMAGE)
        self.assertEqual(len(self.log("compile")), 1)
        self.assertEqual(bytes.fromhex(self.log("flash")[0]["image"]), IMAGE)

    def test_same_version_from_another_commit_is_rebuilt(self):
        self.build()
        before = self.build_info()
        self.git("commit", "--quiet", "--allow-empty", "-m", "Next commit, same version")

        self.flash()

        self.assertEqual(len(self.log("compile")), 2)
        self.assertNotEqual(self.build_info()["commit"], before["commit"])
        self.assertEqual(self.build_info()["commit"], self.git("rev-parse", "HEAD"))

    def test_working_tree_edit_at_same_commit_is_rebuilt(self):
        self.source.write_text("void setup() {}\nvoid loop() {}\n// first edit\n")
        self.build()
        before = self.build_info()
        self.source.write_text("void setup() {}\nvoid loop() {}\n// second edit\n")

        self.flash()

        self.assertEqual(len(self.log("compile")), 2)
        self.assertEqual(self.build_info()["commit"], before["commit"])
        self.assertNotEqual(self.build_info()["source_sha256"], before["source_sha256"])

    def test_tampered_image_is_rebuilt_before_flashing(self):
        self.build()
        self.merged.write_bytes(b"tampered file")

        self.flash()

        self.assertEqual(len(self.log("compile")), 2)
        self.assertEqual(bytes.fromhex(self.log("flash")[0]["image"]), IMAGE)

    def test_failed_rebuild_does_not_flash_existing_image(self):
        self.build()
        self.merged.write_bytes(b"tampered file")
        self.env["AXD_TEST_FAIL_COMPILE"] = "1"

        self.flash(expect_success=False)

        self.assertEqual(len(self.log("compile")), 2)
        self.assertEqual(self.log("flash"), [])

    def test_source_changed_during_build_does_not_flash(self):
        self.env["AXD_TEST_MODIFY_SOURCE_DURING_COMPILE"] = "1"

        self.flash(expect_success=False)

        self.assertEqual(len(self.log("compile")), 1)
        self.assertEqual(self.log("flash"), [])


if __name__ == "__main__":
    unittest.main()
