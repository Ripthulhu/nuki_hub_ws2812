#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

inline bool decodeHex(const char* text, uint8_t* bytes, size_t size)
{
    if(text == nullptr || std::strlen(text) != size * 2) return false;
    const auto digit = [](char c) -> int
    {
        if(c >= '0' && c <= '9') return c - '0';
        if(c >= 'a' && c <= 'f') return c - 'a' + 10;
        if(c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for(size_t i = 0; i < size; ++i)
    {
        int high = digit(text[i * 2]);
        int low = digit(text[i * 2 + 1]);
        if(high < 0 || low < 0) return false;
        bytes[i] = (high << 4) | low;
    }
    return true;
}

struct PairingBytes
{
    uint8_t address[6];
    uint8_t key[32];
    uint8_t authorization[4];
};

inline bool validPairing(const PairingBytes& bytes)
{
    const PairingBytes empty{};
    return std::memcmp(bytes.address, empty.address, sizeof(bytes.address)) != 0 &&
           std::memcmp(bytes.key, empty.key, sizeof(bytes.key)) != 0;
}

inline bool decodePairing(const char* address, const char* key, const char* authorization, PairingBytes& bytes)
{
    return decodeHex(address, bytes.address, sizeof(bytes.address)) &&
           decodeHex(key, bytes.key, sizeof(bytes.key)) &&
           decodeHex(authorization, bytes.authorization, sizeof(bytes.authorization)) && validPairing(bytes);
}
