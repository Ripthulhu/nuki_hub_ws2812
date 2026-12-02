// Drive the production renderer through its public API with a controllable clock.
#include "Arduino.h"
#include "Wire.h"
#include "Logger.h"
#include "string.h"
#include "Ssd1306StatusDisplay.h"

int64_t hostNow = 1000;
TwoWire Wire(0);
HostLogger logger;
HostLogger* Log = &logger;
Preferences preferences;
alignas(Ssd1306StatusDisplay) unsigned char displayStorage[sizeof(Ssd1306StatusDisplay)];
Ssd1306StatusDisplay* display;
void* operator new(size_t, void* p) { return p; }
extern "C" void __cxa_pure_virtual() { __builtin_trap(); }


extern "C" {
void hostCreate(int now) {
    if(display) display->~Ssd1306StatusDisplay();
    hostNow = now;
    display = new(displayStorage) Ssd1306StatusDisplay(&preferences);
    display->begin();
    display->setConnectivity(true, true);
}
void hostTick(int now) { hostNow = now; display->update(); }
void hostLock(int status) {
    const char* states[] = {"LOCKED", "UNLOCKED", "LOCKING", "UNLOCKING", "UNLATCHING", "UNLATCHED", "MOTOR BLOCKED", "UNKNOWN", "OFFLINE"};
    display->setLockStatus(states[status]);
}
void hostOpener(int status) {
    const char* states[] = {"ONLINE", "RTO ACTIVE", "CM ACTIVE", "OPENING", "OPEN", "CLOSED", "UNKNOWN", "OFFLINE"};
    display->setOpenerStatus(states[status]);
}
void hostRing(int locked) { display->triggerDoorbell(locked); }
void hostTest() { display->test(); }
void hostReload() { display->reload(); }
void hostConnectivity(int network, int mqtt) { display->setConnectivity(network, mqtt); }
int hostEnabled() { return display->enabled(); }
int hostSda() { return display->sdaPin(); }
int hostScl() { return display->sclPin(); }
}
