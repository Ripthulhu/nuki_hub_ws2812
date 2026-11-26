"""Register a Nuki Hub receiver by the address shown in its web UI."""

import re

import voluptuous as vol

from homeassistant.config_entries import ConfigFlow
from homeassistant.const import CONF_MAC, CONF_NAME


class NukiHubBleConfigFlow(ConfigFlow, domain="nuki_hub_ble"):
    """Set up a receiver using the existing MQTT broker."""

    async def async_step_user(self, user_input=None):
        errors = {}
        if user_input is not None:
            address = user_input[CONF_MAC].strip().upper()
            if re.fullmatch(r"(?:[0-9A-F]{2}:){5}[0-9A-F]{2}", address):
                await self.async_set_unique_id(address)
                self._abort_if_unique_id_configured()
                return self.async_create_entry(
                    title=user_input[CONF_NAME].strip() or "Nuki Hub BLE",
                    data={CONF_MAC: address},
                )
            errors[CONF_MAC] = "invalid_mac"
        return self.async_show_form(
            step_id="user",
            data_schema=vol.Schema(
                {
                    vol.Required(CONF_NAME, default="Nuki Hub BLE"): str,
                    vol.Required(CONF_MAC): str,
                }
            ),
            errors=errors,
        )
