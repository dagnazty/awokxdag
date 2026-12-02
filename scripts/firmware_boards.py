#!/usr/bin/env python3
"""Board profiles shared by the build, USB flash, and release tools."""
import argparse
import json
from dataclasses import dataclass


C5_FQBN = "esp32:esp32:esp32c5:FlashSize=8M,PartitionScheme=default_8MB,PSRAM=enabled"
C5_16M_FQBN = (
    "esp32:esp32:esp32c5:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=enabled"
)
CLASSIC_FQBN = "esp32:esp32:esp32:FlashSize=4M,PartitionScheme=huge_app,PSRAM=disabled"
CARDPUTER_FQBN = (
    "esp32:esp32:esp32s3:FlashSize=8M,PartitionScheme=default_8MB,"
    "PSRAM=disabled,CDCOnBoot=cdc"
)


@dataclass(frozen=True)
class Board:
    label: str
    fqbn: str
    define: str
    release_variant: str
    ble: str = "observer"
    experimental: bool = True
    hardware_tested: bool = False

    @property
    def chip(self) -> str:
        return self.fqbn.split(":", 3)[2]


BOARDS = {
    "dual-c5-touch": Board(
        "Dual C5 Touch", C5_FQBN, "AWOK_DUAL_C5_TOUCH", "touch",
        ble="gatt-audit", experimental=False, hardware_tested=True,
    ),
    "dual-c5-mini": Board(
        "Dual C5 Mini", C5_FQBN, "AWOK_DUAL_C5_MINI", "mini",
        ble="gatt-audit", experimental=False, hardware_tested=True,
    ),
    "marauder-mini-v3": Board(
        "Marauder Mini v3", C5_FQBN, "AWOK_MARAUDER_MINI_V3", "marauder-mini-v3",
    ),
    "pancake-c5": Board("Pancake C5", C5_FQBN, "PANCAKE_C5", "pancake"),
    "nm-cyd-c5": Board(
        "NM-CYD-C5", C5_16M_FQBN, "AWOK_NM_CYD_C5", "nm-cyd-c5", ble="gatt-audit",
    ),
    "cyd-2432s028": Board(
        "CYD ESP32-2432S028", CLASSIC_FQBN, "AWOK_CYD_2432S028", "cyd-2432s028",
    ),
    "halehound-e32r28t": Board(
        "HaleHound E32R28T", CLASSIC_FQBN, "AWOK_HALEHOUND_E32R28T", "halehound-e32r28t",
    ),
    "halehound-e32r35t": Board(
        "HaleHound E32R35T", CLASSIC_FQBN, "AWOK_HALEHOUND_E32R35T", "halehound-e32r35t",
    ),
    "halehound-nm-rf-hat": Board(
        "HaleHound NM-RF-Hat", CLASSIC_FQBN, "AWOK_HALEHOUND_NM_RF_HAT", "halehound-nm-rf-hat",
    ),
    "cardputer-v11": Board(
        "M5Stack Cardputer v1.1", CARDPUTER_FQBN, "AWOK_CARDPUTER_V11", "cardputer-v11",
    ),
    "cardputer-adv": Board(
        "M5Stack Cardputer ADV", CARDPUTER_FQBN, "AWOK_CARDPUTER_ADV", "cardputer-adv",
    ),
    "dual-esp32-touch-v1": Board(
        "Dual ESP32 Touch v1", CLASSIC_FQBN, "AWOK_DUAL_ESP32_TOUCH_V1", "esp32-touch-v1",
    ),
    "dual-esp32-touch-v2": Board(
        "Dual ESP32 Touch v2", CLASSIC_FQBN, "AWOK_DUAL_ESP32_TOUCH_V2", "esp32-touch-v2",
    ),
    "dual-esp32-touch-v3": Board(
        "Dual ESP32 Touch v3", CLASSIC_FQBN, "AWOK_DUAL_ESP32_TOUCH_V3", "esp32-touch-v3",
    ),
    "dual-esp32-mini-v1": Board(
        "Dual ESP32 Mini v1", CLASSIC_FQBN, "AWOK_DUAL_ESP32_MINI_V1", "esp32-mini-v1",
    ),
    "dual-esp32-mini-v2": Board(
        "Dual ESP32 Mini v2", CLASSIC_FQBN, "AWOK_DUAL_ESP32_MINI_V2", "esp32-mini-v2",
    ),
    "dual-esp32-mini-v3": Board(
        "Dual ESP32 Mini v3", CLASSIC_FQBN, "AWOK_DUAL_ESP32_MINI_V3", "esp32-mini-v3",
    ),
    "dual-c5-bridge": Board(
        "Dual C5 Bridge", C5_FQBN, "AWOK_DUAL_C5_BRIDGE", "bridge",
        ble="bridge", experimental=False,
    ),
    "lilygo-t-dongle-c5-bridge": Board(
        "LILYGO T-Dongle-C5 Bridge", C5_16M_FQBN + ",CDCOnBoot=cdc", "AWOK_LILYGO_T_DONGLE_C5_BRIDGE",
        "lilygo-t-dongle-c5-bridge", ble="bridge",
    ),
    "dual-esp32-touch-bridge-v1": Board(
        "Dual ESP32 Touch Bridge v1", CLASSIC_FQBN, "AWOK_DUAL_ESP32_TOUCH_BRIDGE_V1",
        "esp32-touch-bridge-v1", ble="bridge",
    ),
    "dual-esp32-touch-bridge-v2": Board(
        "Dual ESP32 Touch Bridge v2", CLASSIC_FQBN, "AWOK_DUAL_ESP32_TOUCH_BRIDGE_V2",
        "esp32-touch-bridge-v2", ble="bridge",
    ),
    "dual-esp32-touch-bridge-v3": Board(
        "Dual ESP32 Touch Bridge v3", CLASSIC_FQBN, "AWOK_DUAL_ESP32_TOUCH_BRIDGE_V3",
        "esp32-touch-bridge-v3", ble="bridge",
    ),
    "dual-esp32-mini-bridge-v1": Board(
        "Dual ESP32 Mini Bridge v1", CLASSIC_FQBN, "AWOK_DUAL_ESP32_MINI_BRIDGE_V1",
        "esp32-mini-bridge-v1", ble="bridge",
    ),
    "dual-esp32-mini-bridge-v2": Board(
        "Dual ESP32 Mini Bridge v2", CLASSIC_FQBN, "AWOK_DUAL_ESP32_MINI_BRIDGE_V2",
        "esp32-mini-bridge-v2", ble="bridge",
    ),
    "dual-esp32-mini-bridge-v3": Board(
        "Dual ESP32 Mini Bridge v3", CLASSIC_FQBN, "AWOK_DUAL_ESP32_MINI_BRIDGE_V3",
        "esp32-mini-bridge-v3", ble="bridge",
    ),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", choices=("matrix", "release-notes"))
    args = parser.parse_args()

    if args.output == "matrix":
        print(json.dumps({"include": [
            {
                "board": name,
                "variant": board.release_variant,
                "label": board.label,
                "cardputer": name in ("cardputer-v11", "cardputer-adv"),
            }
            for name, board in BOARDS.items()
        ]}, separators=(",", ":")))
    else:
        for board in BOARDS.values():
            experimental = " (experimental)" if board.experimental else ""
            print(f"- **{board.label}**{experimental} — `awokxdag-{board.release_variant}-…`")


if __name__ == "__main__":
    main()
