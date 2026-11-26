"""Source-level compatibility checks. Not a firmware or hardware test."""
import csv
import hashlib
import re
import runpy
import tempfile
from pathlib import Path
from types import SimpleNamespace

root = Path(__file__).resolve().parents[1]


def enum_values(path, name):
    text = (root / path).read_text(encoding="utf-8")
    body = re.search(r"enum class " + name + r"[^\{]*\{([^}]+)\}", text).group(1)
    body = re.sub(r"//[^\n]*", "", body)
    result = {}
    value = -1
    for item in body.split(","):
        item = item.strip()
        if not item:
            continue
        parts = item.split("=")
        value = int(parts[1].strip(), 0) if len(parts) == 2 else value + 1
        result[parts[0].strip()] = value
    return result


roles = enum_values("src/Gpio.h", "PinRole")
legacy = """Disabled InputLock InputUnlock InputUnlatch InputLockNgo InputLockNgoUnlatch
InputElectricStrikeActuation InputActivateRTO InputActivateCM InputDeactivateRtoCm
InputDeactivateRTO InputDeactivateCM OutputHighLocked OutputHighUnlocked OutputHighMotorBlocked
OutputHighRtoActive OutputHighCmActive OutputHighRtoOrCmActive GeneralOutput GeneralInputPullDown
GeneralInputPullUp Ethernet OutputHighMqttConnected OutputHighNetworkConnected
OutputHighBluetoothCommError OutputHighBluetoothComm Ws2812Data Ssd1306I2c""".split()
for value, name in enumerate(legacy):
    assert roles[name] == value, f"Persisted GPIO role changed: {name}"
assert len(set(roles.values())) == len(roles), "GPIO roles must be unique"
assert roles["DoorSensorDoorOpenOnConnected"] == 28
assert roles["OutputHighDoorClosed"] == 31

effects = enum_values("src/Ws2812StatusLed.h", "Ws2812Effect")
assert effects["LegacyRainbowFast"] == 24, "Keep the retired effect's saved ID reserved"
assert effects["BreathSolidWhite"] == 42

web = (root / "src/WebCfgServerGpio.cpp").read_text(encoding="utf-8")
handler = web.split("bool WebCfgServer::processGpioArgs(", 1)[1].split("WebCfgServer::getGpioOptions(", 1)[0]
for key in ("RETGPIO", "SSDENA", "SSD2ENA"):
    assert f'isParameterTrue(request, "{key}")' in handler, f"Checkbox duplicates not handled: {key}"
for key in ("WSBRIGHT", "WSBR", "WSFX", "WSTEST", "SSDTEST", "SSDSDA", "SSDSCL", "SSDADDR",
            "SSD2SDA", "SSD2SCL", "SSD2ADDR", "SSDCLK"):
    assert f'"{key}"' in handler, f"Missing fork setting: {key}"
assert "_gpio->availablePins()" in handler
assert "std::find(roles.begin(), roles.end(), role)" in handler
assert handler.index("validAccessoryPins(") < handler.index("_preferences->put")

config = (root / "src/Config.h").read_text(encoding="utf-8")
ota = (root / "src/WebCfgServerOta.cpp").read_text(encoding="utf-8").split("WebCfgServer::processUpdate(", 1)[1]
network = (root / "src/NukiNetwork.cpp").read_text(encoding="utf-8")
assert "#define NUKI_HUB_STOCK_OTA_ENABLED false" in config
assert ota.index("if(!NUKI_HUB_STOCK_OTA_ENABLED)") < ota.index("_preferences->putString")
assert "NUKI_HUB_STOCK_OTA_ENABLED && comparePrefixedPath(topic, mqtt_topic_update)" in network
main = (root / "src/main.cpp").read_text(encoding="utf-8")
net_task = main.split("void processNetworkTask(", 1)[1].split("static void bleProxyTask(", 1)[0]
proxy_task = main.split("static void bleProxyTask(", 1)[1].split("void networkTask(", 1)[0]
assert "blePresence->update(" not in net_task
assert "blePresence->update(" in proxy_task and "mqtt" not in proxy_task.lower()
assert 'xTaskCreate(bleProxyTask, "ble-proxy"' in main
restore = (root / "src/ImportExport.cpp").read_text(encoding="utf-8").split("ImportExport::importJson(", 1)[1]
assert restore.index("!parsePairing(lockFields, lock)") < restore.index("_preferences->put")

for path in (root / "src").rglob("*"):
    if path.suffix in (".cpp", ".h", ".yml"):
        assert not re.search(r"^(<<<<<<<|=======|>>>>>>>)", path.read_text(encoding="utf-8"), re.M), path

rows = csv.reader(line for line in (root / "partitions.csv").read_text().splitlines()
                  if line.strip() and not line.lstrip().startswith("#"))
slots = {row[2].strip(): int(row[4].strip(), 0) for row in rows if row[1].strip() == "app"}
assert slots == {"ota_0": 0x260000, "ota_1": 0x140000}, "Review OTA layout before migrating existing devices"
print("PASS: saved GPIO/effect IDs, settings-handler contracts, conflict markers and OTA layout")

with tempfile.TemporaryDirectory(prefix="nuki-package-check-") as folder:
    project = Path(folder)
    release = project / "release"
    updater = project / "updater/release/esp32s3oct/updater.bin"
    updater.parent.mkdir(parents=True)
    updater.write_bytes(b"updater-image")
    class Environment(dict):
        def GetProjectOption(self, key):
            return str(release)
        def AddPostAction(self, *args):
            pass
    env = Environment(BOARD="nuki-esp32-s3-oct", BOARD_MCU="esp32s3", PROJECT_DIR=str(project))
    script = runpy.run_path(str(root / "pio_package_post.py"), init_globals={"Import": lambda _: None, "env": env})
    for suffix, contents in ((".elf", b"debug-symbols"), (".bin", b"main-image")):
        firmware = project / ("firmware" + suffix)
        firmware.write_bytes(contents)
        script["copy_files"]([], [SimpleNamespace(get_abspath=lambda: str(firmware))], env)
        assert (release / ("esp32s3oct/nuki_hub_esp32s3oct" + suffix)).read_bytes() == contents
    assert (release / "esp32s3oct/nuki_hub_updater_esp32s3oct.bin").read_bytes() == b"updater-image"
    assert not (release / "esp32s3oct/nuki_hub_updater_esp32s3oct.elf").exists()
    manifest = runpy.run_path(str(root / "scripts/ota_manifest.py"))["write_manifest"]
    pair = release / "esp32s3oct"
    revision = "a" * 40
    result = manifest(pair, revision, root / "partitions.csv")
    assert result["git_revision"] == revision
    assert result["images"]["nuki_hub_esp32s3oct.bin"]["sha256"] == hashlib.sha256(b"main-image").hexdigest()
    assert result["images"]["nuki_hub_updater_esp32s3oct.bin"]["sha256"] == hashlib.sha256(b"updater-image").hexdigest()
    assert (pair / "ota-manifest.json").is_file()
print("PASS: application and updater artifact packaging")
