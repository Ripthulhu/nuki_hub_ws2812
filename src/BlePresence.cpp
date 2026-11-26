#include "BlePresence.h"
#include <esp_timer.h>
#include "EspMillis.h"
#include "networkDevices/NetworkDevice.h"

#include <NimBLEAdvertisedDevice.h>
#include <cstring>
#include <esp_mac.h>

String BlePresence::scannerAddress()
{
    uint8_t mac[6];
    if(esp_read_mac(mac, ESP_MAC_EFUSE_FACTORY) != ESP_OK) return {};
    char address[18];
    snprintf(address, sizeof(address), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return String(address);
}

void BlePresence::onResult(const NimBLEAdvertisedDevice* device)
{
    const auto& payload = device->getPayload();
    const int rssi = device->getRSSI();
    // shortcut: legacy advertisements only, expand if a tracked device needs extended payloads.
    if(payload.size() > PayloadSize || rssi < -127 || rssi > 20) return;

    Observation sample{};
    const uint8_t* address = device->getAddress().getVal();
    for(size_t i = 0; i < sizeof(sample.address); ++i)
        sample.address[i] = address[sizeof(sample.address) - 1 - i];
    sample.rssi = rssi;
    sample.size = payload.size();
    if(sample.size) memcpy(sample.data, payload.data(), sample.size);
    sample.received = espMillis();

    portENTER_CRITICAL(&_mux);
    size_t slot = 0;
    while(slot < _count && memcmp(_observations[slot].address, sample.address, sizeof(sample.address)) != 0)
        ++slot;
    if(slot == _count)
    {
        slot = _nextSlot;
        _nextSlot = (_nextSlot + 1) % Capacity;
        if(_count < Capacity) ++_count;
    }
    _observations[slot] = sample;
    portEXIT_CRITICAL(&_mux);
}

void BlePresence::publish(NetworkDevice& network)
{
    const int64_t now = espMillis();
    if(now < _nextPublish) return;
    _nextPublish = now + 500;
    // A busy or disconnected broker should never build up tracking traffic.
    if(!network.mqttConnected() || network.mqttQueueSize() != 0) return;

    size_t used = 0;
    portENTER_CRITICAL(&_mux);
    for(size_t i = 0; i < _count; ++i)
    {
        const auto& sample = _observations[i];
        const int64_t age = now > sample.received ? now - sample.received : 0;
        if(age > 2000) continue;
        memcpy(_packet + used, sample.address, sizeof(sample.address));
        used += sizeof(sample.address);
        _packet[used++] = static_cast<uint8_t>(sample.rssi);
        _packet[used++] = age & 0xff;
        _packet[used++] = age >> 8;
        _packet[used++] = sample.size;
        memcpy(_packet + used, sample.data, sample.size);
        used += sample.size;
    }
    _count = _nextSlot = 0;
    portEXIT_CRITICAL(&_mux);

    if(used)
    {
        const String address = scannerAddress();
        if(address.length() != 0)
        {
            const String topic = "nukihub/ble/" + address + "/v1";
            network.mqttPublish(topic.c_str(), 0, false, _packet, used);
        }
    }
}
