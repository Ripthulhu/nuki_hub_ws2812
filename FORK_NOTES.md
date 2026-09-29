# Nuki Hub WS2812 and Dual OLED Fork

Target: ESP32-S3 N16R8 with octal PSRAM, one configurable WS2812 and two SSD1306
128x32 panels on separate I2C buses. Top: opener. Bottom: lock. Both rotated 180 degrees.

## Source and Upstream Strategy

Feature source is committed directly on `ws2812-status-led`. GitHub Actions
builds it directly. **Do not apply `patches/ws2812-status-led/*.patch`**:
001-022 are historical records for the 9.15 base, already present in the sources.

The 2026-09-30 merge incorporates upstream 9.18 at
`e0aa97aab3974835d6f7b9d113cfaef9a28f8d2e`, 39 commits after the original
`f7c080fa902b10f8224a548e3e1ea8486c83f0af` base. Its BLE submodule is pinned to
`a576a19b1bde0c9f8a4b4cb070756ba07b148163`.

Remotes:
- `origin`: https://github.com/Ripthulhu/nuki_hub_ws2812.git
- `upstream`: https://github.com/technyon/nuki_hub.git

Keep the fork's master aligned with upstream. From a clean working tree, merge
updates into the feature branch without rewriting published history:

```sh
git switch ws2812-status-led
git fetch upstream
git merge --no-ff upstream/master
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
Upstream's new door-sensor roles use 28-31 in this fork. Stock upstream 9.18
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

## Build and OTA

```sh
make deps
make updater_esp32-s3-oct
make esp32-s3-oct
```

Application: `release/esp32s3oct/nuki_hub_esp32s3oct.bin`.
Updater: `release/esp32s3oct/nuki_hub_updater_esp32s3oct.bin`.

The partition layout remains app0=0x260000 bytes, updater app1=0x140000 bytes.
CI reads both budgets from partitions.csv and checks both binaries. Having 16 MB
flash does not enlarge the existing OTA slots automatically.

Generated output and local tool environments stay uncommitted. Use this fork's
artifacts: stock upstream OTA download links do not include the custom features.

## GitHub Actions

`.github/workflows/ws2812-s3-oct.yml` runs on pushes to ws2812-status-led and
ws2812-*, and PRs targeting master. It initializes submodules, runs compatibility
checks, builds updater and application, checks both partition budgets and uploads
the release folder. It never flashes a device and needs no repository secrets.

The manual Run workflow button requires the workflow on the default branch;
push-triggered builds do not.
