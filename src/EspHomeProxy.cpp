#include "EspHomeProxy.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <sodium.h>

namespace
{
constexpr uint16_t Port = 6053;
constexpr size_t Header = 3;
constexpr size_t MessageHeader = 4;
constexpr size_t Tag = 16;

uint16_t read16(const uint8_t* p)
{
    return (static_cast<uint16_t>(p[0]) << 8) | p[1];
}

void write16(uint8_t* p, uint16_t value)
{
    p[0] = value >> 8;
    p[1] = value;
}

bool wouldBlock()
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

struct Proto
{
    uint8_t* data;
    size_t capacity;
    size_t used = 0;
    bool ok = true;

    void varint(uint64_t value)
    {
        do
        {
            if(used == capacity) { ok = false; return; }
            data[used++] = (value & 0x7f) | (value > 0x7f ? 0x80 : 0);
            value >>= 7;
        } while(value);
    }

    void number(uint8_t field, uint64_t value)
    {
        varint(field << 3);
        varint(value);
    }

    void bytes(uint8_t field, const void* value, size_t size)
    {
        varint((field << 3) | 2);
        varint(size);
        if(!ok || size > capacity - used) { ok = false; return; }
        memcpy(data + used, value, size);
        used += size;
    }

    void text(uint8_t field, const char* value) { bytes(field, value, strlen(value)); }
};
}

EspHomeProxy::EspHomeProxy(const uint8_t* key, const char* mac, const char* model)
    : _model(model)
{
    memcpy(_key, key, sizeof(_key));
    memcpy(_mac, mac, sizeof(_mac));
    size_t out = strlen(_name);
    for(size_t i = 9; i < 17; ++i)
    {
        char ch = _mac[i];
        if(ch != ':') _name[out++] = ch >= 'A' && ch <= 'F' ? ch + ('a' - 'A') : ch;
    }
}

EspHomeProxy::~EspHomeProxy()
{
    closeClient();
    if(_listener >= 0) close(_listener);
    sodium_memzero(_key, sizeof(_key));
}

bool EspHomeProxy::decodeKey(const char* base64, uint8_t* key)
{
    size_t size = 0;
    return strlen(base64) == 44 &&
           sodium_base642bin(key, KeySize, base64, 44, nullptr, &size, nullptr,
                            sodium_base64_VARIANT_ORIGINAL) == 0 && size == KeySize;
}

bool EspHomeProxy::listen()
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if(fd < 0) return false;
    int enabled = 1;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(Port);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
    if(fcntl(fd, F_SETFL, O_NONBLOCK) < 0 ||
       bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0 ||
       ::listen(fd, 1) < 0)
    {
        close(fd);
        return false;
    }
    _listener = fd;
    return true;
}

void EspHomeProxy::closeClient()
{
    if(_client >= 0) close(_client);
    if(_handshake) noise_handshakestate_free(_handshake);
    if(_send) noise_cipherstate_free(_send);
    if(_receive) noise_cipherstate_free(_receive);
    _client = -1;
    _handshake = nullptr;
    _send = _receive = nullptr;
    _phase = Phase::Hello;
    _apiHello = _subscribed = _closeAfterSend = _pingSent = false;
    _rxSize = _txSize = _txSent = 0;
}

void EspHomeProxy::update(bool online, int64_t now)
{
    if(!online)
    {
        if(_client >= 0) closeClient();
        if(_listener >= 0) { close(_listener); _listener = -1; }
        return;
    }
    if(_listener < 0)
    {
        if(now < _retryAt || !listen())
        {
            if(now >= _retryAt) _retryAt = now + 5000;
            return;
        }
    }
    if(_client < 0)
    {
        _client = accept(_listener, nullptr, nullptr);
        if(_client < 0) return;
        if(fcntl(_client, F_SETFL, O_NONBLOCK) < 0) { closeClient(); return; }
        int enabled = 1;
        setsockopt(_client, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled));
        _expires = now + 5000;
    }
    if(now >= _expires) { closeClient(); return; }
    if(_txSize)
    {
        const auto sent = send(_client, _tx + _txSent, _txSize - _txSent, MSG_NOSIGNAL);
        if(sent < 0) { if(!wouldBlock()) closeClient(); return; }
        if(sent == 0) { closeClient(); return; }
        _txSent += sent;
        if(_txSent < _txSize) return;
        _txSize = _txSent = 0;
        if(_closeAfterSend) { closeClient(); return; }
    }
    if(!readFrame(now)) { closeClient(); return; }
    // Home Assistant can skip its own pings while advertisements are arriving.
    if(_apiHello && !_txSize && !_pingSent && now >= _expires - 90000)
    {
        _pingSent = true;
        if(!queueEncrypted(7, 0)) closeClient();
    }
}

bool EspHomeProxy::readFrame(int64_t now)
{
    if(_rxSize < Header)
    {
        const auto count = recv(_client, _rx + _rxSize, Header - _rxSize, 0);
        if(count <= 0) return count < 0 && wouldBlock();
        _rxSize += count;
        if(_rxSize < Header) return true;
        if(_rx[0] != 1)
        {
            if(_phase != Phase::Hello) return false;
            reject("Encryption required");
            return true;
        }
    }
    const size_t size = read16(_rx + 1);
    if(size > sizeof(_rx) - Header || (_phase != Phase::Encrypted && size > 128)) return false;
    const size_t end = Header + size;
    if(_rxSize < end)
    {
        const auto count = recv(_client, _rx + _rxSize, end - _rxSize, 0);
        if(count <= 0) return count < 0 && wouldBlock();
        _rxSize += count;
        if(_rxSize < end) return true;
    }
    _rxSize = 0;
    return handleFrame(size, now);
}

void EspHomeProxy::queueFrame(size_t length)
{
    _tx[0] = 1;
    write16(_tx + 1, length);
    _txSize = Header + length;
}

void EspHomeProxy::reject(const char* reason)
{
    _tx[Header] = 1;
    const size_t length = strlen(reason);
    memcpy(_tx + Header + 1, reason, length);
    queueFrame(1 + length);
    _closeAfterSend = true;
}

bool EspHomeProxy::handleFrame(size_t size, int64_t now)
{
    auto* data = _rx + Header;
    if(_phase == Phase::Hello)
    {
        uint8_t prologue[12 + Header - 1 + 128];
        memcpy(prologue, "NoiseAPIInit", 12);
        memcpy(prologue + 12, _rx + 1, 2 + size);
        if(noise_handshakestate_new_by_name(&_handshake, "Noise_NNpsk0_25519_ChaChaPoly_SHA256", NOISE_ROLE_RESPONDER) ||
           noise_handshakestate_set_prologue(_handshake, prologue, 14 + size) ||
           noise_handshakestate_set_pre_shared_key(_handshake, _key, sizeof(_key)) ||
           noise_handshakestate_start(_handshake)) return false;
        _tx[Header] = 1;
        const size_t nameLength = strlen(_name) + 1;
        memcpy(_tx + Header + 1, _name, nameLength);
        queueFrame(1 + nameLength);
        _phase = Phase::Handshake;
        return true;
    }
    if(_phase == Phase::Handshake)
    {
        if(size < 2 || data[0] != 0) return false;
        NoiseBuffer input;
        noise_buffer_set_input(input, data + 1, size - 1);
        if(noise_handshakestate_read_message(_handshake, &input, nullptr))
        {
            reject("Handshake MAC failure");
            return true;
        }
        NoiseBuffer output;
        noise_buffer_set_output(output, _tx + Header + 1, sizeof(_tx) - Header - 1);
        if(noise_handshakestate_write_message(_handshake, &output, nullptr) ||
           noise_handshakestate_split(_handshake, &_send, &_receive)) return false;
        noise_handshakestate_free(_handshake);
        _handshake = nullptr;
        _tx[Header] = 0;
        queueFrame(output.size + 1);
        _phase = Phase::Encrypted;
        return true;
    }

    if(size < MessageHeader + Tag) return false;
    NoiseBuffer input;
    noise_buffer_set_inout(input, data, size, size);
    if(noise_cipherstate_decrypt(_receive, &input) || input.size < MessageHeader) return false;
    const uint16_t length = read16(data + 2);
    if(length != input.size - MessageHeader) return false;
    if(!handleMessage(read16(data), data + MessageHeader, length)) return false;
    _expires = now + (_apiHello ? 150000 : 5000);
    _pingSent = false;
    return true;
}

bool EspHomeProxy::queueEncrypted(uint16_t type, size_t length)
{
    uint8_t* data = _tx + Header;
    write16(data, type);
    write16(data + 2, length);
    NoiseBuffer output;
    noise_buffer_set_inout(output, data, MessageHeader + length, sizeof(_tx) - Header);
    if(noise_cipherstate_encrypt(_send, &output)) return false;
    queueFrame(output.size);
    return true;
}

bool EspHomeProxy::handleMessage(uint16_t type, const uint8_t* data, size_t size)
{
    // IDs and field numbers are defined in ESPHome's native API api.proto.
    Proto out{_tx + Header + MessageHeader, sizeof(_tx) - Header - MessageHeader - Tag};
    if(!_apiHello && type != 1) return false;
    switch(type)
    {
    case 1: // Hello
        _apiHello = true;
        out.number(1, 1);
        out.number(2, 13);
        out.text(3, "Nuki Hub");
        out.text(4, _name);
        return out.ok && queueEncrypted(2, out.used);
    case 3: // Legacy empty authentication response; Noise already authenticated the peer.
        return queueEncrypted(4, 0);
    case 5: // Disconnect
        _closeAfterSend = true;
        return queueEncrypted(6, 0);
    case 7: // Ping
        return queueEncrypted(8, 0);
    case 9: // DeviceInfo
        out.text(2, _name);
        out.text(3, _mac);
        out.text(6, _model);
        out.text(12, "Nuki Hub");
        out.text(13, "Nuki Hub BLE Proxy");
        out.number(15, 1 | 32); // Passive scan + raw advertisements, no connections or scan-mode changes.
        out.text(18, _mac);
        return out.ok && queueEncrypted(10, out.used);
    case 11: // ListEntities: this service has no controllable entities.
        return queueEncrypted(19, 0);
    case 66: // Subscribe to raw advertisements
        _subscribed = size >= 2 && data[0] == 8 && (data[1] & 1);
        return true;
    case 87: // Unsubscribe
        _subscribed = false;
        return true;
    default:
        return true;
    }
}

void EspHomeProxy::publish(const Advertisement* samples, size_t count)
{
    if(!readyToPublish() || count == 0 || count > Capacity) return;
    Proto batch{_tx + Header + MessageHeader, sizeof(_tx) - Header - MessageHeader - Tag};
    for(size_t i = 0; i < count; ++i)
    {
        const auto& sample = samples[i];
        if(sample.size > PayloadSize) continue;
        uint8_t buffer[48];
        Proto item{buffer, sizeof(buffer)};
        item.number(1, sample.address);
        item.number(2, sample.rssi < 0 ? -2 * sample.rssi - 1 : 2 * sample.rssi);
        item.number(3, sample.addressType);
        item.bytes(4, sample.data, sample.size);
        if(item.ok) batch.bytes(1, item.data, item.used);
    }
    if(batch.ok && batch.used && !queueEncrypted(93, batch.used)) closeClient();
}
