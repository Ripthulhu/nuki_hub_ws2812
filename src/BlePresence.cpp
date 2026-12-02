#include "BlePresence.h"
#include <Preferences.h>
#include <esp_timer.h>
#include "EspMillis.h"
#include "Config.h"
#include "PreferencesKeys.h"

#include <NimBLEAdvertisedDevice.h>
#include <cstring>
#include <esp_mac.h>
#include <new>
#include <sodium.h>

BlePresence::BlePresence(const uint8_t* key, const char* mac) : _proxy(key, mac, NUKI_HUB_HW) {}

BlePresence* BlePresence::create(Preferences* preferences)
{
    if(!preferences->getBool(preference_esphome_proxy_enabled, false) || sodium_init() < 0) return nullptr;
    uint8_t key[EspHomeProxy::KeySize];
    const String mac = scannerAddress();
    BlePresence* proxy = nullptr;
    if(mac.length() != 0 && preferences->getBytes(preference_esphome_proxy_key, key, sizeof(key)) == sizeof(key))
        proxy = new(std::nothrow) BlePresence(key, mac.c_str());
    sodium_memzero(key, sizeof(key));
    return proxy;
}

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
    if(payload.size() > EspHomeProxy::PayloadSize || rssi < -127 || rssi > 20) return;

    Advertisement sample{};
    const uint8_t* address = device->getAddress().getVal();
    for(int i = 5; i >= 0; --i) sample.address = (sample.address << 8) | address[i];
    sample.addressType = device->getAddressType();
    sample.rssi = rssi;
    sample.size = payload.size();
    if(sample.size) memcpy(sample.data, payload.data(), sample.size);
    sample.received = espMillis();

    portENTER_CRITICAL(&_mux);
    size_t slot = 0;
    while(slot < _count && (_observations[slot].address != sample.address ||
                            _observations[slot].addressType != sample.addressType ||
                            _observations[slot].size != sample.size ||
                            memcmp(_observations[slot].data, sample.data, sample.size) != 0))
        ++slot;
    if(slot == _count)
    {
        slot = _nextSlot;
        _nextSlot = (_nextSlot + 1) % EspHomeProxy::Capacity;
        if(_count < EspHomeProxy::Capacity) ++_count;
    }
    _observations[slot] = sample;
    portEXIT_CRITICAL(&_mux);
}

void BlePresence::update(bool online)
{
    const int64_t now = espMillis();
    _proxy.update(online, now);
    if(now < _nextPublish) return;
    _nextPublish = now + 250;
    if(!_proxy.readyToPublish()) return;

    Advertisement batch[EspHomeProxy::Capacity];
    _proxy.publish(batch, takeAdvertisements(batch, now));
}

size_t BlePresence::takeAdvertisements(Advertisement (&batch)[EspHomeProxy::Capacity], int64_t now)
{
    size_t used = 0;
    portENTER_CRITICAL(&_mux);
    for(size_t i = 0; i < _count; ++i)
    {
        const auto& sample = _observations[i];
        if(now - sample.received <= 1000) batch[used++] = sample;
    }
    _count = _nextSlot = 0;
    portEXIT_CRITICAL(&_mux);

    return used;
}
