#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using String = std::string;
inline int64_t testTime = 0;
inline int64_t espMillis() { return testTime; }
constexpr int ESP_MAC_EFUSE_FACTORY = 0, ESP_OK = 0;
constexpr auto NUKI_HUB_HW = "ESP32-S3";
constexpr auto preference_esphome_proxy_enabled = "espProxy";
constexpr auto preference_esphome_proxy_key = "espProxyKey";

inline int esp_read_mac(uint8_t* dest, int)
{
    constexpr uint8_t mac[] = {2, 0, 0, 0, 0x10, 1};
    memcpy(dest, mac, sizeof(mac));
    return ESP_OK;
}

struct Preferences
{
    const uint8_t* bytes;
    bool getBool(const char*, bool) const { return true; }
    size_t getBytes(const char*, void* output, size_t size) const
    {
        memcpy(output, bytes, size);
        return size;
    }
};

struct NimBLEAdvertisedDevice
{
    uint8_t address[6]{};
    int rssi = -50;
    std::vector<uint8_t> payload;
    void setAddress(uint64_t mac)
    {
        for(auto& byte : address) { byte = mac & 0xff; mac >>= 8; }
    }
    const std::vector<uint8_t>& getPayload() const { return payload; }
    int getRSSI() const { return rssi; }
    const NimBLEAdvertisedDevice& getAddress() const { return *this; }
    const uint8_t* getVal() const { return address; }
    uint8_t getAddressType() const { return 1; }
};

namespace BleScanner
{
struct Subscriber
{
    virtual ~Subscriber() = default;
    virtual void onResult(const NimBLEAdvertisedDevice*) = 0;
};
}

using portMUX_TYPE = bool;
constexpr bool portMUX_INITIALIZER_UNLOCKED = false;
inline void portENTER_CRITICAL(bool* held) { assert(!*held); *held = true; }
inline void portEXIT_CRITICAL(bool* held) { assert(*held); *held = false; }
