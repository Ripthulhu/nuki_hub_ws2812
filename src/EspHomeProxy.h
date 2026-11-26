#pragma once

#include <cstddef>
#include <cstdint>
#include <noise/protocol.h>

class EspHomeProxy
{
public:
    static constexpr size_t KeySize = 32;
    static constexpr size_t Capacity = 24;
    static constexpr size_t PayloadSize = 31;
    static bool decodeKey(const char* base64, uint8_t* key);

    struct Advertisement
    {
        uint64_t address;
        int64_t received;
        int8_t rssi;
        uint8_t addressType;
        uint8_t size;
        uint8_t data[PayloadSize];
    };

    EspHomeProxy(const uint8_t* key, const char* mac, const char* model);
    ~EspHomeProxy();
    EspHomeProxy(const EspHomeProxy&) = delete;
    EspHomeProxy& operator=(const EspHomeProxy&) = delete;

    void update(bool online, int64_t now);
    bool readyToPublish() const { return _subscribed && !_txSize; }
    void publish(const Advertisement* samples, size_t count);

private:
    enum class Phase { Hello, Handshake, Encrypted };
    bool listen();
    void closeClient();
    bool readFrame(int64_t now);
    bool handleFrame(size_t size, int64_t now);
    bool handleMessage(uint16_t type, const uint8_t* data, size_t size);
    bool queueEncrypted(uint16_t type, size_t length);
    void queueFrame(size_t length);
    void reject(const char* reason);

    int _listener = -1;
    int _client = -1;
    int64_t _retryAt = 0;
    int64_t _expires = 0;
    Phase _phase = Phase::Hello;
    bool _closeAfterSend = false;
    bool _apiHello = false;
    bool _pingSent = false;
    bool _subscribed = false;
    NoiseHandshakeState* _handshake = nullptr;
    NoiseCipherState* _send = nullptr;
    NoiseCipherState* _receive = nullptr;
    uint8_t _key[KeySize];
    char _mac[18];
    char _name[16] = "nuki-ble-";
    const char* _model;
    uint8_t _rx[1027];
    uint8_t _tx[1280];
    size_t _rxSize = 0;
    size_t _txSize = 0;
    size_t _txSent = 0;
};
