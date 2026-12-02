#include "EspHomeProxy.h"
#include "BlePresence.h"
#include <sodium.h>
#include <chrono>
#include <cstring>
#include <memory>
#include <thread>

int main()
{
    if(sodium_init() < 0) return 1;
    uint8_t key[EspHomeProxy::KeySize];
    if(!EspHomeProxy::decodeKey("AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=", key) ||
       EspHomeProxy::decodeKey("not-a-key", key)) return 1;
    EspHomeProxy server(key, "02:00:00:00:10:01", "ESP32-S3");
    Preferences preferences{key};
    std::unique_ptr<BlePresence> scanner(BlePresence::create(&preferences));
    sodium_memzero(key, sizeof(key));
    if(!scanner) return 1;
    const uint8_t beacon[] = {0x1a, 0xff, 0x4c, 0x00, 0x02, 0x15, 0x00, 0x11, 0x22,
                              0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb,
                              0xcc, 0xdd, 0xee, 0xff, 0x00, 0x01, 0x00, 0x02, 0xc5};
    EspHomeProxy::Advertisement batch[EspHomeProxy::Capacity]{};
    NimBLEAdvertisedDevice advertisement;
    int64_t last = 0;
    int64_t clockOffset = 0;
    const auto start = std::chrono::steady_clock::now();
    for(;;)
    {
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count() + clockOffset;
        server.update(true, now);
        if(server.readyToPublish() && now - last >= 250)
        {
            last = now;
            advertisement.payload.assign(beacon, beacon + sizeof(beacon));
            testTime = now - 1500;
            advertisement.setAddress(0xc01020305000);
            scanner->onResult(&advertisement);
            testTime = now;
            for(size_t i = 0; i < EspHomeProxy::Capacity - 2; ++i)
            {
                advertisement.setAddress(0xc01020304000 + i);
                advertisement.payload[24] = i;
                advertisement.rssi = -62;
                scanner->onResult(&advertisement);
            }
            advertisement.setAddress(0xc01020304000);
            advertisement.payload[24] = 0;
            advertisement.rssi = -61;
            scanner->onResult(&advertisement);
            advertisement.rssi = -62;
            scanner->onResult(&advertisement);
            advertisement.payload = {0x02, 0x01, 0x06};
            scanner->onResult(&advertisement);
            server.publish(batch, scanner->takeAdvertisements(batch, now));
            // Exercise the first server keepalive without a minute-long test.
            clockOffset = 61000;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
