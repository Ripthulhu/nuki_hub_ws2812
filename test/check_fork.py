"""Source-level compatibility checks. Not a firmware or hardware test."""
import csv
import re
from pathlib import Path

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

web = (root / "src/WebCfgServer.cpp").read_text(encoding="utf-8")
handler = web.split("void WebCfgServer::processGpioArgs(", 1)[1].split("esp_err_t WebCfgServer::", 1)[0]
for key in ("RETGPIO", "SSDENA", "SSD2ENA"):
    assert f'isParameterTrue(request, "{key}")' in handler, f"Checkbox duplicates not handled: {key}"
for key in ("WSBRIGHT", "WSBR", "WSFX", "WSTEST", "SSDTEST", "SSDSDA", "SSDSCL", "SSDADDR",
            "SSD2SDA", "SSD2SCL", "SSD2ADDR", "SSDCLK"):
    assert f'"{key}"' in handler, f"Missing fork setting: {key}"
assert "_gpio->availablePins()" in handler
assert "std::find(roles.begin(), roles.end(), role)" in handler

for path in (root / "src").rglob("*"):
    if path.suffix in (".cpp", ".h", ".yml"):
        assert not re.search(r"^(<<<<<<<|=======|>>>>>>>)", path.read_text(encoding="utf-8"), re.M), path

rows = csv.reader(line for line in (root / "partitions.csv").read_text().splitlines()
                  if line.strip() and not line.lstrip().startswith("#"))
slots = {row[2].strip(): int(row[4].strip(), 0) for row in rows if row[1].strip() == "app"}
assert slots == {"ota_0": 0x260000, "ota_1": 0x140000}, "Review OTA layout before migrating existing devices"
print("PASS: saved GPIO/effect IDs, settings-handler contracts, conflict markers and OTA layout")
