"""Verify the MQTT wire format without requiring a Home Assistant install."""

import runpy
import struct
from pathlib import Path

root = Path(__file__).resolve().parents[1]
decode_batch = runpy.run_path(
    str(root / "custom_components/nuki_hub_ble/advertisements.py")
)["decode_batch"]

mac = bytes.fromhex("020102030405")
ibeacon = bytes.fromhex("1aff4c00021500112233445566778899aabbccddeeff00010002c5")
first = struct.pack("<6sbHB", mac, -62, 713, len(ibeacon)) + ibeacon
second = struct.pack("<6sbHB", mac[::-1], -72, 5, 0)
assert decode_batch(second + first) == [
    ("02:01:02:03:04:05", -62, 713, ibeacon),
    ("05:04:03:02:01:02", -72, 5, b""),
]
assert decode_batch(first[:-1]) == []
assert decode_batch(first + second[:8]) == []
assert decode_batch(struct.pack("<6sbHB", mac, -62, 2001, 0)) == []
assert decode_batch(struct.pack("<6sbHB", mac, 127, 0, 0)) == []
assert decode_batch(struct.pack("<6sbHB", mac, -62, 0, 32) + bytes(32)) == []
assert len(decode_batch(second * 24)) == 24
assert decode_batch(second * 25) == []
print("PASS: BLE wire format, timing, iBeacon payload and malformed-batch rejection")
