#pragma once

#include <Arduino.h>
#include <BleInterfaces.h>
#include <freertos/FreeRTOS.h>
#include "EspHomeProxy.h"

class Preferences;

class BlePresence : public BleScanner::Subscriber
{
public:
    using Advertisement = EspHomeProxy::Advertisement;
    static BlePresence* create(Preferences* preferences);
    static String scannerAddress();
    void onResult(const NimBLEAdvertisedDevice* device) override;
    size_t takeAdvertisements(Advertisement (&batch)[EspHomeProxy::Capacity], int64_t now);
    void update(bool online);

private:
    BlePresence(const uint8_t* key, const char* mac);
    EspHomeProxy _proxy;
    portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
    Advertisement _observations[EspHomeProxy::Capacity]{};
    size_t _count = 0;
    size_t _nextSlot = 0;
    int64_t _nextPublish = 0;
};
