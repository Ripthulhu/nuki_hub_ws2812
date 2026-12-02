"""Run the real Noise server against Home Assistant's ESPHome API client."""

import argparse
import asyncio
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
KEY = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="


def build_peer(path):
    noise = ROOT / "components/nuki_noise/noise-c"
    if not (noise / "include/noise/protocol.h").exists():
        raise SystemExit("Initialize the Noise-C submodule first")
    cflags = shlex.split(os.environ.get("SODIUM_CFLAGS") or subprocess.check_output(
        ["pkg-config", "--cflags", "libsodium"], text=True).strip())
    libs = shlex.split(os.environ.get("SODIUM_LIBS") or subprocess.check_output(
        ["pkg-config", "--libs", "libsodium"], text=True).strip())
    includes = ["-I", str(noise / "include"), "-I", str(noise / "src"), *cflags]
    sources = sorted((noise / "src/protocol").glob("*.c")) + sorted((noise / "src/backend/sodium").glob("*.c"))
    with tempfile.TemporaryDirectory(prefix="nuki-noise-") as work:
        stubbed = Path(work)
        for name in ("BlePresence.cpp", "BlePresence.h"):
            shutil.copyfile(ROOT / "src" / name, stubbed / name)
        for name in ("Arduino.h", "BleInterfaces.h", "freertos/FreeRTOS.h", "Preferences.h",
                     "esp_timer.h", "EspMillis.h", "Config.h", "PreferencesKeys.h",
                     "NimBLEAdvertisedDevice.h", "esp_mac.h"):
            header = stubbed / name
            header.parent.mkdir(parents=True, exist_ok=True)
            header.touch()
        subprocess.run([
            "gcc", "-O2", *includes, "-DNOISE_USE_PROTOCOL_NAME_TABLE=0", "-DNOISE_USE_FALLBACK=0",
            "-DNOISE_USE_HFS=0", "-DNOISE_USE_CUSTOM_RAND=0", "-c", *map(str, sources),
        ], cwd=work, check=True)
        subprocess.run([
            "g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", *includes,
            "-I", work, "-I", str(ROOT / "src"), "-include", str(ROOT / "test/esphome_proxy_stubs.h"),
            str(ROOT / "src/EspHomeProxy.cpp"), str(ROOT / "test/esphome_proxy_peer.cpp"),
            str(stubbed / "BlePresence.cpp"),
            *map(str, sorted(Path(work).glob("*.o"))), *libs, "-o", str(path),
        ], check=True)


async def check(host):
    from aioesphomeapi import APIClient, BluetoothProxyFeature, InvalidEncryptionKeyAPIError, RequiresEncryptionAPIError
    from aioesphomeapi.api_pb2 import PingRequest

    async def reject(key, error):
        client = APIClient(host, 6053, None, noise_psk=key)
        try:
            await client.connect(log_errors=False)
        except error:
            return
        finally:
            await client.disconnect()
        raise AssertionError("Proxy accepted a client without the correct encryption key")

    await reject(None, RequiresEncryptionAPIError)
    await reject("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=", InvalidEncryptionKeyAPIError)
    for attempt in range(2):
        client = APIClient(host, 6053, None, noise_psk=KEY)
        await client.connect(login=True)
        try:
            device = await client.device_info()
            assert device.name == "nuki-ble-001001"
            assert device.bluetooth_mac_address == "02:00:00:00:10:01"
            assert device.bluetooth_proxy_feature_flags_compat(client.api_version) == (
                BluetoothProxyFeature.PASSIVE_SCAN | BluetoothProxyFeature.RAW_ADVERTISEMENTS
            )
            assert await client.list_entities_services() == ([], [])
            received = asyncio.get_running_loop().create_future()
            ping = asyncio.get_running_loop().create_future()

            def receive_ping(_request):
                if not ping.done():
                    ping.set_result(None)

            remove_ping = client._get_connection().add_message_callback(receive_ping, (PingRequest,))

            def receive(batch):
                if not received.done():
                    received.set_result(batch)

            unsubscribe = client.subscribe_bluetooth_le_raw_advertisements(receive)
            ads = (await asyncio.wait_for(received, 5)).advertisements
            assert len(ads) == 23
            assert (ads[0].address, ads[0].address_type, ads[0].rssi) == (0xC01020304000, 1, -62)
            assert bytes(ads[0].data).hex() == "1aff4c00021500112233445566778899aabbccddeeff00010002c5"
            assert ads[-2].address == 0xC01020304015
            assert ads[-1].address == ads[0].address and bytes(ads[-1].data) == b"\x02\x01\x06"
            if attempt == 0:
                await asyncio.wait_for(ping, 5)
            unsubscribe()
            remove_ping()
        finally:
            await client.disconnect()
    print("PASS: encrypted ESPHome, key rejection, keepalive, reconnect and real BLE collection (deduplication and expiry)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--build", type=Path)
    mode.add_argument("--host")
    args = parser.parse_args()
    if args.build:
        build_peer(args.build.resolve())
    elif args.host:
        asyncio.run(check(args.host))
    else:
        with tempfile.TemporaryDirectory(prefix="nuki-proxy-") as folder:
            binary = Path(folder) / "peer"
            build_peer(binary)
            with subprocess.Popen([binary]) as peer:
                try:
                    time.sleep(0.2)
                    assert peer.poll() is None
                    asyncio.run(check("127.0.0.1"))
                finally:
                    peer.terminate()
