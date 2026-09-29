#pragma once
#include "Arduino.h"
extern "C" {
int hostWireBegin(int, int, int);
void hostWireEnd(int);
void hostWireClock(int, unsigned);
void hostWireStart(int, int);
void hostWireWrite(int, int);
int hostWireFinish(int);
}
struct TwoWire {
    int bus;
    explicit TwoWire(int index) : bus(index) {}
    bool begin(int sda, int scl) { return hostWireBegin(bus, sda, scl); }
    bool end() { hostWireEnd(bus); return true; }
    void setClock(uint32_t hz) { hostWireClock(bus, hz); }
    void setTimeOut(uint16_t) {}
    void beginTransmission(int address) { hostWireStart(bus, address); }
    size_t write(uint8_t value) { hostWireWrite(bus, value); return 1; }
    size_t write(const uint8_t* values, size_t count) { for(size_t i = 0; i < count; ++i) write(values[i]); return count; }
    uint8_t endTransmission() { return hostWireFinish(bus); }
};
extern TwoWire Wire;
