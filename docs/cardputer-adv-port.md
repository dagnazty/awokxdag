# Cardputer ADV port

Target: **M5Stack Cardputer-Adv (K132-Adv)** with Stamp-S3A / ESP32-S3FN8.
This is a separate profile from Cardputer v1.1. The ADV replaces the v1.1
GPIO keyboard matrix with a **TCA8418** keyboard controller over I²C; using a
v1.1 image would select the wrong keyboard path. Both boards have an 8 MB
flash, a 240 × 135 ST7789V2 display, onboard microSD, and 2.4 GHz Wi-Fi.
The ADV has no PSRAM in its ESP32-S3FN8 module.

## Build and flash

The profile uses the existing M5Cardputer 1.1.1, M5Unified 0.2.20, and
M5GFX 0.2.27 libraries. M5Cardputer 1.1.1 contains the ADV TCA8418 keyboard
reader. The shared board registry selects the ESP32-S3 8 MB profile, enables
USB serial on boot, and gives the ADV its own release image.

```sh
python3 scripts/build_firmware.py cardputer-adv
python3 scripts/flash_firmware.py cardputer-adv --port PORT
```

The local merged image is
`build/cardputer-adv-<version>/awokxdag-<version>-cardputer-adv-merged.bin`.
Release assets use `awokxdag-cardputer-adv-merged.bin`. The flash helper
checks the current commit, source hash, and image checksum before writing.
Flashing a merged image at `0x0` replaces the device's settings and other
flash contents; make a backup of the original ADV firmware first if you want
to restore it. Use the port listed by `arduino-cli board list`.

## Hardware mapping

| Peripheral | ADV connection |
| --- | --- |
| Display | ST7789V2, 240 × 135; M5Cardputer/M5GFX manages its SPI pins |
| Keyboard | TCA8418, I²C SDA GPIO8, SCL GPIO9, interrupt GPIO11 |
| microSD | CS GPIO12, MOSI GPIO14, SCK GPIO40, MISO GPIO39 |
| Optional Grove GPS | GPS TX → GPIO1 (AxD RX), GPS RX ← GPIO2 (AxD TX), 9600 baud |

The same compact Cardputer controls are intended: **;** up, **,** left,
**.** down, **/** right, **Enter** select, and **~** back. In text fields,
ordinary punctuation types normally; hold **Fn** to use navigation keys.
These mappings use M5Cardputer's key events and need confirmation on an ADV.

The ADV also adds an ES8311 audio codec, BMI270 IMU, and 14-pin expansion
connector. AxD does not currently use those peripherals. It has no built-in
GPS or second radio chip. A separate compatible AxD node, such as the
[T-Dongle-C5 bridge](t-dongle-c5-bridge.md), is needed for the phone bridge.
Solo Wardrive now attempts alternating Wi-Fi and BLE scans while keeping both
controllers initialized. If BLE cannot initialize with enough internal memory,
the screen reports a Wi-Fi-only session; standalone BLE scans remain available.
Two Solo runs on this no-PSRAM ESP32-S3 confirmed Wi-Fi/BLE scan handoffs and
BLE advertisement callbacks; see the measured results below.

## Hardware observations (2026-11-29)

- The connected board identified as an ESP32-S3 revision v0.2 with 8 MB flash.
  A full pre-flash backup is saved at
  `device-backups/cardputer-adv-2026-11-29-pre-axd-full-8MB.bin` (ignored by
  Git), with an adjacent SHA-256 file. Its checksum was verified after reading.
- AxD 1.7.9 compiled, flashed, and passed esptool's written-data hash check.
  USB health reported `board=Cardputer ADV`, `chip=ESP32-S3`, and build
  `fe02853dbb05_bba8a486403e`. After a USB reset, M5Cardputer reported
  `ADV hardware detected=yes (M5 board=24)`, confirming that it selected the
  ADV hardware path and TCA8418 keyboard reader.
- The microSD card mounted. A passive Wi-Fi scan reported 9 access points;
  a passive BLE scan reported 17 advertisers. Minimum free internal heap after
  the scans was 71,732 bytes. The serial log reported no scan errors.

## Solo Wardrive observations (2026-12-01)

- Before testing coexistence, the board's full 8 MB flash was saved at
  `device-backups/cardputer-adv-2026-12-01-pre-coexist-full-8MB.bin` (ignored
  by Git) and its SHA-256 was verified.
- AxD build `fe02853dbb05_aa4729410b45` started Wi-Fi + BLE successfully in
  two Solo Wardrive runs. Serial output showed repeated handoffs between Wi-Fi
  and BLE scan windows. Stop reported **835 raw BLE callback hits** in the
  first run and **382** in the second.
- The SD card remained mounted. USB health at the end reported **41,396 bytes**
  minimum free internal heap. GPS was `SEARCHING`, so zero geotagged CSV rows
  were expected; the raw BLE counts demonstrate reception without a GPS fix.
- The previous 20 KB NVS partition was restored from the pre-coexistence backup
  after the full-image flash. The partition tables matched byte for byte;
  esptool verified the write, and the updated build booted with SD mounted.

This remains an **experimental port**. Display orientation and physical key
navigation are awaiting a visual check. Optional Grove GPS and the phone
bridge have not been tested on this board. Keep the original firmware backup
for recovery.

## Recovery

To roll back the 2026-12-01 coexistence update while keeping the preceding
AxD firmware and settings, replace `PORT` with the board's USB serial port:

```sh
esptool --chip esp32s3 --port PORT write-flash 0x0 \
  device-backups/cardputer-adv-2026-12-01-pre-coexist-full-8MB.bin
```

To return to the pre-AxD state, use the original full-flash backup instead.
This also restores its original settings and files:

```sh
esptool --chip esp32s3 --port PORT write-flash 0x0 \
  device-backups/cardputer-adv-2026-11-29-pre-axd-full-8MB.bin
```

Sources: [M5Stack Cardputer-Adv hardware page][hardware],
[M5Cardputer Arduino setup][arduino], and
[M5Cardputer keyboard API][keyboard].

[hardware]: https://docs.m5stack.com/en/core/Cardputer-Adv
[arduino]: https://docs.m5stack.com/en/arduino/m5cardputer/program
[keyboard]: https://docs.m5stack.com/en/arduino/m5cardputer/keyboard
