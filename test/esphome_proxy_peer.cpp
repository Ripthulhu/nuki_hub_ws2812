#include "EspHomeProxy.h"
#include <sodium.h>
#include <chrono>
#include <cstring>
#include <thread>

int main()
{
    if(sodium_init() < 0) return 1;
    uint8_t key[EspHomeProxy::KeySize];
    if(!EspHomeProxy::decodeKey("AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=", key) ||
       EspHomeProxy::decodeKey("not-a-key", key)) return 1;
    EspHomeProxy server(key, "02:00:00:00:10:01", "ESP32-S3");
    sodium_memzero(key, sizeof(key));
    const uint8_t beacon[] = {0x1a, 0xff, 0x4c, 0x00, 0x02, 0x15, 0x00, 0x11, 0x22,
                              0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb,
                              0xcc, 0xdd, 0xee, 0xff, 0x00, 0x01, 0x00, 0x02, 0xc5};
    EspHomeProxy::Advertisement batch[EspHomeProxy::Capacity]{};
    for(size_t i = 0; i < EspHomeProxy::Capacity; ++i)
    {
        batch[i].address = 0xc01020304000 + i;
        batch[i].addressType = 1;
        batch[i].rssi = -62;
        batch[i].size = sizeof(beacon);
        memcpy(batch[i].data, beacon, sizeof(beacon));
        batch[i].data[24] = i;
    }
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
            server.publish(batch, EspHomeProxy::Capacity);
            // Exercise the first server keepalive without a minute-long test.
            clockOffset = 61000;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
