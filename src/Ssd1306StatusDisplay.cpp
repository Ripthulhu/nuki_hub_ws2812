#include "Ssd1306StatusDisplay.h"

#include "EspMillis.h"
#include "Logger.h"
#include "PreferencesKeys.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <Wire.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

namespace
{
constexpr int DEFAULT_ADDRESS = 0x3c;
constexpr int SECOND_DEFAULT_ADDRESS = 0x3c;
constexpr int64_t DISPLAY_FRAME_INTERVAL = 16;
constexpr uint32_t I2C_CLOCK_HZ = 1000000;
constexpr int64_t DOORBELL_MESSAGE_MS = 15000;
constexpr int64_t STATUS_CHANGE_ANIMATION_MS = 4000;
constexpr int64_t CONFIGURE_RETRY_INTERVAL = 5000;
constexpr uint8_t DISPLAY_WIDTH = 128;
constexpr uint8_t DISPLAY_PAGES = 4;
constexpr uint8_t DISPLAY_HEIGHT = DISPLAY_PAGES * 8;
constexpr uint8_t STACKED_DISPLAY_HEIGHT = DISPLAY_HEIGHT * 2;
constexpr uint16_t DISPLAY_BUFFER_SIZE = DISPLAY_WIDTH * DISPLAY_PAGES;
constexpr uint8_t I2C_DATA_CHUNK = 64;

const char GLYPHS[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:-./!?_";

constexpr int8_t SINE64[] =
{
    0, 12, 25, 37, 49, 60, 71, 81, 90, 98, 106, 112, 117, 122, 125, 126,
    127, 126, 125, 122, 117, 112, 106, 98, 90, 81, 71, 60, 49, 37, 25, 12,
    0, -12, -25, -37, -49, -60, -71, -81, -90, -98, -106, -112, -117, -122, -125, -126,
    -127, -126, -125, -122, -117, -112, -106, -98, -90, -81, -71, -60, -49, -37, -25, -12
};

constexpr uint8_t BAYER4X4[] =
{
    0, 8, 2, 10,
    12, 4, 14, 6,
    3, 11, 1, 9,
    15, 7, 13, 5
};

struct Point3d
{
    int16_t x;
    int16_t y;
    int16_t z;
};

struct ProjectedPoint3d
{
    int16_t x;
    int16_t y;
    int16_t depth;
    bool visible;
};

int lutSin(int angle)
{
    return SINE64[angle & 0x3f];
}

int lutCos(int angle)
{
    return SINE64[(angle + 16) & 0x3f];
}

Point3d rotatePoint3d(const Point3d& point, int angleX, int angleY, int angleZ)
{
    int sinY = lutSin(angleY);
    int cosY = lutCos(angleY);
    int x1 = (point.x * cosY + point.z * sinY) / 127;
    int z1 = (-point.x * sinY + point.z * cosY) / 127;

    int sinX = lutSin(angleX);
    int cosX = lutCos(angleX);
    int y2 = (point.y * cosX - z1 * sinX) / 127;
    int z2 = (point.y * sinX + z1 * cosX) / 127;

    int sinZ = lutSin(angleZ);
    int cosZ = lutCos(angleZ);
    Point3d rotated;
    rotated.x = static_cast<int16_t>((x1 * cosZ - y2 * sinZ) / 127);
    rotated.y = static_cast<int16_t>((x1 * sinZ + y2 * cosZ) / 127);
    rotated.z = static_cast<int16_t>(z2);
    return rotated;
}

ProjectedPoint3d projectPoint3d(const Point3d& point, int angleX, int angleY, int angleZ,
    int centerX, int centerY, int focalLength, int cameraDistance)
{
    Point3d rotated = rotatePoint3d(point, angleX, angleY, angleZ);
    int depth = cameraDistance + rotated.z;
    ProjectedPoint3d projected;
    projected.depth = static_cast<int16_t>(depth);
    projected.visible = depth > 8;
    if(!projected.visible)
    {
        projected.x = static_cast<int16_t>(centerX);
        projected.y = static_cast<int16_t>(centerY);
        return projected;
    }

    projected.x = static_cast<int16_t>(centerX + (rotated.x * focalLength) / depth);
    projected.y = static_cast<int16_t>(centerY - (rotated.y * focalLength) / depth);
    return projected;
}

TwoWire SECOND_DISPLAY_WIRE = TwoWire(1);

const uint8_t GLYPH_DATA[][5] =
{
    {0x00, 0x00, 0x00, 0x00, 0x00}, // space
    {0x7e, 0x11, 0x11, 0x11, 0x7e}, // A
    {0x7f, 0x49, 0x49, 0x49, 0x36}, // B
    {0x3e, 0x41, 0x41, 0x41, 0x22}, // C
    {0x7f, 0x41, 0x41, 0x22, 0x1c}, // D
    {0x7f, 0x49, 0x49, 0x49, 0x41}, // E
    {0x7f, 0x09, 0x09, 0x09, 0x01}, // F
    {0x3e, 0x41, 0x49, 0x49, 0x7a}, // G
    {0x7f, 0x08, 0x08, 0x08, 0x7f}, // H
    {0x00, 0x41, 0x7f, 0x41, 0x00}, // I
    {0x20, 0x40, 0x41, 0x3f, 0x01}, // J
    {0x7f, 0x08, 0x14, 0x22, 0x41}, // K
    {0x7f, 0x40, 0x40, 0x40, 0x40}, // L
    {0x7f, 0x02, 0x0c, 0x02, 0x7f}, // M
    {0x7f, 0x04, 0x08, 0x10, 0x7f}, // N
    {0x3e, 0x41, 0x41, 0x41, 0x3e}, // O
    {0x7f, 0x09, 0x09, 0x09, 0x06}, // P
    {0x3e, 0x41, 0x51, 0x21, 0x5e}, // Q
    {0x7f, 0x09, 0x19, 0x29, 0x46}, // R
    {0x46, 0x49, 0x49, 0x49, 0x31}, // S
    {0x01, 0x01, 0x7f, 0x01, 0x01}, // T
    {0x3f, 0x40, 0x40, 0x40, 0x3f}, // U
    {0x1f, 0x20, 0x40, 0x20, 0x1f}, // V
    {0x3f, 0x40, 0x38, 0x40, 0x3f}, // W
    {0x63, 0x14, 0x08, 0x14, 0x63}, // X
    {0x07, 0x08, 0x70, 0x08, 0x07}, // Y
    {0x61, 0x51, 0x49, 0x45, 0x43}, // Z
    {0x3e, 0x45, 0x49, 0x51, 0x3e}, // 0
    {0x00, 0x21, 0x7f, 0x01, 0x00}, // 1
    {0x21, 0x43, 0x45, 0x49, 0x31}, // 2
    {0x42, 0x41, 0x51, 0x69, 0x46}, // 3
    {0x0c, 0x14, 0x24, 0x7f, 0x04}, // 4
    {0x72, 0x51, 0x51, 0x51, 0x4e}, // 5
    {0x1e, 0x29, 0x49, 0x49, 0x06}, // 6
    {0x40, 0x47, 0x48, 0x50, 0x60}, // 7
    {0x36, 0x49, 0x49, 0x49, 0x36}, // 8
    {0x30, 0x49, 0x49, 0x4a, 0x3c}, // 9
    {0x00, 0x36, 0x36, 0x00, 0x00}, // :
    {0x08, 0x08, 0x08, 0x08, 0x08}, // -
    {0x00, 0x60, 0x60, 0x00, 0x00}, // .
    {0x20, 0x10, 0x08, 0x04, 0x02}, // /
    {0x00, 0x00, 0x5f, 0x00, 0x00}, // !
    {0x02, 0x01, 0x51, 0x09, 0x06}, // ?
    {0x40, 0x40, 0x40, 0x40, 0x40}  // _
};

enum class StatusScene : uint8_t
{
    Locked,
    Unlocked,
    Locking,
    Unlocking,
    Unlatch,
    Blocked,
    RtoActive,
    CmActive,
    Opening,
    Open,
    Unknown,
    Generic
};

class DisplayMutexGuard
{
public:
    explicit DisplayMutexGuard(void* mutex)
        : _mutex(static_cast<SemaphoreHandle_t>(mutex))
    {
        _locked = _mutex == nullptr || xSemaphoreTakeRecursive(_mutex, portMAX_DELAY) == pdTRUE;
    }

    ~DisplayMutexGuard()
    {
        if(_mutex != nullptr && _locked)
        {
            xSemaphoreGiveRecursive(_mutex);
        }
    }

    bool locked() const
    {
        return _locked;
    }

private:
    SemaphoreHandle_t _mutex = nullptr;
    bool _locked = false;
};

bool validGpio(int pin)
{
    return pin >= 0 && pin < GPIO_NUM_MAX;
}

uint8_t glyphColumn(char character, uint8_t column)
{
    const char* glyph = strchr(GLYPHS, character);
    if(glyph == nullptr)
    {
        glyph = GLYPHS;
    }

    return GLYPH_DATA[glyph - GLYPHS][column];
}

int clampAddress(int address)
{
    if(address < 1 || address > 0x7f)
    {
        return DEFAULT_ADDRESS;
    }
    return address;
}

int textWidth(const char* text)
{
    if(text == nullptr || text[0] == '\0')
    {
        return 0;
    }

    return (int)strlen(text) * 6 - 1;
}

int bigTextWidth(const char* text)
{
    if(text == nullptr || text[0] == '\0')
    {
        return 0;
    }

    return (int)strlen(text) * 12 - 2;
}

void copyLabel(char* target, size_t targetSize, const char* source)
{
    if(target == nullptr || targetSize == 0)
    {
        return;
    }

    if(source == nullptr)
    {
        target[0] = '\0';
        return;
    }

    size_t i = 0;
    for(; source[i] != '\0' && i + 1 < targetSize; i++)
    {
        target[i] = source[i];
    }
    target[i] = '\0';
}

void compactStatusLabel(const char* source, const char* fallback, char* target, size_t targetSize)
{
    if(source == nullptr || source[0] == '\0')
    {
        copyLabel(target, targetSize, fallback);
    }
    else if(strstr(source, "UNLOCKING") != nullptr)
    {
        copyLabel(target, targetSize, "UNLOCKING");
    }
    else if(strstr(source, "UNLOCKED") != nullptr)
    {
        copyLabel(target, targetSize, "UNLOCKED");
    }
    else if(strstr(source, "LOCKING") != nullptr)
    {
        copyLabel(target, targetSize, "LOCKING");
    }
    else if(strstr(source, "LOCKED") != nullptr)
    {
        copyLabel(target, targetSize, "LOCKED");
    }
    else if(strstr(source, "UNLATCH") != nullptr)
    {
        copyLabel(target, targetSize, "UNLATCH");
    }
    else if(strstr(source, "MOTOR") != nullptr || strstr(source, "BLOCK") != nullptr)
    {
        copyLabel(target, targetSize, "BLOCKED");
    }
    else if(strstr(source, "RTO") != nullptr)
    {
        copyLabel(target, targetSize, "RTO ACTIVE");
    }
    else if(strstr(source, "CM") != nullptr)
    {
        copyLabel(target, targetSize, "CM ACTIVE");
    }
    else if(strstr(source, "OPENING") != nullptr)
    {
        copyLabel(target, targetSize, "OPENING");
    }
    else if(strstr(source, "OPEN") != nullptr)
    {
        copyLabel(target, targetSize, "OPEN");
    }
    else
    {
        copyLabel(target, targetSize, source);
    }
}

int positiveAbs(int value)
{
    return value < 0 ? -value : value;
}

int clampValue(int value, int minimum, int maximum)
{
    if(value < minimum)
    {
        return minimum;
    }
    if(value > maximum)
    {
        return maximum;
    }
    return value;
}

int triangleWave(int frame, int period, int amplitude)
{
    if(period <= 1 || amplitude <= 0)
    {
        return 0;
    }

    int phase = frame % period;
    if(phase < 0)
    {
        phase += period;
    }
    int half = period / 2;
    int value = phase < half ? phase : period - phase;
    return (value * amplitude * 2) / half - amplitude;
}

int sineWave(int frame, int period, int amplitude)
{
    if(period <= 1 || amplitude <= 0)
    {
        return 0;
    }

    int phase = frame % period;
    if(phase < 0)
    {
        phase += period;
    }
    uint8_t index = static_cast<uint8_t>((phase * 64) / period) & 0x3f;
    return (static_cast<int>(SINE64[index]) * amplitude) / 127;
}

int easeInOutPercent(int progress)
{
    progress = clampValue(progress, 0, 100);
    if(progress < 50)
    {
        return (2 * progress * progress) / 100;
    }

    int remaining = 100 - progress;
    return 100 - (2 * remaining * remaining) / 100;
}

int segmentProgress(int progress, int start, int end)
{
    if(progress <= start)
    {
        return 0;
    }
    if(progress >= end)
    {
        return 100;
    }
    return ((progress - start) * 100) / (end - start);
}

int animatedTextOffsetX(int64_t now, uint8_t slot, int width)
{
    int room = (DISPLAY_WIDTH - width) / 2;
    int range = clampValue(room - 1, 1, 6);
    int frame = static_cast<int>(now / DISPLAY_FRAME_INTERVAL) + slot * 23;
    return triangleWave(frame, 96, range);
}

int animatedTextOffsetY(int64_t now, uint8_t slot)
{
    int frame = static_cast<int>(now / DISPLAY_FRAME_INTERVAL) + slot * 17;
    return triangleWave(frame, 80, 1);
}

int8_t burnInOffsetX(int64_t now, uint8_t slot)
{
    static const int8_t offsets[] = {-2, -1, 0, 1, 2, 1, 0, -1};
    uint8_t index = static_cast<uint8_t>(((now / 30000) + slot * 3) % (sizeof(offsets) / sizeof(offsets[0])));
    return offsets[index];
}

int8_t burnInOffsetY(int64_t now, uint8_t slot)
{
    static const int8_t offsets[] = {0, 1, 0, -1};
    uint8_t index = static_cast<uint8_t>(((now / 45000) + slot) % (sizeof(offsets) / sizeof(offsets[0])));
    return offsets[index];
}

bool animationActive(int64_t started, int64_t now)
{
    return started > 0 && now - started < STATUS_CHANGE_ANIMATION_MS;
}

bool labelEquals(const char* label, const char* value)
{
    return label != nullptr && strcmp(label, value) == 0;
}

bool labelContains(const char* label, const char* value)
{
    return label != nullptr && strstr(label, value) != nullptr;
}

bool statusLooksUnlatch(const char* status)
{
    return labelEquals(status, "UNLATCH");
}

StatusScene statusSceneFor(const char* status)
{
    if(labelEquals(status, "BLOCKED"))
    {
        return StatusScene::Blocked;
    }
    if(labelEquals(status, "UNKNOWN"))
    {
        return StatusScene::Unknown;
    }
    if(labelEquals(status, "UNLATCH"))
    {
        return StatusScene::Unlatch;
    }
    if(labelEquals(status, "UNLOCKING"))
    {
        return StatusScene::Unlocking;
    }
    if(labelEquals(status, "UNLOCKED"))
    {
        return StatusScene::Unlocked;
    }
    if(labelEquals(status, "LOCKING"))
    {
        return StatusScene::Locking;
    }
    if(labelEquals(status, "LOCKED"))
    {
        return StatusScene::Locked;
    }
    if(labelEquals(status, "RTO ACTIVE"))
    {
        return StatusScene::RtoActive;
    }
    if(labelEquals(status, "CM ACTIVE"))
    {
        return StatusScene::CmActive;
    }
    if(labelEquals(status, "OPENING"))
    {
        return StatusScene::Opening;
    }
    if(labelEquals(status, "OPEN"))
    {
        return StatusScene::Open;
    }
    return StatusScene::Generic;
}

bool statusLooksBusy(const char* status)
{
    return labelContains(status, "ING") || labelContains(status, "ACTIVE") || statusLooksUnlatch(status);
}

bool statusLooksAlert(const char* status)
{
    return labelEquals(status, "BLOCKED") || labelEquals(status, "UNKNOWN");
}

void waveProfileForScene(StatusScene scene, int& amplitude, int& strength, int& twist, int& speed)
{
    amplitude = 4;
    strength = 34;
    twist = 2;
    speed = 1;

    switch(scene)
    {
        case StatusScene::Unlocked:
        case StatusScene::Open:
            amplitude = 6;
            strength = 46;
            twist = 3;
            return;

        case StatusScene::Locking:
        case StatusScene::Unlocking:
            amplitude = 10;
            strength = 78;
            twist = 5;
            speed = 2;
            return;

        case StatusScene::Unlatch:
        case StatusScene::Opening:
            amplitude = 12;
            strength = 92;
            twist = 7;
            speed = 3;
            return;

        case StatusScene::RtoActive:
        case StatusScene::CmActive:
            amplitude = 9;
            strength = 76;
            twist = 5;
            speed = 2;
            return;

        case StatusScene::Blocked:
        case StatusScene::Unknown:
            amplitude = 11;
            strength = 88;
            twist = 8;
            speed = 3;
            return;

        case StatusScene::Generic:
            amplitude = 5;
            strength = 40;
            twist = 3;
            return;

        default:
            return;
    }
}
}

Ssd1306StatusDisplay::Ssd1306StatusDisplay(Preferences* preferences)
    : _preferences(preferences)
{
    _slots[0].index = 0;
    _slots[1].index = 1;
    _updateMutex = xSemaphoreCreateRecursiveMutex();
    loadSettings();
}

Ssd1306StatusDisplay::~Ssd1306StatusDisplay()
{
    {
        DisplayMutexGuard guard(_updateMutex);
        if(guard.locked())
        {
            clearDisplay();
        }
    }
    if(_updateMutex != nullptr)
    {
        vSemaphoreDelete(static_cast<SemaphoreHandle_t>(_updateMutex));
        _updateMutex = nullptr;
    }
}

void Ssd1306StatusDisplay::begin()
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked())
    {
        return;
    }

    loadSettings();
    configureDisplay();
}

void Ssd1306StatusDisplay::reload()
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked())
    {
        return;
    }

    loadSettings();
    _dirty = true;
    for(auto& slot : _slots)
    {
        slot.lastConfigureAttempt = 0;
    }
    configureDisplay();
}

void Ssd1306StatusDisplay::loadSettings()
{
    _slots[0].enabled = _preferences->getBool(preference_ssd1306_enabled, false);
    _slots[0].sdaPin = _preferences->getInt(preference_ssd1306_sda, -1);
    _slots[0].sclPin = _preferences->getInt(preference_ssd1306_scl, -1);
    _slots[0].address = clampAddress(_preferences->getInt(preference_ssd1306_address, DEFAULT_ADDRESS));
    _slots[1].enabled = _preferences->getBool(preference_ssd1306_second_enabled, false);
    _slots[1].sdaPin = _preferences->getInt(preference_ssd1306_second_sda, -1);
    _slots[1].sclPin = _preferences->getInt(preference_ssd1306_second_scl, -1);
    _slots[1].address = clampAddress(_preferences->getInt(preference_ssd1306_second_address, SECOND_DEFAULT_ADDRESS));
}

bool Ssd1306StatusDisplay::configureDisplay()
{
    bool anyInitialized = false;
    for(auto& slot : _slots)
    {
        if(!slot.enabled || !validGpio(slot.sdaPin) || !validGpio(slot.sclPin))
        {
            if(slot.initialized)
            {
                clearBuffer();
                clearSlot(slot);
                _dirty = true;
                _lastRefresh = 0;
            }
            slot.initialized = false;
            slot.activeSdaPin = -1;
            slot.activeSclPin = -1;
            slot.activeAddress = -1;
            continue;
        }
        anyInitialized = configureSlot(slot) || anyInitialized;
    }

    return anyInitialized;
}

bool Ssd1306StatusDisplay::configureSlot(DisplaySlot& slot)
{
    if(slot.initialized && slot.activeSdaPin == slot.sdaPin && slot.activeSclPin == slot.sclPin && slot.activeAddress == slot.address)
    {
        return true;
    }

    int64_t now = espMillis();
    if(slot.lastConfigureAttempt > 0 && now - slot.lastConfigureAttempt < CONFIGURE_RETRY_INTERVAL)
    {
        return false;
    }
    slot.lastConfigureAttempt = now;

    TwoWire& wire = wireForSlot(slot);
    if(slot.activeSdaPin != slot.sdaPin || slot.activeSclPin != slot.sclPin)
    {
        if(!wire.begin(slot.sdaPin, slot.sclPin))
        {
            Log->println("SSD1306 I2C begin failed");
            slot.initialized = false;
            slot.activeSdaPin = -1;
            slot.activeSclPin = -1;
            slot.activeAddress = -1;
            return false;
        }
        wire.setClock(I2C_CLOCK_HZ);
    }

    wire.beginTransmission(slot.address);
    if(wire.endTransmission() != 0)
    {
        Log->print("SSD1306 not found at I2C address 0x");
        Log->println(slot.address, HEX);
        slot.initialized = false;
        slot.activeSdaPin = slot.sdaPin;
        slot.activeSclPin = slot.sclPin;
        slot.activeAddress = -1;
        return false;
    }

    sendCommand(slot, 0xae);
    sendCommand(slot, 0xd5, 0x80);
    sendCommand(slot, 0xa8, 0x1f);
    sendCommand(slot, 0xd3, 0x00);
    sendCommand(slot, 0x40);
    sendCommand(slot, 0x8d, 0x14);
    sendCommand(slot, 0x20, 0x00);
    // Flip the module 180 degrees from the previous A1/C8 orientation.
    sendCommand(slot, 0xa0);
    sendCommand(slot, 0xc0);
    sendCommand(slot, 0xda, 0x02);
    sendCommand(slot, 0x81, 0x8f);
    sendCommand(slot, 0xd9, 0xf1);
    sendCommand(slot, 0xdb, 0x40);
    sendCommand(slot, 0xa4);
    sendCommand(slot, 0xa6);
    sendCommand(slot, 0x2e);
    sendCommand(slot, 0xaf);

    slot.initialized = true;
    slot.activeSdaPin = slot.sdaPin;
    slot.activeSclPin = slot.sclPin;
    slot.activeAddress = slot.address;
    slot.lastConfigureAttempt = 0;
    _lastRefresh = 0;
    _dirty = true;
    clearSlot(slot);
    return true;
}

void Ssd1306StatusDisplay::sendCommand(const DisplaySlot& slot, uint8_t command)
{
    TwoWire& wire = wireForSlot(slot);
    wire.beginTransmission(slot.address);
    wire.write(0x00);
    wire.write(command);
    wire.endTransmission();
}

void Ssd1306StatusDisplay::sendCommand(const DisplaySlot& slot, uint8_t command, uint8_t value)
{
    TwoWire& wire = wireForSlot(slot);
    wire.beginTransmission(slot.address);
    wire.write(0x00);
    wire.write(command);
    wire.write(value);
    wire.endTransmission();
}

TwoWire& Ssd1306StatusDisplay::wireForSlot(const DisplaySlot& slot) const
{
    return slot.index == 0 ? Wire : SECOND_DISPLAY_WIRE;
}

void Ssd1306StatusDisplay::clearDisplay()
{
    clearBuffer();
    for(auto& slot : _slots)
    {
        clearSlot(slot);
    }
}

void Ssd1306StatusDisplay::clearSlot(DisplaySlot& slot)
{
    if(slot.initialized)
    {
        flushSlot(slot);
    }
}

void Ssd1306StatusDisplay::clearBuffer()
{
    memset(_buffer, 0, sizeof(_buffer));
}

void Ssd1306StatusDisplay::update()
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked())
    {
        return;
    }

    if(!configureDisplay())
    {
        return;
    }

    int64_t now = espMillis();
    if(_messageUntil > 0 && now >= _messageUntil)
    {
        _messageUntil = 0;
        _message[0] = '\0';
        _doorbellStarted = 0;
        _dirty = true;
    }
    if(_lockAnimationStarted > 0 && now - _lockAnimationStarted >= STATUS_CHANGE_ANIMATION_MS)
    {
        _lockAnimationStarted = 0;
        _dirty = true;
    }
    if(_openerAnimationStarted > 0 && now - _openerAnimationStarted >= STATUS_CHANGE_ANIMATION_MS)
    {
        _openerAnimationStarted = 0;
        _dirty = true;
    }

    if(now - _lastRefresh < DISPLAY_FRAME_INTERVAL)
    {
        return;
    }

    for(const auto& slot : _slots)
    {
        if(slot.initialized)
        {
            renderSlot(slot, now);
            flushSlot(slot);
        }
    }
    _lastRefresh = now;
    _dirty = false;
}

void Ssd1306StatusDisplay::renderSlot(const DisplaySlot& slot, int64_t now)
{
    clearBuffer();

    if(stackedDisplaysReady())
    {
        renderStackedScene(slot, now);
        return;
    }

    if(_doorbellStarted > 0 && _messageUntil > 0)
    {
        drawDoorbellAnimation(slot, now);
        return;
    }

    char status[12];
    if(slot.index == 0)
    {
        compactStatusLabel(_hasOpenerStatus ? _openerStatus : nullptr, "UNKNOWN", status, sizeof(status));
        if(animationActive(_openerAnimationStarted, now))
        {
            char previousStatus[12];
            compactStatusLabel(_openerPreviousStatus, "UNKNOWN", previousStatus, sizeof(previousStatus));
            drawStatusChangeAnimation(slot, "NUKI OPENER", previousStatus, status, now);
        }
        else
        {
            renderStatusView(slot, "NUKI OPENER", status, now);
        }
        return;
    }

    compactStatusLabel(_hasLockStatus ? _lockStatus : nullptr, "UNKNOWN", status, sizeof(status));
    if(animationActive(_lockAnimationStarted, now))
    {
        char previousStatus[12];
        compactStatusLabel(_lockPreviousStatus, "UNKNOWN", previousStatus, sizeof(previousStatus));
        drawStatusChangeAnimation(slot, "NUKI LOCK", previousStatus, status, now);
    }
    else
    {
        renderStatusView(slot, "NUKI LOCK", status, now);
    }
}

bool Ssd1306StatusDisplay::stackedDisplaysReady() const
{
    return _slots[0].initialized && _slots[1].initialized;
}

void Ssd1306StatusDisplay::renderStackedScene(const DisplaySlot& slot, int64_t now)
{
    _canvasYOffset = slot.index * DISPLAY_HEIGHT;
    _canvasHeight = STACKED_DISPLAY_HEIGHT;

    if(_doorbellStarted > 0 && _messageUntil > 0)
    {
        drawStackedDoorbellAnimation(slot, now);
    }
    else if(animationActive(_lockAnimationStarted, now) || animationActive(_openerAnimationStarted, now))
    {
        bool lockActive = animationActive(_lockAnimationStarted, now);
        bool openerActive = animationActive(_openerAnimationStarted, now);
        bool lockEvent = lockActive && (!openerActive || _lockAnimationStarted >= _openerAnimationStarted);
        drawStackedStatusChangeAnimation(slot, lockEvent, now);
    }
    else
    {
        drawStackedStatusView(slot, now);
    }

    _canvasYOffset = 0;
    _canvasHeight = DISPLAY_HEIGHT;
}

void Ssd1306StatusDisplay::drawStackedStatusView(const DisplaySlot& slot, int64_t now)
{
    char lockStatus[12];
    char openerStatus[12];
    compactStatusLabel(_hasLockStatus ? _lockStatus : nullptr, "UNKNOWN", lockStatus, sizeof(lockStatus));
    compactStatusLabel(_hasOpenerStatus ? _openerStatus : nullptr, "UNKNOWN", openerStatus, sizeof(openerStatus));

    StatusScene lockScene = statusSceneFor(lockStatus);
    StatusScene openerScene = statusSceneFor(openerStatus);
    uint16_t frame = static_cast<uint16_t>(now / DISPLAY_FRAME_INTERVAL);
    bool focusOpener = ((now / 8000) & 1) == 0;
    StatusScene focusScene = focusOpener ? openerScene : lockScene;
    int amplitude;
    int sceneStrength;
    int twist;
    int speed;
    waveProfileForScene(focusScene, amplitude, sceneStrength, twist, speed);
    int handoffPosition = static_cast<int>(now % 8000);
    int handoffEnergy = handoffPosition < 900
        ? 900 - handoffPosition
        : (handoffPosition > 7100 ? handoffPosition - 7100 : 0);
    amplitude += handoffEnergy / 300;
    sceneStrength = clampValue(sceneStrength + handoffEnergy / 45, 0, 100);
    drawWaveField3d(slot, static_cast<uint16_t>(frame * speed), amplitude, sceneStrength, twist);

    int idlePosition = static_cast<int>(now % 16000);
    int statusReveal = 0;
    if(idlePosition >= 3000 && idlePosition < 4200)
    {
        statusReveal = easeInOutPercent(segmentProgress(idlePosition, 3000, 4200));
    }
    else if(idlePosition >= 4200 && idlePosition < 14500)
    {
        statusReveal = 100;
    }
    else if(idlePosition >= 14500)
    {
        statusReveal = 100 - easeInOutPercent(segmentProgress(idlePosition, 14500, 16000));
    }

    int lockWidth = bigTextWidth(lockStatus);
    int openerWidth = bigTextWidth(openerStatus);
    int lockRoom = clampValue((DISPLAY_WIDTH - lockWidth) / 2 - 1, 1, 4);
    int openerRoom = clampValue((DISPLAY_WIDTH - openerWidth) / 2 - 1, 1, 4);
    int lockX = (DISPLAY_WIDTH - lockWidth) / 2
        + triangleWave(frame, 360, lockRoom) + burnInOffsetX(now, 0);
    int openerX = (DISPLAY_WIDTH - openerWidth) / 2
        + triangleWave(frame + 137, 420, openerRoom) + burnInOffsetX(now, 1);
    int openerTargetY = 11 + triangleWave(frame, 320, 1) + burnInOffsetY(now, 0);
    int lockTargetY = 40 + triangleWave(frame + 91, 352, 1) + burnInOffsetY(now, 1);
    int openerY = -14 + ((openerTargetY + 14) * statusReveal) / 100;
    int lockY = STACKED_DISPLAY_HEIGHT
        - ((STACKED_DISPLAY_HEIGHT - lockTargetY) * statusReveal) / 100;
    if(lockWidth < DISPLAY_WIDTH)
    {
        lockX = clampValue(lockX, 0, DISPLAY_WIDTH - lockWidth);
    }
    if(openerWidth < DISPLAY_WIDTH)
    {
        openerX = clampValue(openerX, 0, DISPLAY_WIDTH - openerWidth);
    }

    if(statusReveal > 45)
    {
        int lockLeft = clampValue(lockX - 5, 4, DISPLAY_WIDTH / 2 - 7);
        int lockRight = clampValue(lockX + lockWidth + 5, DISPLAY_WIDTH / 2 + 7, DISPLAY_WIDTH - 5);
        int openerLeft = clampValue(openerX - 5, 4, DISPLAY_WIDTH / 2 - 7);
        int openerRight = clampValue(openerX + openerWidth + 5, DISPLAY_WIDTH / 2 + 7, DISPLAY_WIDTH - 5);
        drawLine(4, 8, openerLeft, 8);
        drawLine(openerRight, 8, DISPLAY_WIDTH - 5, 8);
        drawLine(4, 27, openerLeft, 27);
        drawLine(openerRight, 27, DISPLAY_WIDTH - 5, 27);
        drawLine(4, 36, lockLeft, 36);
        drawLine(lockRight, 36, DISPLAY_WIDTH - 5, 36);
        drawLine(4, 55, lockLeft, 55);
        drawLine(lockRight, 55, DISPLAY_WIDTH - 5, 55);
    }

    fillRect(0, 0, DISPLAY_WIDTH - 1, 7, false);
    fillRect(0, 57, DISPLAY_WIDTH - 1, 63, false);

    if(statusReveal > 0)
    {
        fillRect(lockX - 3, lockY - 2, lockX + lockWidth + 3, lockY + 15, false);
        fillRect(openerX - 3, openerY - 2, openerX + openerWidth + 3, openerY + 15, false);
        drawBigTextAt(lockX, lockY, lockStatus);
        drawBigTextAt(openerX, openerY, openerStatus);
        if(statusReveal > 70)
        {
            clearTextScan(lockX, lockY, lockWidth, 14, static_cast<uint8_t>(frame));
            clearTextScan(openerX, openerY, openerWidth, 14, static_cast<uint8_t>(frame + 37));
        }
    }

    if(statusReveal < 55)
    {
        char compactLock[22];
        char compactOpener[22];
        snprintf(compactLock, sizeof(compactLock), "LOCK: %s", lockStatus);
        snprintf(compactOpener, sizeof(compactOpener), "OPEN: %s", openerStatus);
        drawVirtualTextCentered(0, compactOpener, sineWave(frame, 384, 1));
        drawVirtualTextCentered(57, compactLock, sineWave(frame + 113, 448, 1));
    }
    else
    {
        drawVirtualTextCentered(0, "NUKI OPENER", sineWave(frame, 384, 1));
        drawVirtualTextCentered(57, "NUKI LOCK", sineWave(frame + 113, 448, 1));
    }

    bool connectivityBlink = ((now / 1000) & 1) == 0;
    if(_networkConnected || connectivityBlink)
    {
        drawLine(3, 62, _networkConnected ? 9 : 6, 62);
    }
    if(_mqttConnected || connectivityBlink)
    {
        drawLine(_mqttConnected ? 118 : 121, 62, 124, 62);
    }
}

void Ssd1306StatusDisplay::renderStatusView(const DisplaySlot& slot, const char* title, const char* status, int64_t now)
{
    int statusWidth = bigTextWidth(status);
    bool unlatch = statusLooksUnlatch(status);
    int titleOffset = triangleWave(static_cast<int>(now / DISPLAY_FRAME_INTERVAL) + slot.index * 29, 112, 3);
    uint8_t frame = static_cast<uint8_t>((now / DISPLAY_FRAME_INTERVAL) + slot.index * 17);
    int statusMotion = unlatch ? triangleWave(frame, 42, 8) : animatedTextOffsetX(now, slot.index, statusWidth);
    int statusX = (DISPLAY_WIDTH - statusWidth) / 2 + statusMotion + burnInOffsetX(now, slot.index);
    int statusY = 12 + animatedTextOffsetY(now, slot.index) + burnInOffsetY(now, slot.index);

    if(statusWidth < DISPLAY_WIDTH)
    {
        statusX = clampValue(statusX, 0, DISPLAY_WIDTH - statusWidth);
    }

    StatusScene scene = statusSceneFor(status);
    int amplitude;
    int strength;
    int twist;
    int speed;
    waveProfileForScene(scene, amplitude, strength, twist, speed);
    drawWaveField3d(slot, static_cast<uint16_t>(frame * speed), amplitude, strength,
        slot.index == 0 ? twist : -twist);

    int leftEdge = clampValue(statusX - 5, 4, DISPLAY_WIDTH / 2 - 8);
    int rightEdge = clampValue(statusX + statusWidth + 5, DISPLAY_WIDTH / 2 + 8, DISPLAY_WIDTH - 5);
    drawLine(4, 9, leftEdge, 9);
    drawLine(rightEdge, 9, DISPLAY_WIDTH - 5, 9);
    drawLine(4, 28, leftEdge, 28);
    drawLine(rightEdge, 28, DISPLAY_WIDTH - 5, 28);
    fillRect(statusX - 3, statusY - 2, statusX + statusWidth + 3, statusY + 15, false);
    fillRect(0, 0, DISPLAY_WIDTH - 1, 7, false);
    drawTextCentered(0, title, static_cast<int8_t>(titleOffset));
    drawBigTextAt(statusX, statusY, status);
    clearTextScan(statusX, statusY, statusWidth, 14, frame);
    drawBurnInMarkers(slot, now);
}

void Ssd1306StatusDisplay::drawStatusBackdrop(const DisplaySlot& slot, const char* status, int64_t now)
{
    bool busy = statusLooksBusy(status);
    bool alert = statusLooksAlert(status);
    int slowFrame = static_cast<int>(((now / 180) + slot.index * 11) % 192);
    int inset = 4 + (busy ? 1 : 0) + positiveAbs(sineWave(slowFrame, 128, 1));
    int marker = static_cast<int>(((now / 320) + slot.index * 13) % 24);

    drawLine(inset, 8, DISPLAY_WIDTH - 1 - inset, 8);
    drawLine(inset, 28, DISPLAY_WIDTH - 1 - inset, 28);
    drawLine(inset, 8, inset, 10);
    drawLine(DISPLAY_WIDTH - 1 - inset, 8, DISPLAY_WIDTH - 1 - inset, 10);
    drawLine(inset, 26, inset, 28);
    drawLine(DISPLAY_WIDTH - 1 - inset, 26, DISPLAY_WIDTH - 1 - inset, 28);

    drawLine(6 + marker, 9, 10 + marker, 9);
    drawLine(DISPLAY_WIDTH - 11 - marker, 29, DISPLAY_WIDTH - 7 - marker, 29);
    if(busy)
    {
        int phase = static_cast<int>(((now / 220) + slot.index * 7) % 18);
        drawLine(4 + phase, 30, 10 + phase, 30);
        drawLine(DISPLAY_WIDTH - 11 - phase, 6, DISPLAY_WIDTH - 5 - phase, 6);
    }

    if(alert && ((slowFrame / 16) % 2) == 0)
    {
        drawLine(1, 6, 13, 6);
        drawLine(114, 30, 126, 30);
    }
}

void Ssd1306StatusDisplay::drawStatusAccent(const DisplaySlot& slot, const char* status, int statusX, int statusY, int statusWidth, int64_t now)
{
    StatusScene scene = statusSceneFor(status);
    int leftEdge = clampValue(statusX - 4, 0, DISPLAY_WIDTH - 1);
    int rightEdge = clampValue(statusX + statusWidth + 4, 0, DISPLAY_WIDTH - 1);
    uint8_t quietFrame = static_cast<uint8_t>((now / (DISPLAY_FRAME_INTERVAL * 6)) + slot.index * 13);
    int quietPulse = positiveAbs(sineWave(quietFrame, 96, 8));
    int quietSweep = static_cast<int>((quietFrame * 2) % (DISPLAY_WIDTH + 36)) - 18;
    int leftRailEnd = clampValue(leftEdge - 6, 5, DISPLAY_WIDTH / 2 - 8);
    int rightRailStart = clampValue(rightEdge + 6, DISPLAY_WIDTH / 2 + 8, DISPLAY_WIDTH - 6);
    int leftPulseEnd = clampValue(leftRailEnd + quietPulse / 2, 5, DISPLAY_WIDTH / 2 - 4);
    int rightPulseStart = clampValue(rightRailStart - quietPulse / 2, DISPLAY_WIDTH / 2 + 4, DISPLAY_WIDTH - 6);

    switch(scene)
    {
            case StatusScene::Locked:
                drawLine(5, 14, leftRailEnd, 14);
                drawLine(rightRailStart, 14, DISPLAY_WIDTH - 6, 14);
                drawLine(5, 23, leftRailEnd, 23);
                drawLine(rightRailStart, 23, DISPLAY_WIDTH - 6, 23);
                drawLine(7, 16, leftPulseEnd, 16);
                drawLine(rightPulseStart, 21, DISPLAY_WIDTH - 8, 21);
                return;

            case StatusScene::Unlocked:
            case StatusScene::Open:
                drawLine(5, 15, leftRailEnd, 15);
                drawLine(rightRailStart, 15, DISPLAY_WIDTH - 6, 15);
                drawLine(8 + quietPulse / 3, 24, leftRailEnd, 24);
                drawLine(rightRailStart, 24, DISPLAY_WIDTH - 9 - quietPulse / 3, 24);
                drawLine(quietSweep, 10, quietSweep + 14, 10);
                drawLine(DISPLAY_WIDTH - quietSweep - 14, 28, DISPLAY_WIDTH - quietSweep, 28);
                return;

            case StatusScene::Locking:
                drawLine(5 + quietPulse, 11, leftRailEnd, 11);
                drawLine(rightRailStart, 11, DISPLAY_WIDTH - 6 - quietPulse, 11);
                drawLine(5 + quietPulse / 2, 25, leftRailEnd, 25);
                drawLine(rightRailStart, 25, DISPLAY_WIDTH - 6 - quietPulse / 2, 25);
                drawLine(quietSweep, 29, quietSweep + 12, 29);
                return;

            case StatusScene::Unlocking:
                drawLine(5, 11, leftPulseEnd, 11);
                drawLine(rightPulseStart, 11, DISPLAY_WIDTH - 6, 11);
                drawLine(5, 25, leftRailEnd - quietPulse / 3, 25);
                drawLine(rightRailStart + quietPulse / 3, 25, DISPLAY_WIDTH - 6, 25);
                drawLine(DISPLAY_WIDTH - quietSweep - 12, 7, DISPLAY_WIDTH - quietSweep, 7);
                return;

            case StatusScene::Unlatch:
                drawLine(5, 15, leftEdge, 15);
                drawLine(rightEdge, 15, DISPLAY_WIDTH - 6, 15);
                drawLine(7, 22, leftEdge + quietPulse / 6, 22);
                drawLine(rightEdge - quietPulse / 6, 22, DISPLAY_WIDTH - 8, 22);
                drawLine(quietSweep, 10, quietSweep + 16, 10);
                drawLine(DISPLAY_WIDTH - quietSweep - 16, 27, DISPLAY_WIDTH - quietSweep, 27);
                return;

            case StatusScene::RtoActive:
            {
                int phase = quietPulse / 2;
                drawLine(5, 13, leftRailEnd, 13);
                drawLine(rightRailStart, 13, DISPLAY_WIDTH - 6, 13);
                drawLine(5 + phase, 24, leftRailEnd + phase, 24);
                drawLine(rightRailStart - phase, 24, DISPLAY_WIDTH - 6 - phase, 24);
                return;
            }

            case StatusScene::CmActive:
            {
                int x = (quietFrame * 2) % (DISPLAY_WIDTH + 24) - 12;
                drawLine(5, 12, leftRailEnd, 12);
                drawLine(rightRailStart, 12, DISPLAY_WIDTH - 6, 12);
                drawLine(x, 28, x + 18, 28);
                drawLine(DISPLAY_WIDTH - x - 18, 9, DISPLAY_WIDTH - x, 9);
                return;
            }

            case StatusScene::Opening:
            {
                int halfW = 11 + quietPulse / 4;
                int halfH = 3 + quietPulse / 12;
                drawLine(5, 18 - halfH, leftRailEnd, 18 - halfH);
                drawLine(rightRailStart, 18 - halfH, DISPLAY_WIDTH - 6, 18 - halfH);
                drawLine(5 + quietPulse / 2, 18 + halfH, leftRailEnd, 18 + halfH);
                drawLine(rightRailStart, 18 + halfH, DISPLAY_WIDTH - 6 - quietPulse / 2, 18 + halfH);
                return;
            }

            case StatusScene::Blocked:
                drawLine(5, 12, leftRailEnd, 12);
                drawLine(rightRailStart, 12, DISPLAY_WIDTH - 6, 12);
                drawLine(5, 25, leftRailEnd, 25);
                drawLine(rightRailStart, 25, DISPLAY_WIDTH - 6, 25);
                if((quietFrame % 32) < 16)
                {
                    drawLine(6, 29, leftRailEnd, 29);
                    drawLine(rightRailStart, 7, DISPLAY_WIDTH - 7, 7);
                }
                return;

            case StatusScene::Unknown:
                drawLine(5, 13, leftRailEnd, 13);
                drawLine(rightRailStart, 13, DISPLAY_WIDTH - 6, 13);
                drawLine(9, 24, leftRailEnd - quietPulse / 2, 24);
                drawLine(rightRailStart + quietPulse / 2, 24, DISPLAY_WIDTH - 10, 24);
                return;

        default:
            drawLine(7, 18, leftEdge, 18);
            drawLine(rightEdge, 18, DISPLAY_WIDTH - 8, 18);
            return;
    }
}

void Ssd1306StatusDisplay::drawPerspectivePortal(int centerX, int centerY, uint16_t phase, uint8_t layers, int twist, int spread)
{
    if(layers == 0)
    {
        return;
    }

    spread = clampValue(spread, 10, 100);
    int layerStep = 96 / layers;
    for(uint8_t layer = 0; layer < layers; layer++)
    {
        int depth = (phase * 3 + layer * layerStep) % 96;
        int halfW = 2 + (depth * 60 * spread) / (96 * 100);
        int halfH = 1 + (depth * 15 * spread) / (96 * 100);
        int bend = sineWave(phase + layer * 9, 96, positiveAbs(twist));
        if(twist < 0)
        {
            bend = -bend;
        }
        int cx = centerX + (bend * (96 - depth)) / 96;
        int cy = centerY + sineWave(phase + layer * 7, 128, 1);

        drawLine(cx, cy - halfH, cx + halfW, cy);
        drawLine(cx + halfW, cy, cx, cy + halfH);
        drawLine(cx, cy + halfH, cx - halfW, cy);
        drawLine(cx - halfW, cy, cx, cy - halfH);
    }
}

void Ssd1306StatusDisplay::drawSineRibbon(int centerY, int amplitude, int phase, int wavelength, uint8_t thickness)
{
    wavelength = clampValue(wavelength, 16, 192);
    thickness = static_cast<uint8_t>(clampValue(thickness, 1, 3));
    int previousX = 0;
    int previousY = centerY + sineWave(phase, wavelength, amplitude);
    for(int x = 2; x < DISPLAY_WIDTH; x += 2)
    {
        int y = centerY + sineWave(phase + x, wavelength, amplitude);
        for(uint8_t offset = 0; offset < thickness; offset++)
        {
            drawLine(previousX, previousY + offset, x, y + offset);
        }
        previousX = x;
        previousY = y;
    }
}

void Ssd1306StatusDisplay::drawWaveField3d(const DisplaySlot& slot, uint16_t phase, int amplitude, int strength, int twist)
{
    constexpr uint8_t DEPTH_LAYERS = 7;
    constexpr uint8_t WAVE_POINTS = 19;
    ProjectedPoint3d mesh[DEPTH_LAYERS][WAVE_POINTS];

    amplitude = clampValue(amplitude, 2, 18);
    strength = clampValue(strength, 0, 100);
    twist = clampValue(twist, -10, 10);

    bool stackedCanvas = _canvasHeight > DISPLAY_HEIGHT;
    int sceneIndex = stackedCanvas ? 0 : slot.index;
    int centerY = stackedCanvas ? STACKED_DISPLAY_HEIGHT / 2 : 18;
    int depthStart = stackedCanvas ? -33 : -22;
    int depthStep = stackedCanvas ? 11 : 7;
    int angleX = (stackedCanvas ? 7 : 5) + sineWave(phase, 384, 1);
    int twistAmount = positiveAbs(twist);
    int angleY = sineWave(phase + sceneIndex * 37, 448, twistAmount);
    if(twist < 0)
    {
        angleY = -angleY;
    }
    int angleZ = sineWave(phase + 71, 512, stackedCanvas ? 1 : 2);
    int focalLength = stackedCanvas ? 106 : 84;
    int cameraDistance = stackedCanvas ? 92 : 88;

    for(uint8_t depth = 0; depth < DEPTH_LAYERS; depth++)
    {
        int z = depthStart + depth * depthStep;
        for(uint8_t column = 0; column < WAVE_POINTS; column++)
        {
            int x = -63 + column * 7;
            int primary = sineWave(phase * 2 + column * 5 - depth * 9, 96, amplitude);
            int crossWave = sineWave(phase + column * 3 + depth * 13, 160, amplitude / 2);
            int depthRoll = sineWave(phase + depth * 15, 192, 1 + twistAmount / 3);
            Point3d point =
            {
                static_cast<int16_t>(x),
                static_cast<int16_t>(primary + crossWave + depthRoll),
                static_cast<int16_t>(z)
            };
            mesh[depth][column] = projectPoint3d(point, angleX, angleY, angleZ,
                DISPLAY_WIDTH / 2, centerY, focalLength, cameraDistance);
        }
    }

    for(int depth = DEPTH_LAYERS - 1; depth >= 0; depth--)
    {
        for(uint8_t column = 0; column + 1 < WAVE_POINTS; column++)
        {
            const ProjectedPoint3d& left = mesh[depth][column];
            const ProjectedPoint3d& right = mesh[depth][column + 1];
            if(left.visible && right.visible)
            {
                drawLine(left.x, left.y, right.x, right.y);
                if(strength > 82 && depth < 2)
                {
                    drawLine(left.x, left.y + 1, right.x, right.y + 1);
                }
            }
        }

        if(depth + 1 >= DEPTH_LAYERS)
        {
            continue;
        }

        uint8_t connectorStep = strength > 72 ? 2 : (strength > 42 ? 3 : 4);
        for(uint8_t column = depth & 1; column < WAVE_POINTS; column += connectorStep)
        {
            const ProjectedPoint3d& nearPoint = mesh[depth][column];
            const ProjectedPoint3d& farPoint = mesh[depth + 1][column];
            if(nearPoint.visible && farPoint.visible)
            {
                drawLine(nearPoint.x, nearPoint.y, farPoint.x, farPoint.y);
            }
        }
    }

    if(strength > 86)
    {
        uint8_t dither = static_cast<uint8_t>(1 + (strength - 86) / 7);
        for(uint8_t depth = 0; depth < 2; depth++)
        {
            for(uint8_t column = 1; column + 1 < WAVE_POINTS; column += 4)
            {
                const ProjectedPoint3d& a = mesh[depth][column];
                const ProjectedPoint3d& b = mesh[depth][column + 1];
                const ProjectedPoint3d& c = mesh[depth + 1][column + 1];
                if(a.visible && b.visible && c.visible)
                {
                    fillDitheredTriangle(a.x, a.y, b.x, b.y, c.x, c.y,
                        dither, static_cast<uint8_t>(phase + column));
                }
            }
        }
    }
}

void Ssd1306StatusDisplay::fillDitheredRect(int x0, int y0, int x1, int y1, uint8_t level, uint8_t phase)
{
    if(level == 0)
    {
        return;
    }
    if(level >= 16)
    {
        fillRect(x0, y0, x1, y1, true);
        return;
    }
    if(x0 > x1)
    {
        int temp = x0;
        x0 = x1;
        x1 = temp;
    }
    if(y0 > y1)
    {
        int temp = y0;
        y0 = y1;
        y1 = temp;
    }

    x0 = clampValue(x0, 0, DISPLAY_WIDTH - 1);
    x1 = clampValue(x1, 0, DISPLAY_WIDTH - 1);
    y0 = clampValue(y0, 0, _canvasHeight - 1);
    y1 = clampValue(y1, 0, _canvasHeight - 1);
    for(int y = y0; y <= y1; y++)
    {
        for(int x = x0; x <= x1; x++)
        {
            uint8_t index = static_cast<uint8_t>((((y + phase) & 3) << 2) | ((x + phase) & 3));
            if(BAYER4X4[index] < level)
            {
                setPixel(x, y);
            }
        }
    }
}

void Ssd1306StatusDisplay::fillDitheredTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint8_t level, uint8_t phase)
{
    level = static_cast<uint8_t>(clampValue(level, 0, 16));
    if(level == 0)
    {
        return;
    }

    int minimumX = clampValue(x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2), 0, DISPLAY_WIDTH - 1);
    int maximumX = clampValue(x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2), 0, DISPLAY_WIDTH - 1);
    int minimumY = clampValue(y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2), 0, _canvasHeight - 1);
    int maximumY = clampValue(y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2), 0, _canvasHeight - 1);
    int area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if(area == 0)
    {
        return;
    }

    for(int y = minimumY; y <= maximumY; y++)
    {
        for(int x = minimumX; x <= maximumX; x++)
        {
            int edge0 = (x2 - x1) * (y - y1) - (y2 - y1) * (x - x1);
            int edge1 = (x0 - x2) * (y - y2) - (y0 - y2) * (x - x2);
            int edge2 = (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0);
            bool inside = area > 0
                ? edge0 >= 0 && edge1 >= 0 && edge2 >= 0
                : edge0 <= 0 && edge1 <= 0 && edge2 <= 0;
            if(!inside)
            {
                continue;
            }

            uint8_t index = static_cast<uint8_t>((((y + phase) & 3) << 2) | ((x + phase) & 3));
            if(BAYER4X4[index] < level)
            {
                setPixel(x, y);
            }
        }
    }
}

void Ssd1306StatusDisplay::drawLockMechanism3d(const DisplaySlot& slot, uint16_t phase, int openProgress, int strength)
{
    openProgress = clampValue(openProgress, 0, 100);
    strength = clampValue(strength, 0, 100);
    bool stackedCanvas = _canvasHeight > DISPLAY_HEIGHT;
    int sceneIndex = stackedCanvas ? 0 : slot.index;
    int centerY = stackedCanvas ? STACKED_DISPLAY_HEIGHT / 2 : 18;
    int angleX = 3 + sineWave(phase, 160, 2);
    int angleY = static_cast<int>(phase / 2) + sceneIndex * 7;
    int angleZ = sineWave(phase, 192, 2);
    int focalLength = 62 + (strength * 30) / 100;
    if(stackedCanvas)
    {
        focalLength = (focalLength * 165) / 100;
    }
    constexpr int cameraDistance = 76;

    static const int8_t BOX_SIGNS[8][3] =
    {
        {-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
        {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}
    };
    static const uint8_t BOX_EDGES[12][2] =
    {
        {0, 1}, {1, 2}, {2, 3}, {3, 0},
        {4, 5}, {5, 6}, {6, 7}, {7, 4},
        {0, 4}, {1, 5}, {2, 6}, {3, 7}
    };
    static const uint8_t BOX_FACES[6][4] =
    {
        {0, 1, 2, 3}, {4, 5, 6, 7}, {0, 3, 7, 4},
        {1, 2, 6, 5}, {0, 1, 5, 4}, {3, 2, 6, 7}
    };

    int boltCenterX = 21 - (openProgress * 11) / 100;
    ProjectedPoint3d bolt[8];
    for(uint8_t vertex = 0; vertex < 8; vertex++)
    {
        Point3d point =
        {
            static_cast<int16_t>(boltCenterX + BOX_SIGNS[vertex][0] * 11),
            static_cast<int16_t>(BOX_SIGNS[vertex][1] * 5),
            static_cast<int16_t>(BOX_SIGNS[vertex][2] * 5)
        };
        bolt[vertex] = projectPoint3d(point, angleX, angleY, angleZ, 64, centerY, focalLength, cameraDistance);
    }

    int nearestFace = 0;
    int nearestDepth = 32767;
    for(uint8_t face = 0; face < 6; face++)
    {
        int depth = 0;
        bool visible = true;
        for(uint8_t corner = 0; corner < 4; corner++)
        {
            const ProjectedPoint3d& point = bolt[BOX_FACES[face][corner]];
            depth += point.depth;
            visible = visible && point.visible;
        }
        if(visible && depth < nearestDepth)
        {
            nearestDepth = depth;
            nearestFace = face;
        }
    }

    const uint8_t* face = BOX_FACES[nearestFace];
    uint8_t boltDither = static_cast<uint8_t>(1 + (strength * 3) / 100);
    fillDitheredTriangle(bolt[face[0]].x, bolt[face[0]].y, bolt[face[1]].x, bolt[face[1]].y,
        bolt[face[2]].x, bolt[face[2]].y, boltDither, static_cast<uint8_t>(phase));
    fillDitheredTriangle(bolt[face[0]].x, bolt[face[0]].y, bolt[face[2]].x, bolt[face[2]].y,
        bolt[face[3]].x, bolt[face[3]].y, boltDither, static_cast<uint8_t>(phase));
    for(const auto& edge : BOX_EDGES)
    {
        if(bolt[edge[0]].visible && bolt[edge[1]].visible)
        {
            drawLine(bolt[edge[0]].x, bolt[edge[0]].y, bolt[edge[1]].x, bolt[edge[1]].y);
        }
    }

    constexpr uint8_t SEGMENTS = 8;
    constexpr int RADIUS = 13;
    constexpr int HALF_DEPTH = 7;
    ProjectedPoint3d cylinder[SEGMENTS][2];
    int frontDepth = 0;
    int backDepth = 0;
    for(uint8_t segment = 0; segment < SEGMENTS; segment++)
    {
        int x = (lutCos(segment * 8) * RADIUS) / 127;
        int y = (lutSin(segment * 8) * RADIUS) / 127;
        Point3d front = {static_cast<int16_t>(x), static_cast<int16_t>(y), -HALF_DEPTH};
        Point3d back = {static_cast<int16_t>(x), static_cast<int16_t>(y), HALF_DEPTH};
        cylinder[segment][0] = projectPoint3d(front, angleX, angleY, angleZ, 64, centerY, focalLength, cameraDistance);
        cylinder[segment][1] = projectPoint3d(back, angleX, angleY, angleZ, 64, centerY, focalLength, cameraDistance);
        frontDepth += cylinder[segment][0].depth;
        backDepth += cylinder[segment][1].depth;
    }

    uint8_t nearCap = frontDepth <= backDepth ? 0 : 1;
    uint8_t farCap = nearCap == 0 ? 1 : 0;
    for(uint8_t segment = 0; segment < SEGMENTS; segment++)
    {
        uint8_t next = static_cast<uint8_t>((segment + 1) % SEGMENTS);
        drawLine(cylinder[segment][farCap].x, cylinder[segment][farCap].y,
            cylinder[next][farCap].x, cylinder[next][farCap].y);
        if((segment & 1) == 0)
        {
            drawLine(cylinder[segment][0].x, cylinder[segment][0].y,
                cylinder[segment][1].x, cylinder[segment][1].y);
        }
    }

    int capZ = nearCap == 0 ? -HALF_DEPTH : HALF_DEPTH;
    Point3d capCenterPoint = {0, 0, static_cast<int16_t>(capZ)};
    ProjectedPoint3d capCenter = projectPoint3d(capCenterPoint, angleX, angleY, angleZ, 64, centerY, focalLength, cameraDistance);
    uint8_t capDither = static_cast<uint8_t>(1 + (strength * 3) / 100);
    for(uint8_t segment = 0; segment < SEGMENTS; segment++)
    {
        uint8_t next = static_cast<uint8_t>((segment + 1) % SEGMENTS);
        fillDitheredTriangle(capCenter.x, capCenter.y, cylinder[segment][nearCap].x, cylinder[segment][nearCap].y,
            cylinder[next][nearCap].x, cylinder[next][nearCap].y, capDither, static_cast<uint8_t>(phase + segment));
        drawLine(cylinder[segment][nearCap].x, cylinder[segment][nearCap].y,
            cylinder[next][nearCap].x, cylinder[next][nearCap].y);
    }

    Point3d keyTopPoint = {0, 5, static_cast<int16_t>(capZ)};
    Point3d keyBottomPoint = {0, -3, static_cast<int16_t>(capZ)};
    Point3d keyLeftPoint = {-3, -3, static_cast<int16_t>(capZ)};
    Point3d keyRightPoint = {3, -3, static_cast<int16_t>(capZ)};
    ProjectedPoint3d keyTop = projectPoint3d(keyTopPoint, angleX, angleY, angleZ, 64, centerY, focalLength, cameraDistance);
    ProjectedPoint3d keyBottom = projectPoint3d(keyBottomPoint, angleX, angleY, angleZ, 64, centerY, focalLength, cameraDistance);
    ProjectedPoint3d keyLeft = projectPoint3d(keyLeftPoint, angleX, angleY, angleZ, 64, centerY, focalLength, cameraDistance);
    ProjectedPoint3d keyRight = projectPoint3d(keyRightPoint, angleX, angleY, angleZ, 64, centerY, focalLength, cameraDistance);
    drawLine(keyTop.x, keyTop.y, keyBottom.x, keyBottom.y);
    drawLine(keyLeft.x, keyLeft.y, keyRight.x, keyRight.y);
}

void Ssd1306StatusDisplay::drawDoorway3d(const DisplaySlot& slot, uint16_t phase, int openProgress, int strength)
{
    openProgress = clampValue(openProgress, 0, 100);
    strength = clampValue(strength, 0, 100);
    bool stackedCanvas = _canvasHeight > DISPLAY_HEIGHT;
    int sceneIndex = stackedCanvas ? 0 : slot.index;
    int centerY = stackedCanvas ? STACKED_DISPLAY_HEIGHT / 2 : 18;
    int cameraYaw = sineWave(phase, 160, 3);
    if(sceneIndex != 0)
    {
        cameraYaw = -cameraYaw;
    }
    int cameraPitch = 2 + sineWave(phase + 31, 192, 1);
    int focalLength = 62 + (strength * 34) / 100;
    if(stackedCanvas)
    {
        focalLength = (focalLength * 160) / 100;
    }
    constexpr int cameraDistance = 82;

    static const Point3d FRAME_POINTS[8] =
    {
        {-23, -12, -8}, {23, -12, -8}, {23, 12, -8}, {-23, 12, -8},
        {-15, -9, 20}, {15, -9, 20}, {15, 9, 20}, {-15, 9, 20}
    };
    ProjectedPoint3d frame[8];
    for(uint8_t vertex = 0; vertex < 8; vertex++)
    {
        frame[vertex] = projectPoint3d(FRAME_POINTS[vertex], cameraPitch, cameraYaw, 0,
            64, centerY, focalLength, cameraDistance);
    }

    for(uint8_t corner = 0; corner < 4; corner++)
    {
        uint8_t next = static_cast<uint8_t>((corner + 1) % 4);
        drawLine(frame[corner + 4].x, frame[corner + 4].y, frame[next + 4].x, frame[next + 4].y);
        drawLine(frame[corner].x, frame[corner].y, frame[corner + 4].x, frame[corner + 4].y);
    }
    for(uint8_t corner = 0; corner < 4; corner++)
    {
        uint8_t next = static_cast<uint8_t>((corner + 1) % 4);
        drawLine(frame[corner].x, frame[corner].y, frame[next].x, frame[next].y);
    }

    int doorAngle = (openProgress * 16) / 100;
    if(sceneIndex != 0)
    {
        doorAngle = -doorAngle;
    }
    int doorSin = lutSin(doorAngle);
    int doorCos = lutCos(doorAngle);
    constexpr int HINGE_X = -20;
    constexpr int DOOR_WIDTH = 40;
    Point3d doorPoints[4];
    for(uint8_t corner = 0; corner < 4; corner++)
    {
        int across = (corner == 1 || corner == 2) ? DOOR_WIDTH : 0;
        int y = corner < 2 ? -10 : 10;
        doorPoints[corner].x = static_cast<int16_t>(HINGE_X + (across * doorCos) / 127);
        doorPoints[corner].y = static_cast<int16_t>(y);
        doorPoints[corner].z = static_cast<int16_t>(-7 + (across * doorSin) / 127);
    }

    ProjectedPoint3d door[4];
    for(uint8_t corner = 0; corner < 4; corner++)
    {
        door[corner] = projectPoint3d(doorPoints[corner], cameraPitch, cameraYaw, 0,
            64, centerY, focalLength, cameraDistance);
    }
    uint8_t doorDither = static_cast<uint8_t>(2 + (strength * 2) / 100);
    fillDitheredTriangle(door[0].x, door[0].y, door[1].x, door[1].y, door[2].x, door[2].y,
        doorDither, static_cast<uint8_t>(phase));
    fillDitheredTriangle(door[0].x, door[0].y, door[2].x, door[2].y, door[3].x, door[3].y,
        doorDither, static_cast<uint8_t>(phase));
    for(uint8_t corner = 0; corner < 4; corner++)
    {
        uint8_t next = static_cast<uint8_t>((corner + 1) % 4);
        drawLine(door[corner].x, door[corner].y, door[next].x, door[next].y);
    }

    int knobAcross = 33;
    Point3d knobPoint =
    {
        static_cast<int16_t>(HINGE_X + (knobAcross * doorCos) / 127),
        0,
        static_cast<int16_t>(-8 + (knobAcross * doorSin) / 127)
    };
    ProjectedPoint3d knob = projectPoint3d(knobPoint, cameraPitch, cameraYaw, 0,
        64, centerY, focalLength, cameraDistance);
    setPixel(knob.x, knob.y);
    setPixel(knob.x + 1, knob.y);
}

void Ssd1306StatusDisplay::drawRing3d(const DisplaySlot& slot, uint16_t phase, int scale, int strength)
{
    constexpr uint8_t MAJOR_SEGMENTS = 12;
    constexpr uint8_t MINOR_SEGMENTS = 4;
    constexpr int MAJOR_RADIUS = 18;
    constexpr int MINOR_RADIUS = 4;
    scale = clampValue(scale, 35, 135);
    strength = clampValue(strength, 0, 100);
    bool stackedCanvas = _canvasHeight > DISPLAY_HEIGHT;
    int sceneIndex = stackedCanvas ? 0 : slot.index;
    int centerY = stackedCanvas ? STACKED_DISPLAY_HEIGHT / 2 : 18;
    int angleX = 7 + static_cast<int>(phase / 3);
    int angleY = static_cast<int>(phase / 2) + sceneIndex * 9;
    int angleZ = static_cast<int>(phase / 7);
    int focalLength = (82 * scale) / 100;
    if(stackedCanvas)
    {
        focalLength = (focalLength * 155) / 100;
    }
    constexpr int cameraDistance = 80;

    ProjectedPoint3d torus[MAJOR_SEGMENTS][MINOR_SEGMENTS];
    for(uint8_t major = 0; major < MAJOR_SEGMENTS; major++)
    {
        int majorAngle = (major * 64) / MAJOR_SEGMENTS;
        int majorSin = lutSin(majorAngle);
        int majorCos = lutCos(majorAngle);
        for(uint8_t minor = 0; minor < MINOR_SEGMENTS; minor++)
        {
            int minorAngle = minor * 16;
            int radial = MAJOR_RADIUS + (MINOR_RADIUS * lutCos(minorAngle)) / 127;
            Point3d point =
            {
                static_cast<int16_t>((radial * majorCos) / 127),
                static_cast<int16_t>((radial * majorSin) / 127),
                static_cast<int16_t>((MINOR_RADIUS * lutSin(minorAngle)) / 127)
            };
            torus[major][minor] = projectPoint3d(point, angleX, angleY, angleZ,
                64, centerY, focalLength, cameraDistance);
        }
    }

    for(uint8_t minor = 0; minor < MINOR_SEGMENTS; minor += 2)
    {
        for(uint8_t major = 0; major < MAJOR_SEGMENTS; major++)
        {
            uint8_t next = static_cast<uint8_t>((major + 1) % MAJOR_SEGMENTS);
            drawLine(torus[major][minor].x, torus[major][minor].y,
                torus[next][minor].x, torus[next][minor].y);
        }
    }

    uint8_t crossStep = strength > 45 ? 3 : 6;
    for(uint8_t major = 0; major < MAJOR_SEGMENTS; major += crossStep)
    {
        for(uint8_t minor = 0; minor < MINOR_SEGMENTS; minor++)
        {
            uint8_t next = static_cast<uint8_t>((minor + 1) % MINOR_SEGMENTS);
            drawLine(torus[major][minor].x, torus[major][minor].y,
                torus[major][next].x, torus[major][next].y);
        }
    }

    int closestMajor = 0;
    int closestDepth = 32767;
    for(uint8_t major = 0; major < MAJOR_SEGMENTS; major++)
    {
        int depth = torus[major][0].depth + torus[major][1].depth
            + torus[major][2].depth + torus[major][3].depth;
        if(depth < closestDepth)
        {
            closestDepth = depth;
            closestMajor = major;
        }
    }
    uint8_t nextMajor = static_cast<uint8_t>((closestMajor + 1) % MAJOR_SEGMENTS);
    uint8_t dither = static_cast<uint8_t>(1 + (strength * 2) / 100);
    fillDitheredTriangle(torus[closestMajor][0].x, torus[closestMajor][0].y,
        torus[nextMajor][0].x, torus[nextMajor][0].y, torus[nextMajor][1].x, torus[nextMajor][1].y,
        dither, static_cast<uint8_t>(phase));
    fillDitheredTriangle(torus[closestMajor][0].x, torus[closestMajor][0].y,
        torus[nextMajor][1].x, torus[nextMajor][1].y, torus[closestMajor][1].x, torus[closestMajor][1].y,
        dither, static_cast<uint8_t>(phase));
}

void Ssd1306StatusDisplay::drawStatusCore3d(const DisplaySlot& slot, uint16_t phase, int strength)
{
    strength = clampValue(strength, 0, 100);
    bool stackedCanvas = _canvasHeight > DISPLAY_HEIGHT;
    int sceneIndex = stackedCanvas ? 0 : slot.index;
    int centerY = stackedCanvas ? STACKED_DISPLAY_HEIGHT / 2 : 18;
    int angleX = static_cast<int>(phase / 3) + 5;
    int angleY = static_cast<int>(phase / 2) + sceneIndex * 7;
    int angleZ = static_cast<int>(phase / 5);
    int focalLength = 72 + (strength * 20) / 100;
    if(stackedCanvas)
    {
        focalLength = (focalLength * 145) / 100;
    }
    constexpr int cameraDistance = 84;

    static const Point3d OCTAHEDRON[6] =
    {
        {18, 0, 0}, {-18, 0, 0}, {0, 18, 0},
        {0, -18, 0}, {0, 0, 18}, {0, 0, -18}
    };
    static const uint8_t OCTAHEDRON_EDGES[12][2] =
    {
        {2, 0}, {2, 1}, {2, 4}, {2, 5},
        {3, 0}, {3, 1}, {3, 4}, {3, 5},
        {0, 4}, {4, 1}, {1, 5}, {5, 0}
    };
    static const uint8_t OCTAHEDRON_FACES[8][3] =
    {
        {2, 0, 4}, {2, 4, 1}, {2, 1, 5}, {2, 5, 0},
        {3, 4, 0}, {3, 1, 4}, {3, 5, 1}, {3, 0, 5}
    };

    ProjectedPoint3d shell[6];
    for(uint8_t vertex = 0; vertex < 6; vertex++)
    {
        shell[vertex] = projectPoint3d(OCTAHEDRON[vertex], angleX, angleY, angleZ,
            64, centerY, focalLength, cameraDistance);
    }

    int nearestFace = 0;
    int nearestDepth = 32767;
    for(uint8_t face = 0; face < 8; face++)
    {
        int depth = shell[OCTAHEDRON_FACES[face][0]].depth
            + shell[OCTAHEDRON_FACES[face][1]].depth
            + shell[OCTAHEDRON_FACES[face][2]].depth;
        if(depth < nearestDepth)
        {
            nearestDepth = depth;
            nearestFace = face;
        }
    }
    const uint8_t* face = OCTAHEDRON_FACES[nearestFace];
    uint8_t shellDither = static_cast<uint8_t>(1 + (strength * 3) / 100);
    fillDitheredTriangle(shell[face[0]].x, shell[face[0]].y, shell[face[1]].x, shell[face[1]].y,
        shell[face[2]].x, shell[face[2]].y, shellDither, static_cast<uint8_t>(phase));
    for(const auto& edge : OCTAHEDRON_EDGES)
    {
        drawLine(shell[edge[0]].x, shell[edge[0]].y, shell[edge[1]].x, shell[edge[1]].y);
    }

    static const int8_t CUBE_SIGNS[8][3] =
    {
        {-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
        {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}
    };
    static const uint8_t CUBE_EDGES[12][2] =
    {
        {0, 1}, {1, 2}, {2, 3}, {3, 0},
        {4, 5}, {5, 6}, {6, 7}, {7, 4},
        {0, 4}, {1, 5}, {2, 6}, {3, 7}
    };
    ProjectedPoint3d cube[8];
    for(uint8_t vertex = 0; vertex < 8; vertex++)
    {
        Point3d point =
        {
            static_cast<int16_t>(CUBE_SIGNS[vertex][0] * 7),
            static_cast<int16_t>(CUBE_SIGNS[vertex][1] * 7),
            static_cast<int16_t>(CUBE_SIGNS[vertex][2] * 7)
        };
        cube[vertex] = projectPoint3d(point, angleX + 7, angleY - 5, angleZ + 9,
            64, centerY, focalLength, cameraDistance);
    }
    for(const auto& edge : CUBE_EDGES)
    {
        drawLine(cube[edge[0]].x, cube[edge[0]].y, cube[edge[1]].x, cube[edge[1]].y);
    }

    constexpr uint8_t ORBIT_SEGMENTS = 12;
    uint8_t orbitCount = strength > 70 ? 3 : 2;
    for(uint8_t orbit = 0; orbit < orbitCount; orbit++)
    {
        ProjectedPoint3d ring[ORBIT_SEGMENTS];
        for(uint8_t segment = 0; segment < ORBIT_SEGMENTS; segment++)
        {
            int angle = (segment * 64) / ORBIT_SEGMENTS;
            int horizontal = (lutCos(angle) * 23) / 127;
            int vertical = (lutSin(angle) * 23) / 127;
            Point3d point = {};
            if(orbit == 0)
            {
                point.x = static_cast<int16_t>(horizontal);
                point.y = static_cast<int16_t>(vertical);
            }
            else if(orbit == 1)
            {
                point.x = static_cast<int16_t>(horizontal);
                point.z = static_cast<int16_t>(vertical);
            }
            else
            {
                point.y = static_cast<int16_t>(horizontal);
                point.z = static_cast<int16_t>(vertical);
            }
            ring[segment] = projectPoint3d(point, angleX, angleY, angleZ,
                64, centerY, focalLength, cameraDistance);
        }
        for(uint8_t segment = 0; segment < ORBIT_SEGMENTS; segment++)
        {
            uint8_t next = static_cast<uint8_t>((segment + 1) % ORBIT_SEGMENTS);
            drawLine(ring[segment].x, ring[segment].y, ring[next].x, ring[next].y);
        }
    }
}

void Ssd1306StatusDisplay::drawAeroEnvironment(uint16_t frame, int strength)
{
    strength = clampValue(strength, 0, 100);
    int lensRadiusX = 29 + positiveAbs(sineWave(frame, 320, 4));
    int lensRadiusY = 15 + positiveAbs(sineWave(frame + 47, 384, 3));
    drawEllipse(64, 32, lensRadiusX, lensRadiusY);
    drawEllipse(61, 29, lensRadiusX - 7, lensRadiusY - 5, 16, 12);
    if(strength > 60)
    {
        drawEllipse(67, 35, lensRadiusX - 9, lensRadiusY - 7, 48, 9);
    }

    static const uint8_t DROP_X[] = {10, 27, 45, 63, 82, 103, 119};
    static const uint8_t DROP_OFFSET[] = {7, 43, 19, 68, 31, 55, 2};
    static const uint8_t DROP_SPEED[] = {2, 3, 2, 4, 3, 2, 3};
    for(uint8_t drop = 0; drop < sizeof(DROP_X); drop++)
    {
        int travel = ((frame * DROP_SPEED[drop]) / 4 + DROP_OFFSET[drop]) % 76;
        int y = travel - 14;
        int x = DROP_X[drop] + sineWave(frame + drop * 29, 320, 2);
        if(y < 31)
        {
            int length = 3 + drop % 3;
            drawLine(x, y, x - 1, y + length);
            if((drop & 1) == 0)
            {
                setPixel(x, y + length - 1);
            }
        }
        else if(y < 41)
        {
            int age = y - 31;
            drawEllipse(x, 34, 2 + age * 2, 1 + age / 4);
        }
    }

    for(uint8_t ray = 0; ray < 7; ray++)
    {
        int x = 10 + ray * 18;
        int bend = sineWave(frame + ray * 31, 288, 4);
        drawLine(x, 38, x + bend, 47);
        drawLine(x + bend, 47, x - bend / 2, 56);
    }
    drawSineRibbon(43, 2, frame + 37, 144, 1);
    drawSineRibbon(52, 1, frame + 91, 176, 1);

    int crestX = static_cast<int>((frame / 2) % (DISPLAY_WIDTH + 64)) - 32;
    int previousDistance = positiveAbs(crestX);
    int previousLift = previousDistance < 20 ? ((20 - previousDistance) * 8) / 20 : 0;
    int previousY = 33 + sineWave(frame, 112, 2) + sineWave(frame * 2, 224, 1) - previousLift;
    int previousDeepY = 38 + sineWave(frame + 42, 136, 2);
    for(int x = 2; x < DISPLAY_WIDTH; x += 2)
    {
        int distance = positiveAbs(x - crestX);
        int lift = distance < 20 ? ((20 - distance) * 8) / 20 : 0;
        int y = 33 + sineWave(frame + x, 112, 2) + sineWave(frame * 2 + x * 2, 224, 1) - lift;
        int deepY = 38 + sineWave(frame + x + 42, 136, 2);
        drawLine(x - 2, previousY, x, y);
        drawLine(x - 2, previousDeepY, x, deepY);
        previousY = y;
        previousDeepY = deepY;
    }

    if(crestX > -12 && crestX < DISPLAY_WIDTH + 4)
    {
        drawEllipse(crestX + 7, 28, 10, 5, 40, 34);
        int foamY = 27 + sineWave(frame, 96, 1);
        drawLine(crestX - 8, foamY + 2, crestX - 3, foamY);
        drawLine(crestX + 12, foamY, crestX + 17, foamY + 1);
        drawLine(crestX + 19, foamY + 2, crestX + 23, foamY + 2);
    }
}

void Ssd1306StatusDisplay::drawTransitionSequence(const DisplaySlot& slot, const char* previousStatus, const char* currentStatus, int progress, int64_t now)
{
    uint16_t frame = static_cast<uint16_t>((now / DISPLAY_FRAME_INTERVAL) + slot.index * 23);
    StatusScene previousScene = statusSceneFor(previousStatus);
    StatusScene currentScene = statusSceneFor(currentStatus);
    int exitProgress = easeInOutPercent(segmentProgress(progress, 0, 28));
    int motifIn = easeInOutPercent(segmentProgress(progress, 12, 44));
    int motifOut = 100 - easeInOutPercent(segmentProgress(progress, 72, 100));
    int motifStrength = motifIn < motifOut ? motifIn : motifOut;
    int revealProgress = easeInOutPercent(segmentProgress(progress, 56, 100));

    int railHalf = progress < 52
        ? 58 - (exitProgress * 46) / 100
        : 12 + (revealProgress * 46) / 100;
    drawLine(64 - railHalf, 8, 59, 8);
    drawLine(69, 8, 64 + railHalf, 8);
    drawLine(64 - railHalf, 28, 59, 28);
    drawLine(69, 28, 64 + railHalf, 28);

    int sceneAmplitude;
    int sceneStrength;
    int sceneTwist;
    int sceneSpeed;
    waveProfileForScene(currentScene, sceneAmplitude, sceneStrength, sceneTwist, sceneSpeed);
    int waveAmplitude = 3 + (sceneAmplitude * motifStrength) / 100;
    int waveStrength = 24 + (sceneStrength * motifStrength) / 100;
    drawWaveField3d(slot, static_cast<uint16_t>(frame * sceneSpeed), waveAmplitude,
        waveStrength, slot.index == 0 ? sceneTwist : -sceneTwist);

    int flashDistance = positiveAbs(progress - 50);
    if(flashDistance < 9)
    {
        int peak = previousScene == currentScene ? 9 : 13;
        uint8_t level = static_cast<uint8_t>(((9 - flashDistance) * peak) / 9);
        fillDitheredRect(18, 10, 109, 26, level, slot.index);
    }

    int sweep = (easeInOutPercent(progress) * (DISPLAY_WIDTH + 32)) / 100 - 16;
    drawLine(sweep - 18, 6, sweep, 6);
    drawLine(DISPLAY_WIDTH - 1 - sweep, 30, DISPLAY_WIDTH + 17 - sweep, 30);
}

void Ssd1306StatusDisplay::drawStatusChangeAnimation(const DisplaySlot& slot, const char* title, const char* previousStatus, const char* currentStatus, int64_t now)
{
    int64_t started = slot.index == 0 ? _openerAnimationStarted : _lockAnimationStarted;
    int elapsed = clampValue(static_cast<int>(now - started), 0, static_cast<int>(STATUS_CHANGE_ANIMATION_MS));
    int progress = (elapsed * 100) / STATUS_CHANGE_ANIMATION_MS;
    int exitProgress = easeInOutPercent(segmentProgress(progress, 0, 34));
    int revealProgress = easeInOutPercent(segmentProgress(progress, 60, 94));
    int previousWidth = bigTextWidth(previousStatus);
    int currentWidth = bigTextWidth(currentStatus);
    int previousX = (DISPLAY_WIDTH - previousWidth) / 2;
    int currentX = (DISPLAY_WIDTH - currentWidth) / 2;
    uint16_t frame = static_cast<uint16_t>((now / DISPLAY_FRAME_INTERVAL) + slot.index * 17);
    int titleOffset = sineWave(frame, 160, 1);

    drawTransitionSequence(slot, previousStatus, currentStatus, progress, now);
    fillRect(0, 0, DISPLAY_WIDTH - 1, 7, false);
    drawTextCentered(0, title, static_cast<int8_t>(titleOffset));

    if(progress < 40)
    {
        int halfReveal = (previousWidth * (100 - exitProgress)) / 200;
        int center = DISPLAY_WIDTH / 2;
        fillRect(center - halfReveal - 3, 10, center + halfReveal + 3, 27, false);
        drawBigTextClipped(previousX, 12, previousStatus, center - halfReveal, center + halfReveal);
    }
    if(progress > 56)
    {
        int halfReveal = (currentWidth * revealProgress) / 200;
        int center = DISPLAY_WIDTH / 2;
        int settle = ((100 - revealProgress) * 3) / 100;
        int currentY = 12 + sineWave(frame + 19, 48, settle);
        fillRect(center - halfReveal - 3, 10, center + halfReveal + 3, 27, false);
        drawBigTextClipped(currentX, currentY, currentStatus, center - halfReveal, center + halfReveal);
        if(revealProgress > 75)
        {
            clearTextScan(currentX, currentY, currentWidth, 14, static_cast<uint8_t>(frame + 29));
        }
    }
}

void Ssd1306StatusDisplay::flushSlot(const DisplaySlot& slot)
{
    if(!slot.initialized)
    {
        return;
    }

    TwoWire& wire = wireForSlot(slot);
    wire.beginTransmission(slot.address);
    wire.write(0x00);
    wire.write(0x21);
    wire.write(0);
    wire.write(DISPLAY_WIDTH - 1);
    wire.write(0x22);
    wire.write(0);
    wire.write(DISPLAY_PAGES - 1);
    wire.endTransmission();

    uint16_t offset = 0;
    while(offset < DISPLAY_BUFFER_SIZE)
    {
        uint8_t chunk = DISPLAY_BUFFER_SIZE - offset > I2C_DATA_CHUNK ? I2C_DATA_CHUNK : DISPLAY_BUFFER_SIZE - offset;
        wire.beginTransmission(slot.address);
        wire.write(0x40);
        for(uint8_t i = 0; i < chunk; i++)
        {
            wire.write(_buffer[offset + i]);
        }
        wire.endTransmission();
        offset += chunk;
    }
}

void Ssd1306StatusDisplay::drawStackedStatusChangeAnimation(const DisplaySlot& slot, bool lockEvent, int64_t now)
{
    int64_t started = lockEvent ? _lockAnimationStarted : _openerAnimationStarted;
    int elapsed = clampValue(static_cast<int>(now - started), 0, static_cast<int>(STATUS_CHANGE_ANIMATION_MS));
    int progress = (elapsed * 100) / STATUS_CHANGE_ANIMATION_MS;
    uint16_t frame = static_cast<uint16_t>(elapsed / DISPLAY_FRAME_INTERVAL);

    char previousStatus[12];
    char currentStatus[12];
    if(lockEvent)
    {
        compactStatusLabel(_lockPreviousStatus, "UNKNOWN", previousStatus, sizeof(previousStatus));
        compactStatusLabel(_hasLockStatus ? _lockStatus : nullptr, "UNKNOWN", currentStatus, sizeof(currentStatus));
    }
    else
    {
        compactStatusLabel(_openerPreviousStatus, "UNKNOWN", previousStatus, sizeof(previousStatus));
        compactStatusLabel(_hasOpenerStatus ? _openerStatus : nullptr, "UNKNOWN", currentStatus, sizeof(currentStatus));
    }

    char openerStatus[12];
    char lockStatus[12];
    compactStatusLabel(_hasOpenerStatus ? _openerStatus : nullptr, "UNKNOWN", openerStatus, sizeof(openerStatus));
    compactStatusLabel(_hasLockStatus ? _lockStatus : nullptr, "UNKNOWN", lockStatus, sizeof(lockStatus));

    StatusScene scene = statusSceneFor(currentStatus);
    int exitProgress = easeInOutPercent(segmentProgress(progress, 0, 34));
    int revealProgress = easeInOutPercent(segmentProgress(progress, 54, 94));
    int motifIn = easeInOutPercent(segmentProgress(progress, 0, 42));
    int motifOut = 100 - easeInOutPercent(segmentProgress(progress, 76, 100));
    int motifStrength = motifIn < motifOut ? motifIn : motifOut;
    int sceneAmplitude;
    int sceneStrength;
    int sceneTwist;
    int sceneSpeed;
    waveProfileForScene(scene, sceneAmplitude, sceneStrength, sceneTwist, sceneSpeed);
    int resonance = positiveAbs(sineWave(frame * 2, 96, 3));
    int waveAmplitude = 4 + (sceneAmplitude * motifStrength) / 100 + resonance;
    int waveStrength = 34 + (sceneStrength * motifStrength) / 100;
    drawWaveField3d(slot, static_cast<uint16_t>(frame * sceneSpeed), waveAmplitude,
        waveStrength, lockEvent ? -sceneTwist : sceneTwist);

    int railHalf = progress < 50
        ? 58 - (exitProgress * 42) / 100
        : 16 + (revealProgress * 42) / 100;
    drawLine(4, 8, 64 - railHalf, 8);
    drawLine(64 + railHalf, 8, DISPLAY_WIDTH - 5, 8);
    drawLine(4, 27, 64 - railHalf, 27);
    drawLine(64 + railHalf, 27, DISPLAY_WIDTH - 5, 27);
    drawLine(4, 36, 64 - railHalf, 36);
    drawLine(64 + railHalf, 36, DISPLAY_WIDTH - 5, 36);
    drawLine(4, 55, 64 - railHalf, 55);
    drawLine(64 + railHalf, 55, DISPLAY_WIDTH - 5, 55);

    int flashDistance = positiveAbs(progress - 50);
    if(flashDistance < 8)
    {
        uint8_t level = static_cast<uint8_t>(((8 - flashDistance) * 10) / 8);
        fillDitheredRect(12, 10, 115, 53, level, static_cast<uint8_t>(frame));
    }

    int sweep = (easeInOutPercent(progress) * (DISPLAY_WIDTH + 40)) / 100 - 20;
    drawLine(sweep - 24, 5, sweep, 5);
    drawLine(DISPLAY_WIDTH - 1 - sweep, 59, DISPLAY_WIDTH + 23 - sweep, 59);

    fillRect(0, 0, DISPLAY_WIDTH - 1, 7, false);
    fillRect(0, 57, DISPLAY_WIDTH - 1, 63, false);
    drawVirtualTextCentered(0, "NUKI OPENER", sineWave(frame, 192, 1));
    drawVirtualTextCentered(57, "NUKI LOCK", sineWave(frame + 61, 224, 1));

    const char* stableStatus = lockEvent ? openerStatus : lockStatus;
    int stableWidth = bigTextWidth(stableStatus);
    int stableY = lockEvent ? 11 : 40;
    int stableX = (DISPLAY_WIDTH - stableWidth) / 2 + sineWave(frame, 224, 1);
    if(stableWidth < DISPLAY_WIDTH)
    {
        stableX = clampValue(stableX, 0, DISPLAY_WIDTH - stableWidth);
    }
    fillRect(stableX - 3, stableY - 2, stableX + stableWidth + 3, stableY + 15, false);
    drawBigTextAt(stableX, stableY, stableStatus);
    clearTextScan(stableX, stableY, stableWidth, 14, static_cast<uint8_t>(frame + 41));

    int eventY = lockEvent ? 40 : 11;

    if(progress < 40)
    {
        int width = bigTextWidth(previousStatus);
        int center = DISPLAY_WIDTH / 2;
        int halfReveal = (width * (100 - exitProgress)) / 200;
        int y = eventY + sineWave(frame * 2, 80, 1 + (exitProgress * 3) / 100);
        fillRect(center - halfReveal - 3, eventY - 2, center + halfReveal + 3, eventY + 15, false);
        drawBigTextClipped((DISPLAY_WIDTH - width) / 2, y, previousStatus,
            center - halfReveal, center + halfReveal);
    }

    if(progress > 50)
    {
        int width = bigTextWidth(currentStatus);
        int center = DISPLAY_WIDTH / 2;
        int halfReveal = (width * revealProgress) / 200;
        int settle = ((100 - revealProgress) * 4) / 100;
        int y = eventY + sineWave(frame * 2 + 29, 72, settle);
        fillRect(center - halfReveal - 3, eventY - 2, center + halfReveal + 3, eventY + 15, false);
        drawBigTextClipped((DISPLAY_WIDTH - width) / 2, y, currentStatus,
            center - halfReveal, center + halfReveal);
        if(revealProgress > 72)
        {
            clearTextScan((DISPLAY_WIDTH - width) / 2, y, width, 14, static_cast<uint8_t>(frame + 23));
        }
    }
}

void Ssd1306StatusDisplay::drawStackedDoorbellAnimation(const DisplaySlot& slot, int64_t now)
{
    int elapsed = clampValue(static_cast<int>(now - _doorbellStarted), 0, static_cast<int>(DOORBELL_MESSAGE_MS));
    uint16_t frame = static_cast<uint16_t>(elapsed / DISPLAY_FRAME_INTERVAL);
    uint16_t phase = frame;
    int ringWidth = bigTextWidth("RING!");
    int ringX = (DISPLAY_WIDTH - ringWidth) / 2;

    if(elapsed < 2600)
    {
        int progress = (elapsed * 100) / 2600;
        int eased = easeInOutPercent(progress);
        int amplitude = 9 - (eased * 5) / 100;
        int fieldAmplitude = 3 + (eased * 11) / 100;
        drawWaveField3d(slot, phase * 2, fieldAmplitude, 42 + eased / 2, 3 + eased / 18);
        drawSineRibbon(17, amplitude, phase * 2, 80, 1);
        drawSineRibbon(47, amplitude, phase * 2 + 40, 80, 1);

        int aperture = 6 + (eased * 52) / 100;
        drawLine(64 - aperture, 9, 58, 9);
        drawLine(70, 9, 64 + aperture, 9);
        drawLine(64 - aperture, 55, 58, 55);
        drawLine(70, 55, 64 + aperture, 55);

        if(progress > 72)
        {
            uint8_t flash = static_cast<uint8_t>(((progress - 72) * 9) / 28);
            fillDitheredRect(16, 11, 111, 52, flash, static_cast<uint8_t>(phase));
        }

        fillRect(0, 0, DISPLAY_WIDTH - 1, 7, false);
        drawVirtualTextCentered(0, "INCOMING DOORBELL");
        int signalWidth = bigTextWidth("SIGNAL");
        int reveal = easeInOutPercent(segmentProgress(progress, 20, 82));
        int halfReveal = (signalWidth * reveal) / 200;
        fillRect(21, 40, 106, 58, false);
        drawBigTextClipped((DISPLAY_WIDTH - signalWidth) / 2, 42, "SIGNAL",
            64 - halfReveal, 64 + halfReveal);
        return;
    }

    if(elapsed < 6500)
    {
        int progress = ((elapsed - 2600) * 100) / 3900;
        int eased = easeInOutPercent(progress);
        int pulse = positiveAbs(sineWave(phase * 2, 112, 7));
        drawWaveField3d(slot, phase * 2, 8 + (eased * 7) / 100 + pulse,
            58 + eased / 2, 5 + eased / 24);

        int rail = 14 + (eased * 44) / 100;
        drawLine(64 - rail, 8, 57, 8);
        drawLine(71, 8, 64 + rail, 8);
        drawLine(64 - rail, 57, 57, 57);
        drawLine(71, 57, 64 + rail, 57);

        fillRect(0, 0, DISPLAY_WIDTH - 1, 7, false);
        drawVirtualTextCentered(0, "DOORBELL");
        int reveal = easeInOutPercent(segmentProgress(progress, 24, 72));
        int halfReveal = (ringWidth * reveal) / 200;
        fillRect(28, 43, 99, 59, false);
        drawBigTextClipped(ringX, 44, "RING!", 64 - halfReveal, 64 + halfReveal);
        return;
    }

    if(elapsed < 11200)
    {
        int progress = ((elapsed - 6500) * 100) / 4700;
        int beat = static_cast<int>((elapsed - 6500) % 1200);
        int beatProgress = (beat * 100) / 1200;
        int attack = easeInOutPercent(segmentProgress(beatProgress, 0, 22));
        int decay = 100 - easeInOutPercent(segmentProgress(beatProgress, 22, 100));
        int envelope = attack < decay ? attack : decay;
        drawWaveField3d(slot, phase * 3, 10 + (envelope * 8) / 100,
            88 + envelope / 8, 7 + envelope / 28);
        drawSineRibbon(32, 5 + envelope / 18, phase * 3 + 32, 96, envelope > 72 ? 2 : 1);

        if(beatProgress < 16)
        {
            uint8_t flash = static_cast<uint8_t>(((16 - beatProgress) * 10) / 16);
            fillDitheredRect(10, 10, 117, 53, flash, static_cast<uint8_t>(phase));
        }

        int sweep = (easeInOutPercent(progress) * (DISPLAY_WIDTH + 40)) / 100 - 20;
        drawLine(sweep - 24, 7, sweep, 7);
        drawLine(DISPLAY_WIDTH - 1 - sweep, 58, DISPLAY_WIDTH + 23 - sweep, 58);
        fillRect(0, 0, DISPLAY_WIDTH - 1, 7, false);
        drawVirtualTextCentered(0, "RING SIGNAL");
        fillRect(27, 42, 100, 59, false);
        drawBigTextAt(ringX, 44, "RING!");
        clearTextScan(ringX, 44, ringWidth, 14, static_cast<uint8_t>(phase));
        return;
    }

    int progress = ((elapsed - 11200) * 100) / (DOORBELL_MESSAGE_MS - 11200);
    int eased = easeInOutPercent(progress);
    drawWaveField3d(slot, phase * 2, 15 - (eased * 11) / 100,
        100 - (eased * 60) / 100, 8 - (eased * 5) / 100);

    int rail = 58 - (eased * 44) / 100;
    drawLine(64 - rail, 8, 57, 8);
    drawLine(71, 8, 64 + rail, 8);
    drawLine(64 - rail, 57, 57, 57);
    drawLine(71, 57, 64 + rail, 57);
    fillRect(0, 0, DISPLAY_WIDTH - 1, 7, false);
    drawVirtualTextCentered(0, "DOORBELL");
    fillRect(27, 42, 100, 59, false);
    drawBigTextAt(ringX, 44, "RING!");
    clearTextScan(ringX, 44, ringWidth, 14, static_cast<uint8_t>(phase));
}

void Ssd1306StatusDisplay::drawDoorbellAnimation(const DisplaySlot& slot, int64_t now)
{
    int elapsed = clampValue(static_cast<int>(now - _doorbellStarted), 0, static_cast<int>(DOORBELL_MESSAGE_MS));
    uint16_t frame = static_cast<uint16_t>(elapsed / DISPLAY_FRAME_INTERVAL);
    uint16_t phase = static_cast<uint16_t>(frame + slot.index * 31);
    int ringWidth = bigTextWidth("RING!");
    int ringX = (DISPLAY_WIDTH - ringWidth) / 2;

    if(elapsed < 2600)
    {
        int progress = (elapsed * 100) / 2600;
        int eased = easeInOutPercent(progress);
        int amplitude = 7 - (eased * 5) / 100;
        int aperture = 5 + (eased * 46) / 100;
        drawWaveField3d(slot, phase * 2, 3 + (eased * 8) / 100,
            40 + eased / 2, slot.index == 0 ? 5 : -5);
        drawSineRibbon(12, amplitude, phase * 2, 72, 1);
        drawSineRibbon(24, amplitude, phase * 2 + 36, 72, 1);
        drawLine(64 - aperture, 7, 59, 7);
        drawLine(69, 7, 64 + aperture, 7);
        drawLine(64 - aperture, 29, 59, 29);
        drawLine(69, 29, 64 + aperture, 29);

        if(progress > 72)
        {
            uint8_t flash = static_cast<uint8_t>(((progress - 72) * 10) / 28);
            fillDitheredRect(20, 10, 107, 26, flash, slot.index);
        }

        fillRect(23, 10, 104, 26, false);
        drawTextCentered(0, "INCOMING", static_cast<int8_t>(sineWave(phase, 144, 1)));
        int signalWidth = bigTextWidth("SIGNAL");
        int signalReveal = easeInOutPercent(segmentProgress(progress, 18, 78));
        int halfReveal = (signalWidth * signalReveal) / 200;
        drawBigTextClipped((DISPLAY_WIDTH - signalWidth) / 2, 12, "SIGNAL", 64 - halfReveal, 64 + halfReveal);
        return;
    }

    if(elapsed < 6500)
    {
        int progress = ((elapsed - 2600) * 100) / 3900;
        int eased = easeInOutPercent(progress);
        int pulse = positiveAbs(sineWave(phase * 2, 112, 5));
        drawWaveField3d(slot, phase * 2, 7 + (eased * 6) / 100 + pulse,
            55 + eased / 2, slot.index == 0 ? 7 : -7);

        int rail = 12 + (eased * 46) / 100;
        drawLine(64 - rail, 8, 57, 8);
        drawLine(71, 8, 64 + rail, 8);
        drawLine(64 - rail, 28, 57, 28);
        drawLine(71, 28, 64 + rail, 28);
        fillRect(22, 10, 105, 26, false);

        drawTextCentered(0, "DOORBELL", static_cast<int8_t>(sineWave(phase, 160, 1)));
        int reveal = easeInOutPercent(segmentProgress(progress, 22, 68));
        int halfReveal = (ringWidth * reveal) / 200;
        int settle = ((100 - reveal) * 3) / 100;
        drawBigTextClipped(ringX, 12 + sineWave(phase, 56, settle), "RING!", 64 - halfReveal, 64 + halfReveal);

        if(progress > 78)
        {
            int pulse = positiveAbs(sineWave(phase * 2, 96, 5));
            drawRect(8 + pulse, 9, 119 - pulse, 27);
        }
        return;
    }

    if(elapsed < 11200)
    {
        int progress = ((elapsed - 6500) * 100) / 4700;
        int beat = static_cast<int>((elapsed - 6500) % 1200);
        int beatProgress = (beat * 100) / 1200;
        int attack = easeInOutPercent(segmentProgress(beatProgress, 0, 22));
        int decay = 100 - easeInOutPercent(segmentProgress(beatProgress, 22, 100));
        int envelope = attack < decay ? attack : decay;
        drawWaveField3d(slot, phase * 3, 9 + (envelope * 7) / 100,
            86 + envelope / 8, slot.index == 0 ? 9 : -9);

        if(beatProgress < 18)
        {
            uint8_t flash = static_cast<uint8_t>(((18 - beatProgress) * 12) / 18);
            fillDitheredRect(10, 9, 117, 27, flash, static_cast<uint8_t>(phase));
        }

        int sweep = (easeInOutPercent(progress) * (DISPLAY_WIDTH + 40)) / 100 - 20;
        drawLine(sweep - 24, 6, sweep, 6);
        drawLine(DISPLAY_WIDTH - 1 - sweep, 30, DISPLAY_WIDTH + 23 - sweep, 30);
        fillRect(22, 10, 105, 26, false);
        drawTextCentered(0, "RING SIGNAL", static_cast<int8_t>(sineWave(phase, 192, 1)));
        drawBigTextAt(ringX, 12 + sineWave(phase, 96, 1), "RING!");
        clearTextScan(ringX, 12, ringWidth, 14, static_cast<uint8_t>(phase));
        return;
    }

    int progress = ((elapsed - 11200) * 100) / (DOORBELL_MESSAGE_MS - 11200);
    int eased = easeInOutPercent(progress);
    drawWaveField3d(slot, phase * 2, 14 - (eased * 10) / 100,
        100 - (eased * 58) / 100, slot.index == 0 ? 8 : -8);

    int rail = 58 - (eased * 36) / 100;
    drawLine(64 - rail, 8, 57, 8);
    drawLine(71, 8, 64 + rail, 8);
    drawLine(64 - rail, 28, 57, 28);
    drawLine(71, 28, 64 + rail, 28);
    fillRect(22, 10, 105, 26, false);
    drawTextCentered(0, "DOORBELL", static_cast<int8_t>(sineWave(phase, 192, 1)));
    drawBigTextAt(ringX, 12 + sineWave(phase, 128, 1), "RING!");
    clearTextScan(ringX, 12, ringWidth, 14, static_cast<uint8_t>(phase));
}

void Ssd1306StatusDisplay::drawBurnInMarkers(const DisplaySlot& slot, int64_t now)
{
    int drift = static_cast<int>(((now / 12000) + slot.index) % 4);
    int netX = 3 + drift;
    int mqttX = DISPLAY_WIDTH - 11 - drift;
    bool blink = ((now / 1000) % 2) == 0;

    if(_networkConnected)
    {
        drawLine(netX, 31, netX + 5, 31);
    }
    else if(blink)
    {
        drawLine(netX, 31, netX + 3, 31);
    }

    if(_mqttConnected)
    {
        drawLine(mqttX, 31, mqttX + 5, 31);
    }
    else if(blink)
    {
        drawLine(mqttX + 2, 31, mqttX + 5, 31);
    }
}

void Ssd1306StatusDisplay::clearTextScan(int x, int y, int width, int height, uint8_t frame)
{
    if(width <= 0 || height <= 0)
    {
        return;
    }

    int span = width + height + 18;
    int stripe = static_cast<int>((frame * 4) % span) - height - 9;
    for(int row = 0; row < height; row++)
    {
        int px = x + stripe + row / 2;
        setPixel(px, y + row, false);
        setPixel(px + 1, y + row, false);
    }
}

void Ssd1306StatusDisplay::drawVirtualTextAt(int x, int y, const char* text)
{
    if(text == nullptr || y >= _canvasHeight || y < -7)
    {
        return;
    }

    int cursor = x;
    for(size_t i = 0; text[i] != '\0' && cursor < DISPLAY_WIDTH; i++)
    {
        char upper = static_cast<char>(toupper(static_cast<unsigned char>(text[i])));
        for(uint8_t column = 0; column < 5; column++)
        {
            uint8_t glyph = glyphColumn(upper, column);
            for(uint8_t row = 0; row < 7; row++)
            {
                if((glyph & (1 << row)) != 0)
                {
                    setPixel(cursor + column, y + row);
                }
            }
        }
        cursor += 6;
    }
}

void Ssd1306StatusDisplay::drawVirtualTextCentered(int y, const char* text, int xOffset)
{
    if(text == nullptr)
    {
        return;
    }

    int width = textWidth(text);
    int x = width >= DISPLAY_WIDTH ? 0 : (DISPLAY_WIDTH - width) / 2 + xOffset;
    drawVirtualTextAt(clampValue(x, 0, DISPLAY_WIDTH - 1), y, text);
}

void Ssd1306StatusDisplay::drawText(uint8_t line, const char* text)
{
    if(line >= DISPLAY_PAGES || text == nullptr)
    {
        return;
    }

    drawTextAt(0, line, text);
}

void Ssd1306StatusDisplay::drawTextAt(uint8_t x, uint8_t page, const char* text)
{
    if(page >= DISPLAY_PAGES || text == nullptr)
    {
        return;
    }

    uint8_t cursor = x;
    for(size_t i = 0; text[i] != '\0' && cursor + 5 < DISPLAY_WIDTH; i++)
    {
        drawChar(cursor, page, text[i]);
        cursor += 6;
    }
}

void Ssd1306StatusDisplay::drawTextCentered(uint8_t line, const char* text, int8_t xOffset)
{
    if(line >= DISPLAY_PAGES || text == nullptr)
    {
        return;
    }

    int width = textWidth(text);
    int x = width >= DISPLAY_WIDTH ? 0 : (DISPLAY_WIDTH - width) / 2 + xOffset;
    x = clampValue(x, 0, DISPLAY_WIDTH - 1);
    drawTextAt(static_cast<uint8_t>(x), line, text);
}

void Ssd1306StatusDisplay::drawBigTextAt(int x, int y, const char* text)
{
    if(text == nullptr || y >= _canvasHeight || y < -14)
    {
        return;
    }

    int cursor = x;
    for(size_t i = 0; text[i] != '\0' && cursor < DISPLAY_WIDTH; i++)
    {
        if(cursor > -10)
        {
            drawBigChar(cursor, y, text[i]);
        }
        cursor += 12;
    }
}

void Ssd1306StatusDisplay::drawBigTextClipped(int x, int y, const char* text, int clipLeft, int clipRight)
{
    if(text == nullptr || y >= _canvasHeight || y < -14 || clipLeft > clipRight)
    {
        return;
    }

    int cursor = x;
    for(size_t i = 0; text[i] != '\0' && cursor < DISPLAY_WIDTH; i++)
    {
        char upper = static_cast<char>(toupper(static_cast<unsigned char>(text[i])));
        for(uint8_t column = 0; column < 5; column++)
        {
            int px = cursor + column * 2;
            uint8_t glyph = glyphColumn(upper, column);
            for(uint8_t row = 0; row < 7; row++)
            {
                if((glyph & (1 << row)) == 0)
                {
                    continue;
                }

                int py = y + row * 2;
                for(uint8_t dx = 0; dx < 2; dx++)
                {
                    if(px + dx < clipLeft || px + dx > clipRight)
                    {
                        continue;
                    }
                    setPixel(px + dx, py);
                    setPixel(px + dx, py + 1);
                }
            }
        }
        cursor += 12;
    }
}

void Ssd1306StatusDisplay::drawBigTextCentered(uint8_t y, const char* text, int8_t xOffset)
{
    if(text == nullptr || y >= DISPLAY_HEIGHT)
    {
        return;
    }

    int width = bigTextWidth(text);
    int x = width >= DISPLAY_WIDTH ? 0 : (DISPLAY_WIDTH - width) / 2 + xOffset;
    x = clampValue(x, 0, DISPLAY_WIDTH - 1);
    drawBigTextAt(x, y, text);
}

void Ssd1306StatusDisplay::drawBigChar(int x, int y, char character)
{
    char upper = static_cast<char>(toupper(static_cast<unsigned char>(character)));
    for(uint8_t column = 0; column < 5; column++)
    {
        uint8_t glyph = glyphColumn(upper, column);
        for(uint8_t row = 0; row < 7; row++)
        {
            if((glyph & (1 << row)) == 0)
            {
                continue;
            }

            int px = x + column * 2;
            int py = y + row * 2;
            setPixel(px, py);
            setPixel(px + 1, py);
            setPixel(px, py + 1);
            setPixel(px + 1, py + 1);
        }
    }
}

void Ssd1306StatusDisplay::setPixel(int x, int y, bool on)
{
    if(x < 0 || y < 0 || x >= DISPLAY_WIDTH || y >= _canvasHeight)
    {
        return;
    }

    int localY = y - _canvasYOffset;
    if(localY < 0 || localY >= DISPLAY_HEIGHT)
    {
        return;
    }

    uint16_t offset = (localY / 8) * DISPLAY_WIDTH + x;
    uint8_t mask = 1 << (localY & 7);
    if(on)
    {
        _buffer[offset] |= mask;
    }
    else
    {
        _buffer[offset] &= ~mask;
    }
}

void Ssd1306StatusDisplay::drawLine(int x0, int y0, int x1, int y1)
{
    int dx = positiveAbs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -positiveAbs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    while(true)
    {
        setPixel(x0, y0);
        if(x0 == x1 && y0 == y1)
        {
            break;
        }
        int e2 = 2 * err;
        if(e2 >= dy)
        {
            err += dy;
            x0 += sx;
        }
        if(e2 <= dx)
        {
            err += dx;
            y0 += sy;
        }
    }
}

void Ssd1306StatusDisplay::drawEllipse(int centerX, int centerY, int radiusX, int radiusY, uint8_t start, uint8_t count)
{
    if(radiusX < 1 || radiusY < 1 || count == 0)
    {
        return;
    }

    count = static_cast<uint8_t>(clampValue(count, 1, 64));
    int previousAngle = start & 0x3f;
    int previousX = centerX + (lutCos(previousAngle) * radiusX) / 127;
    int previousY = centerY - (lutSin(previousAngle) * radiusY) / 127;
    for(uint8_t segment = 1; segment <= count; segment++)
    {
        int angle = (start + segment) & 0x3f;
        int x = centerX + (lutCos(angle) * radiusX) / 127;
        int y = centerY - (lutSin(angle) * radiusY) / 127;
        drawLine(previousX, previousY, x, y);
        previousX = x;
        previousY = y;
    }
}

void Ssd1306StatusDisplay::drawRect(int x0, int y0, int x1, int y1)
{
    drawLine(x0, y0, x1, y0);
    drawLine(x1, y0, x1, y1);
    drawLine(x1, y1, x0, y1);
    drawLine(x0, y1, x0, y0);
}

void Ssd1306StatusDisplay::fillRect(int x0, int y0, int x1, int y1, bool on)
{
    if(x0 > x1)
    {
        int temp = x0;
        x0 = x1;
        x1 = temp;
    }
    if(y0 > y1)
    {
        int temp = y0;
        y0 = y1;
        y1 = temp;
    }

    for(int y = y0; y <= y1; y++)
    {
        for(int x = x0; x <= x1; x++)
        {
            setPixel(x, y, on);
        }
    }
}

void Ssd1306StatusDisplay::drawChar(uint8_t x, uint8_t page, char character)
{
    if(page >= DISPLAY_PAGES || x >= DISPLAY_WIDTH)
    {
        return;
    }

    char upper = static_cast<char>(toupper(static_cast<unsigned char>(character)));
    for(uint8_t column = 0; column < 5 && x + column < DISPLAY_WIDTH; column++)
    {
        _buffer[page * DISPLAY_WIDTH + x + column] = glyphColumn(upper, column);
    }
}

void Ssd1306StatusDisplay::copyStatus(char* target, size_t targetSize, const char* source)
{
    if(target == nullptr || targetSize == 0)
    {
        return;
    }

    if(source == nullptr)
    {
        target[0] = '\0';
        return;
    }

    size_t out = 0;
    for(size_t i = 0; source[i] != '\0' && out + 1 < targetSize; i++)
    {
        char character = static_cast<char>(toupper(static_cast<unsigned char>(source[i])));
        if(character == '_' || character == '\t')
        {
            character = ' ';
        }
        if(strchr(GLYPHS, character) == nullptr)
        {
            character = ' ';
        }
        target[out++] = character;
    }
    target[out] = '\0';
}

bool Ssd1306StatusDisplay::setText(char* target, size_t targetSize, const char* source)
{
    char normalized[22];
    copyStatus(normalized, sizeof(normalized), source);
    if(strncmp(target, normalized, targetSize) == 0)
    {
        return false;
    }

    strncpy(target, normalized, targetSize - 1);
    target[targetSize - 1] = '\0';
    return true;
}

void Ssd1306StatusDisplay::test()
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked())
    {
        return;
    }

    loadSettings();
    for(auto& slot : _slots)
    {
        slot.lastConfigureAttempt = 0;
    }
    if(!configureDisplay())
    {
        return;
    }

    setText(_message, sizeof(_message), "SSD1306 TEST OK");
    _messageUntil = espMillis() + 5000;
    _doorbellStarted = 0;
    _lockAnimationStarted = 0;
    _openerAnimationStarted = 0;
    _dirty = true;
    _lastRefresh = 0;
    update();
}

bool Ssd1306StatusDisplay::enabled() const
{
    for(const auto& slot : _slots)
    {
        if(slot.enabled && validGpio(slot.sdaPin) && validGpio(slot.sclPin))
        {
            return true;
        }
    }
    return false;
}

int Ssd1306StatusDisplay::sdaPin() const
{
    return _slots[0].sdaPin;
}

int Ssd1306StatusDisplay::sclPin() const
{
    return _slots[0].sclPin;
}

void Ssd1306StatusDisplay::setConnectivity(bool networkConnected, bool mqttConnected)
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked())
    {
        return;
    }

    if(_networkConnected != networkConnected || _mqttConnected != mqttConnected)
    {
        _networkConnected = networkConnected;
        _mqttConnected = mqttConnected;
        _dirty = true;
    }
}

void Ssd1306StatusDisplay::setLockStatus(const char* status)
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked())
    {
        return;
    }

    bool hadStatus = _hasLockStatus;
    strncpy(_lockPreviousStatus, _lockStatus, sizeof(_lockPreviousStatus) - 1);
    _lockPreviousStatus[sizeof(_lockPreviousStatus) - 1] = '\0';
    _hasLockStatus = true;
    if(setText(_lockStatus, sizeof(_lockStatus), status))
    {
        if(hadStatus)
        {
            _lockAnimationStarted = espMillis();
            _lastRefresh = 0;
        }
        _dirty = true;
    }
}

void Ssd1306StatusDisplay::setOpenerStatus(const char* status)
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked())
    {
        return;
    }

    bool hadStatus = _hasOpenerStatus;
    strncpy(_openerPreviousStatus, _openerStatus, sizeof(_openerPreviousStatus) - 1);
    _openerPreviousStatus[sizeof(_openerPreviousStatus) - 1] = '\0';
    _hasOpenerStatus = true;
    if(setText(_openerStatus, sizeof(_openerStatus), status))
    {
        if(hadStatus)
        {
            _openerAnimationStarted = espMillis();
            _lastRefresh = 0;
        }
        _dirty = true;
    }
}

void Ssd1306StatusDisplay::triggerDoorbell(bool locked)
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked())
    {
        return;
    }

    setText(_message, sizeof(_message), locked ? "DOORBELL LOCKED" : "DOORBELL OPEN");
    _doorbellStarted = espMillis();
    _doorbellLocked = locked;
    _messageUntil = _doorbellStarted + DOORBELL_MESSAGE_MS;
    _dirty = true;
    _lastRefresh = 0;
}
