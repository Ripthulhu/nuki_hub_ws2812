# Nuki Hub WS2812 and Dual OLED Fork

Target: ESP32-S3 N16R8 with octal PSRAM, one configurable WS2812 and two SSD1306
128x32 panels on separate I2C buses. Top: opener. Bottom: lock. Both rotated 180 degrees.

## Source and Upstream Strategy

Feature source is committed directly on `ws2812-status-led`. GitHub Actions
builds it directly. The old 9.15 patch archive is preserved in Git history.

The fork includes upstream release 10.00 at
`574eb27d1e1a0c2eae5b46ea865d5193a2b111bf`, including 95 upstream commits
since the 9.18 merge. The release pins NukiBleEsp32 to
`f22172efebef982e3cb3ef7733c42d6478b8846d`.

Remotes:
- `origin`: https://github.com/Ripthulhu/nuki_hub_ws2812.git
- `upstream`: https://github.com/technyon/nuki_hub.git

Keep the fork's master aligned with upstream. From a clean working tree, merge
the desired upstream release tag into the feature branch:

```sh
git switch ws2812-status-led
git fetch upstream --tags
git merge --no-ff 10.00
git submodule update --init --recursive
python3 test/check_fork.py
python3 test/check_gpio_runtime.py
python3 test/check_oled.py
python3 test/check_esphome_proxy.py
```

Resolve conflicts without removing preference keys, GPIO roles, display callbacks
or LED triggers. Review and build before pushing. The host runtime check needs
g++; the OLED pixel verifier also uses Node.js without npm dependencies. On
Windows run these host checks with Python inside WSL.

## Saved Settings Compatibility

GPIO IDs 0-27 retain their meanings: Ws2812Data stays 26 and Ssd1306I2c stays 27.
The door-sensor roles use 28-31 in this fork. Stock upstream
configuration exports use different IDs for those new roles; do not blindly
import their GPIO assignments. The retired fast-rainbow effect keeps its ID reserved.

Each enabled OLED needs its own SDA and SCL pins, separate from the NeoPixel,
other configured GPIO roles, and reserved board pins. If the hub boots with a
conflicting assignment from an older configuration, it leaves the accessories
off until you correct the GPIO settings and reboot.

## Dual OLED Renderer

Both panels show slices of one projected wave surface, with a six-pixel virtual
gap for the physical bezel. `SSD1306_BEZEL_PIXELS` can calibrate that gap at build
time. Idle text drifts slowly; this distributes wear but cannot prevent burn-in.
Lock, unlock, unlatch, RTO and CM transitions last 7.6 seconds; the doorbell
sequence lasts 15 seconds. Current status stays visible throughout.

The GPIO page offers 100 kHz, 400 kHz and 1 MHz display clocks. The existing
1 MHz default is preserved, but it is an SSD1306 overclock, not a guaranteed
hardware capability. Transfer errors fall back to 400 kHz and retry the failed
panel after five seconds while the healthy panel continues.

The default frame interval is 17 ms at 1 MHz (58.8 fps ceiling), at least 33 ms
at 400 kHz, and lengthens when measured rendering/transfers take longer. Logs
report successful frames per ten seconds and maximum frame cost. Desktop
captures prove layout and behavior, not on-device performance. Verify the OLED
task stack high-water mark and actual frame cadence on hardware before release.

GPIO interrupt callbacks are deferred to the network loop. Only a flag is touched
inside an ESP-IDF critical section; display and LED updates have separate tasks.
Native synchronization reference:
https://docs.espressif.com/projects/esp-idf/en/v5.1.3/esp32/api-reference/system/freertos_idf.html#critical-sections

## ESPHome BLE Proxy

Generate a unique key with `openssl rand -base64 32`. In Nuki Hub's **Advanced
Configuration**, enter it in **ESPHome encryption key**, enable **ESPHome BLE
proxy**, and save and reboot. Keep the key in a password manager: the hub does
not display it or include it in settings backups.

In Home Assistant, add **ESPHome** using the hub's IPv4 address and port **6053**.
Enter the same key when prompted. Assign the ESPHome device to an area and use
the scanner in Bermuda like any other ESPHome proxy. No custom receiver, MQTT
topic, or Home Assistant restart is needed. If a separate Bluetooth scanner
device appears, assign it to the same area. If Bermuda sees fresh readings
but still gives them no area, reload only **Bermuda** in Devices & Services once
and repeat the walk test. This clears cached room data from before the assignment.
If migrating an older active Nuki Hub
BLE Receiver entry, remove it before adding the same hub through ESPHome.
The old MQTT forwarding checkbox does not carry over. Keep port 6053 on your LAN.

The proxy is off by default and never opens an unencrypted listener. It uses
the same passive scan as Nuki Hub, forwards only advertisements, and exposes no
Bluetooth connections or lock controls through ESPHome. It sends up to 24
distinct legacy advertisements per 250 ms and discards stale readings. Repeats
of the same address, address type and payload keep the newest signal strength;
different payloads from the same address share the same bounded batch. ESPHome
setup is manual by IP, and one Home Assistant connection is supported per hub.
Tracking can miss packets while Nuki establishes connections or in busy RF
environments.

The proxy host test needs the ESPHome API client (`aioesphomeapi==46.2.0`),
g++, and the system libsodium headers. The Docker-only
`test/esphome_proxy_home_assistant.py` also checks Bermuda end to end using a
disposable HA instance and an already running test peer.

## Local inputs and recovery

Wired inputs are debounced independently of MQTT, at 100 ms intervals. Up to
32 edges can wait for the owner task. Commands older than five seconds are
discarded rather than operating a door after a prolonged outage. Each OLED
shows OFFLINE when its device exhausts its Bluetooth retries, and returns to
the confirmed state on the next successful read.

When exporting pairings, check `pairingWarnings` for any omitted device.
USB restores with `scripts/sendcfg` wait for the hub's acknowledgement;
failed or partial restores do not request a reboot. Review the result before
restarting manually. These acknowledgements require the updated hub firmware.

## Build and OTA

```sh
python3 -m pip install platformio==6.1.19 esptool
make updater_esp32-s3-oct
make esp32-s3-oct
```

Application: `release/esp32s3oct/nuki_hub_esp32s3oct.bin`.
Updater: `release/esp32s3oct/nuki_hub_updater_esp32s3oct.bin`.

The fork workflow uses PlatformIO 6.1.19 to match the pinned ESP32 platform's
SCons version.

The partition layout remains app0=0x260000 bytes, updater app1=0x140000 bytes.
CI reads both budgets from partitions.csv and checks both binaries. Having 16 MB
flash does not enlarge the existing OTA slots automatically.
Keep `ota-manifest.json` with the pair. It records the full Git commit and
each image's SHA-256 and slot margin. CI also puts the short commit ID in the
firmware's Build field.

The original 10.00 ESPHome proxy installed in Hallway and Storage was built
from the source now recorded at `73db5288`. Its application SHA-256 is
`cce8806250db2013702e9a4293252d64127c1e985375a2158839b07e6d722678`.

Generated output and local tool environments stay uncommitted. Built-in stock web
and MQTT updates are disabled because they would replace the fork. Use this
fork's binaries with the manual OTA page.
For a manual upgrade from 9.18, upload the fork's 10.00 updater first. When its
update page appears, upload the fork's 10.00 main image.

## GitHub Actions

`.github/workflows/ws2812-s3-oct.yml` runs on pushes to ws2812-status-led and
ws2812-*, and PRs targeting master. It initializes submodules, runs compatibility
checks, builds updater and application, checks both partition budgets and uploads
the release folder. It never flashes a device and needs no repository secrets.

The manual Run workflow button requires the workflow on the default branch;
push-triggered builds do not.
