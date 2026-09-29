#pragma once
using uint8_t = unsigned char;
using int8_t = signed char;
using uint16_t = unsigned short;
using int16_t = short;
using uint32_t = unsigned int;
using int32_t = int;
using uint64_t = unsigned long long;
using int64_t = long long;
using size_t = __SIZE_TYPE__;
#define HEX 16
#define PROGMEM
template<class T> T min(T a, T b) { return a < b ? a : b; }
template<class T> T max(T a, T b) { return a > b ? a : b; }
template<class T> T constrain(T x, T low, T high) { return min(max(x, low), high); }
