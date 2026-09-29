#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <cstdint>

class TwoWire;

class Ssd1306StatusDisplay
{
public:
    explicit Ssd1306StatusDisplay(Preferences* preferences);
    ~Ssd1306StatusDisplay();

    void begin();
    void reload();
    void update();
    void test();

    bool enabled() const;
    int sdaPin() const;
    int sclPin() const;

    void setConnectivity(bool networkConnected, bool mqttConnected);
    void setLockStatus(const char* status);
    void setOpenerStatus(const char* status);
    void triggerDoorbell(bool locked);

private:
    static constexpr uint8_t DISPLAY_COUNT = 2;

    struct DisplaySlot
    {
        bool enabled = false;
        bool initialized = false;
        uint8_t index = 0;
        int sdaPin = -1;
        int sclPin = -1;
        int address = 0x3c;
        int activeSdaPin = -1;
        int activeSclPin = -1;
        int activeAddress = -1;
        int64_t lastConfigureAttempt = 0;
    };

    void loadSettings();
    bool configureDisplay();
    bool configureSlot(DisplaySlot& slot);
    void clearDisplay();
    void clearSlot(DisplaySlot& slot);
    void renderSlot(const DisplaySlot& slot, int64_t now);
    bool stackedDisplaysReady() const;
    void renderStackedScene(const DisplaySlot& slot, int64_t now);
    void drawStackedStatusView(const DisplaySlot& slot, int64_t now);
    void renderStatusView(const DisplaySlot& slot, const char* title, const char* status, int64_t now);
    void drawStatusBackdrop(const DisplaySlot& slot, const char* status, int64_t now);
    void drawStatusAccent(const DisplaySlot& slot, const char* status, int statusX, int statusY, int statusWidth, int64_t now);
    void drawTransitionSequence(const DisplaySlot& slot, const char* previousStatus, const char* currentStatus, int progress, int64_t now);
    void drawStatusChangeAnimation(const DisplaySlot& slot, const char* title, const char* previousStatus, const char* currentStatus, int64_t now);
    void flushSlot(const DisplaySlot& slot);
    void clearBuffer();
    void drawDoorbellAnimation(const DisplaySlot& slot, int64_t now);
    void drawStackedDoorbellAnimation(const DisplaySlot& slot, int64_t now);
    void drawStackedStatusChangeAnimation(const DisplaySlot& slot, bool lockEvent, int64_t now);
    void drawPerspectivePortal(int centerX, int centerY, uint16_t phase, uint8_t layers, int twist, int spread);
    void drawSineRibbon(int centerY, int amplitude, int phase, int wavelength, uint8_t thickness);
    void drawWaveField3d(const DisplaySlot& slot, uint16_t phase, int amplitude, int strength, int twist);
    void fillDitheredRect(int x0, int y0, int x1, int y1, uint8_t level, uint8_t phase);
    void fillDitheredTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint8_t level, uint8_t phase);
    void drawLockMechanism3d(const DisplaySlot& slot, uint16_t phase, int openProgress, int strength);
    void drawDoorway3d(const DisplaySlot& slot, uint16_t phase, int openProgress, int strength);
    void drawRing3d(const DisplaySlot& slot, uint16_t phase, int scale, int strength);
    void drawStatusCore3d(const DisplaySlot& slot, uint16_t phase, int strength);
    void drawAeroEnvironment(uint16_t frame, int strength);
    void drawBurnInMarkers(const DisplaySlot& slot, int64_t now);
    void clearTextScan(int x, int y, int width, int height, uint8_t frame);
    void drawVirtualTextAt(int x, int y, const char* text);
    void drawVirtualTextCentered(int y, const char* text, int xOffset = 0);
    void drawText(uint8_t line, const char* text);
    void drawTextAt(uint8_t x, uint8_t page, const char* text);
    void drawTextCentered(uint8_t line, const char* text, int8_t xOffset = 0);
    void drawChar(uint8_t x, uint8_t page, char character);
    void drawBigTextAt(int x, int y, const char* text);
    void drawBigTextClipped(int x, int y, const char* text, int clipLeft, int clipRight);
    void drawBigTextCentered(uint8_t y, const char* text, int8_t xOffset = 0);
    void drawBigChar(int x, int y, char character);
    void setPixel(int x, int y, bool on = true);
    void drawLine(int x0, int y0, int x1, int y1);
    void drawEllipse(int centerX, int centerY, int radiusX, int radiusY, uint8_t start = 0, uint8_t count = 64);
    void drawRect(int x0, int y0, int x1, int y1);
    void fillRect(int x0, int y0, int x1, int y1, bool on);
    void copyStatus(char* target, size_t targetSize, const char* source);
    bool setText(char* target, size_t targetSize, const char* source);
    void sendCommand(const DisplaySlot& slot, uint8_t command);
    void sendCommand(const DisplaySlot& slot, uint8_t command, uint8_t value);
    TwoWire& wireForSlot(const DisplaySlot& slot) const;

    Preferences* _preferences = nullptr;
    void* _updateMutex = nullptr;

    bool _dirty = true;
    bool _networkConnected = false;
    bool _mqttConnected = false;
    bool _hasLockStatus = false;
    bool _hasOpenerStatus = false;
    int64_t _lastRefresh = 0;
    int64_t _messageUntil = 0;
    int64_t _doorbellStarted = 0;
    int64_t _lockAnimationStarted = 0;
    int64_t _openerAnimationStarted = 0;
    bool _doorbellLocked = false;
    DisplaySlot _slots[DISPLAY_COUNT];

    char _lockStatus[18] = "UNKNOWN";
    char _lockPreviousStatus[18] = "UNKNOWN";
    char _openerStatus[18] = "";
    char _openerPreviousStatus[18] = "";
    char _message[22] = "";
    int _canvasYOffset = 0;
    int _canvasHeight = 32;
    uint8_t _buffer[512] = {};
};
