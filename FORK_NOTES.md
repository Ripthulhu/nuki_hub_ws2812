# Nuki Hub WS2812 and Dual OLED Fork

Target: ESP32-S3 N16R8 with octal PSRAM, one configurable WS2812 and two SSD1306
128x32 panels on separate I2C buses. Top: opener. Bottom: lock. Both rotated 180 degrees.

## Source and Upstream Strategy

Feature source is committed directly on `ws2812-status-led`. GitHub Actions
builds it directly. **Do not apply `patches/ws2812-status-led/*.patch`**:
001-022 are historical records for the 9.15 base, already present in the sources.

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

## Bermuda BLE receiver

The hub can share its existing passive scan with Home Assistant over MQTT.
Enable **BLE advertisement forwarding over MQTT** under **Advanced Configuration**
and reboot. The hub needs its MQTT connection and at least one enabled Nuki
device. Copy the **BLE scanner address** from that page.

Install the repository's `custom_components/nuki_hub_ble` in Home Assistant's
`config/custom_components` directory and restart Home Assistant. Add **Nuki Hub
BLE Receiver**, enter the scanner address and choose a name such as **Front Door
BLE**. Assign the matching scanner in Home Assistant's **Bluetooth** integration
to the front-door area. Assign the separate ESPHome proxy to **Living Room**,
then select your beacon in Bermuda and observe its area while moving between them.
Use an iBeacon or configure Home Assistant's Private BLE Device integration for
supported phones that rotate their address.

The receiver sends nearby legacy advertisements to your existing broker on
`nukihub/ble/<SCANNER-ADDRESS>/v1` at QoS 0 without retention. Allow the hub to
publish and Home Assistant to subscribe to that topic if your broker uses ACLs.
The receiver reports up to 24 distinct addresses per half-second, keeps
the latest sample per address, and skips busy MQTT queues. Tracking can miss
packets while Nuki establishes connections or in crowded RF environments.
Use this for presence and area automations that tolerate occasional stale data.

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

Generated output and local tool environments stay uncommitted. Use this fork's
artifacts: stock upstream OTA download links do not include the custom features.
For a manual upgrade from 9.18, upload the fork's 10.00 updater first. When its
update page appears, upload the fork's 10.00 main image.

## GitHub Actions

`.github/workflows/ws2812-s3-oct.yml` runs on pushes to ws2812-status-led and
ws2812-*, and PRs targeting master. It initializes submodules, runs compatibility
checks, builds updater and application, checks both partition budgets and uploads
the release folder. It never flashes a device and needs no repository secrets.

The manual Run workflow button requires the workflow on the default branch;
push-triggered builds do not.
