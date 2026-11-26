"""Register MQTT BLE observations with Home Assistant's Bluetooth integration."""

from contextlib import ExitStack

from homeassistant.components import bluetooth, mqtt
from homeassistant.config_entries import ConfigEntry
from homeassistant.const import CONF_MAC
from homeassistant.core import HomeAssistant, callback
from homeassistant.exceptions import ConfigEntryNotReady

from .advertisements import decode_batch

DOMAIN = "nuki_hub_ble"


class NukiHubScanner(bluetooth.BaseHaRemoteScanner):
    """Advertisement-only Bluetooth scanner backed by Nuki Hub."""

    @callback
    def receive(self, message: mqtt.ReceiveMessage) -> None:
        if message.retain or not isinstance(message.payload, bytes):
            return
        received = bluetooth.MONOTONIC_TIME()
        for address, rssi, age_ms, raw in decode_batch(message.payload):
            self._async_on_raw_advertisement(
                address, rssi, raw, {"source": self.source}, received - age_ms / 1000
            )


async def async_setup_entry(hass: HomeAssistant, entry: ConfigEntry) -> bool:
    """Subscribe and expose the receiver as an assignable Bluetooth scanner."""
    if not await mqtt.async_wait_for_mqtt_client(hass):
        raise ConfigEntryNotReady("Waiting for the Home Assistant MQTT broker")
    address = entry.data[CONF_MAC]
    scanner = NukiHubScanner(address, entry.title)
    with ExitStack() as cleanup:
        cleanup.callback(
            bluetooth.async_register_scanner(
                hass,
                scanner,
                source_domain=DOMAIN,
                source_model="Nuki Hub BLE Receiver",
                source_config_entry_id=entry.entry_id,
            )
        )
        cleanup.callback(scanner.async_setup())
        cleanup.callback(
            await mqtt.async_subscribe(
                hass, f"nukihub/ble/{address}/v1", scanner.receive, qos=0, encoding=None
            )
        )
        entry.async_on_unload(cleanup.pop_all().close)
    return True


async def async_unload_entry(hass: HomeAssistant, entry: ConfigEntry) -> bool:
    """Let Home Assistant release the subscription and scanner together."""
    return True


async def async_remove_entry(hass: HomeAssistant, entry: ConfigEntry) -> None:
    """Delete the removed receiver's Bluetooth history and registry entry."""
    bluetooth.async_remove_scanner(hass, entry.data[CONF_MAC])
