"""Run inside a disposable Home Assistant container alongside the native test peer."""

import asyncio
import logging
from pathlib import Path

from homeassistant import bootstrap, config_entries, loader
from homeassistant.components import bluetooth
from homeassistant.core import HomeAssistant
from homeassistant.helpers import area_registry, device_registry

from check_esphome_proxy import KEY

SCANNER = "02:00:00:00:10:01"
BEACON = "C0:10:20:30:40:00"


async def main():
    with Path("/config/configuration.yaml").open("x", encoding="utf-8") as config:
        config.write("homeassistant: {}\n")
    hass = HomeAssistant("/config")
    loader.async_setup(hass)
    assert await bootstrap.async_from_config_dict({"homeassistant": {}, "logger": {}}, hass) is hass
    await hass.async_start()
    try:
        context = {"source": config_entries.SOURCE_USER}
        flow = hass.config_entries.flow
        result = await flow.async_init("bermuda", context=context)
        if result["type"] == "form":
            result = await flow.async_configure(result["flow_id"], {})
        assert result["type"] == "create_entry", result
        bermuda = result["result"]
        await hass.async_block_till_done()

        result = await flow.async_init("esphome", context=context)
        result = await flow.async_configure(result["flow_id"], {"host": "127.0.0.1", "port": 6053})
        assert result["type"] == "form" and result["step_id"] == "encryption_key", result
        result = await flow.async_configure(result["flow_id"], {"noise_psk": KEY})
        assert result["type"] == "create_entry", result
        esphome = result["result"]
        async with asyncio.timeout(15):
            while bluetooth.async_scanner_by_source(hass, SCANNER) is None:
                await asyncio.sleep(0.2)
        await hass.async_block_till_done()

        async with asyncio.timeout(15):
            while True:
                response = await hass.services.async_call("bermuda", "dump_devices", {},
                                                          blocking=True, return_response=True)
                if any(address.lower() == SCANNER.lower() for address in response):
                    break
                await asyncio.sleep(0.3)

        area = area_registry.async_get(hass).async_create("Front Door")
        devices = device_registry.async_get(hass)
        device, = device_registry.async_entries_for_config_entry(devices, esphome.entry_id)
        devices.async_update_device(device.id, area_id=area.id)
        # A scanner seen before assignment can retain stale area data in Bermuda.
        assert await hass.config_entries.async_reload(bermuda.entry_id)
        await hass.async_block_till_done()

        async with asyncio.timeout(15):
            while True:
                sightings = bluetooth.async_scanner_devices_by_address(hass, BEACON, False)
                response = await hass.services.async_call("bermuda", "dump_devices", {},
                                                          blocking=True, return_response=True)
                records = response.get("00112233445566778899aabbccddeeff_1_2", {}).get("adverts", {})
                if any(s.scanner.source == SCANNER and s.advertisement.rssi == -62 for s in sightings) and any(
                        adv["area_name"] == "Front Door" and adv["rssi"] == -62 for adv in records.values()):
                    break
                await asyncio.sleep(0.3)

        await hass.config_entries.async_remove(esphome.entry_id)
        await hass.async_block_till_done()
        assert bluetooth.async_scanner_by_source(hass, SCANNER) is None
        print("PASS: live Bermuda area assignment and reload, iBeacon via ESPHome, and scanner removal")
    finally:
        await hass.async_stop()


logging.basicConfig(level=logging.WARNING)
asyncio.run(main())
