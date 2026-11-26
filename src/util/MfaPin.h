#pragma once

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <cstdint>
#include <vector>

inline bool validMfaPin(int pin, const std::vector<uint8_t>* pins)
{
    return pin == -1 || (pin >= 0 && pins != nullptr &&
                         std::find(pins->begin(), pins->end(), pin) != pins->end());
}

inline bool parseMfaPin(const char* value, const std::vector<uint8_t>* pins, int& pin)
{
    while(std::isspace(static_cast<unsigned char>(*value))) ++value;
    if(*value == '\0') { pin = -1; return true; }
    char* end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if(end == value || parsed < -1 || parsed >= INT_MAX) return false;
    while(std::isspace(static_cast<unsigned char>(*end))) ++end;
    if(*end != '\0' || !validMfaPin(static_cast<int>(parsed), pins)) return false;
    pin = static_cast<int>(parsed);
    return true;
}
