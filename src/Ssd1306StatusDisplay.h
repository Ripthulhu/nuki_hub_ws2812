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
    enum class Motion : uint8_t { Quiet, Lock, Unlock, Unlatch, Rto, Continuous, Alert, Ring };
    struct DisplaySlot
    {
        bool enabled = false;
        bool initialized = false;
        uint8_t index = 0;
        int sdaPin = -1, sclPin = -1, address = 0x3c;
        int activeSdaPin = -1, activeSclPin = -1, activeAddress = -1;
        int64_t lastConfigureAttempt = -1;
        int64_t animationStarted = -1;
        bool hasStatus = false;
        Motion motion = Motion::Quiet;
        char status[18] = "UNKNOWN";
    };
    void loadSettings();
    bool configureDisplay();
    bool configureSlot(DisplaySlot& slot);
    void stopSlot(DisplaySlot& slot);
    bool sendCommands(const DisplaySlot& slot, const uint8_t* commands, size_t count);
    bool flushSlot(DisplaySlot& slot);
    void transmissionFailed(DisplaySlot& slot);
    TwoWire& wireForSlot(const DisplaySlot& slot) const;
    void renderScene(int64_t now);
    void drawWaveSurface(Motion motion, float progress, int64_t now);
    void drawStatus(const DisplaySlot& slot, int top, bool compact, int64_t now);
    void drawText(int x, int y, const char* text, int scale = 1);
    void drawCenteredText(int y, const char* text, int scale = 1, int drift = 0);
    void setPixel(int x, int y, bool on = true);
    void drawLine(int x0, int y0, int x1, int y1);
    void fillRect(int x0, int y0, int x1, int y1, bool on = false);
    void setStatus(uint8_t index, const char* status);
    static Motion motionFor(const char* status);
    Preferences* _preferences = nullptr;
    void* _updateMutex = nullptr;
    DisplaySlot _slots[2];
    bool _networkConnected = false, _mqttConnected = false;
    int64_t _lastRefresh = -1000, _testUntil = 0, _doorbellStarted = -1, _statsStarted = -1;
    uint32_t _clockHz = 1000000, _frameCount = 0;
    uint16_t _maxFrameMs = 0, _frameIntervalMs = 17;
    int64_t _lastSceneAt = -1;
    float _waveEnergy = 0, _waveCurl = 0, _waveFold = 0, _waveRelease = 0, _waveTravel = 0, _waveAlert = 0;
    float _waveRidge = -1.4f;
    int _canvasHeight = 32, _bufferOffset = 0;
    uint8_t _buffer[1024] = {};
};
