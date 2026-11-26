#pragma once

#include <Arduino.h>
#include <BleInterfaces.h>
#include <freertos/FreeRTOS.h>

class NetworkDevice;

class BlePresence : public BleScanner::Subscriber
{
public:
    static String scannerAddress();
    void onResult(const NimBLEAdvertisedDevice* device) override;
    void publish(NetworkDevice& network);

private:
    static constexpr size_t Capacity = 24;
    static constexpr size_t PayloadSize = 31;
    static constexpr size_t HeaderSize = 10;

    struct Observation
    {
        uint8_t address[6];
        int8_t rssi;
        uint8_t size;
        uint8_t data[PayloadSize];
        int64_t received;
    };

    portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
    Observation _observations[Capacity]{};
    size_t _count = 0;
    size_t _nextSlot = 0;
    int64_t _nextPublish = 0;
    uint8_t _packet[Capacity * (HeaderSize + PayloadSize)];
};
