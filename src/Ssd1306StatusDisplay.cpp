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

// Retain the installed fast configuration, with a runtime 100k/400k/1M setting.
#ifndef SSD1306_I2C_HZ
#define SSD1306_I2C_HZ 1000000
#endif
#ifndef SSD1306_FRAME_MS
#define SSD1306_FRAME_MS 17
#endif
// Calibrate to the physical gap measured in OLED pixel pitches.
#ifndef SSD1306_BEZEL_PIXELS
#define SSD1306_BEZEL_PIXELS 6
#endif
namespace
{
constexpr int WIDTH = 128, HEIGHT = 32, GAP = SSD1306_BEZEL_PIXELS;
constexpr int FRAME_MS = SSD1306_FRAME_MS, TRANSITION_MS = 7600, RING_MS = 15000, RETRY_MS = 5000;
static_assert(GAP >= 0 && GAP <= 32, "Invalid bezel gap");
static_assert(FRAME_MS >= 16 && FRAME_MS <= 1000, "Invalid frame interval");
const char GLYPHS[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:-./!?_";

constexpr int8_t SINE64[] =
{
    0, 12, 25, 37, 49, 60, 71, 81, 90, 98, 106, 112, 117, 122, 125, 126,
    127, 126, 125, 122, 117, 112, 106, 98, 90, 81, 71, 60, 49, 37, 25, 12,
    0, -12, -25, -37, -49, -60, -71, -81, -90, -98, -106, -112, -117, -122, -125, -126,
    -127, -126, -125, -122, -117, -112, -106, -98, -90, -81, -71, -60, -49, -37, -25, -12
};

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


TwoWire SECOND_DISPLAY_WIRE(1);
class DisplayMutexGuard
{
public:
    explicit DisplayMutexGuard(void* mutex) : _mutex(static_cast<SemaphoreHandle_t>(mutex))
    { _locked = _mutex != nullptr && xSemaphoreTakeRecursive(_mutex, portMAX_DELAY) == pdTRUE; }
    ~DisplayMutexGuard() { if(_locked) xSemaphoreGiveRecursive(_mutex); }
    bool locked() const { return _locked; }
private:
    SemaphoreHandle_t _mutex;
    bool _locked;
};
int clamp(int x, int low, int high) { return x < low ? low : (x > high ? high : x); }
float mix(float a, float b, float t) { return a + (b - a) * t; }
float smooth(float x)
{
    if(x <= 0) return 0;
    if(x >= 1) return 1;
    return x * x * (3 - 2 * x);
}
float envelope(float p, float in, float out)
{ return smooth(p / in) * (1 - smooth((p - out) / (1 - out))); }
// Continuous sub-sample phase: no 64-step temporal quantization.
float wave(float turns)
{
    float sample = turns * 64;
    int index = static_cast<int>(sample);
    if(sample < index) --index;
    return mix(SINE64[index & 63], SINE64[(index + 1) & 63], sample - index) / 127.f;
}
bool active(int64_t started, int64_t now, int duration = TRANSITION_MS)
{ return started >= 0 && now >= started && now - started < duration; }
bool validPins(int sda, int scl)
{ return sda >= 0 && scl >= 0 && sda < GPIO_NUM_MAX && scl < GPIO_NUM_MAX && sda != scl; }
int textWidth(const char* text, int scale) { return (static_cast<int>(strlen(text)) * 6 - 1) * scale; }
void statusLabel(const char* source, char* target, size_t size)
{
    char normalized[24];
    size_t i = 0;
    for(; source != nullptr && source[i] && i + 1 < sizeof(normalized); ++i)
    {
        char c = static_cast<char>(toupper(static_cast<unsigned char>(source[i])));
        normalized[i] = strchr(GLYPHS, c) != nullptr ? c : ' ';
    }
    normalized[i] = '\0';
    const char* label = normalized;
    if(strstr(label, "MOTOR") || strstr(label, "BLOCK")) label = "BLOCKED";
    else if(strstr(label, "UNLATCHING")) label = "UNLATCHING";
    else if(strstr(label, "UNLATCHED")) label = "UNLATCHED";
    else if(strstr(label, "UNLATCH")) label = "UNLATCH";
    else if(strstr(label, "UNLOCKING")) label = "UNLOCKING";
    else if(strstr(label, "UNLOCKED")) label = "UNLOCKED";
    else if(strstr(label, "LOCKING")) label = "LOCKING";
    else if(strstr(label, "LOCKED")) label = "LOCKED";
    else if(strstr(label, "RTO")) label = "RTO ACTIVE";
    else if(strstr(label, "CM")) label = "CM ACTIVE";
    else if(strstr(label, "BOOT")) label = "STARTING";
    else if(!label[0] || strstr(label, "UNDEFINED")) label = "UNKNOWN";
    snprintf(target, size, "%s", label);
}
}
Ssd1306StatusDisplay::Ssd1306StatusDisplay(Preferences* preferences) : _preferences(preferences)
{
    _slots[1].index = 1;
    _updateMutex = xSemaphoreCreateRecursiveMutex();
    loadSettings();
}
Ssd1306StatusDisplay::~Ssd1306StatusDisplay()
{
    {
        DisplayMutexGuard guard(_updateMutex);
        if(guard.locked()) for(auto& slot : _slots) stopSlot(slot);
    }
    if(_updateMutex != nullptr) vSemaphoreDelete(static_cast<SemaphoreHandle_t>(_updateMutex));
}
void Ssd1306StatusDisplay::begin() { reload(); }
void Ssd1306StatusDisplay::reload()
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked()) return;
    loadSettings();
    for(auto& slot : _slots)
    {
        slot.lastConfigureAttempt = -1;
        if(slot.activeSdaPin >= 0) wireForSlot(slot).setClock(_clockHz);
    }
    _lastRefresh = -1000;
    configureDisplay();
}
void Ssd1306StatusDisplay::loadSettings()
{
    _slots[0].enabled = _preferences->getBool(preference_ssd1306_enabled, false);
    _slots[0].sdaPin = _preferences->getInt(preference_ssd1306_sda, -1);
    _slots[0].sclPin = _preferences->getInt(preference_ssd1306_scl, -1);
    _slots[0].address = _preferences->getInt(preference_ssd1306_address, 0x3c);
    _slots[1].enabled = _preferences->getBool(preference_ssd1306_second_enabled, false);
    _slots[1].sdaPin = _preferences->getInt(preference_ssd1306_second_sda, -1);
    _slots[1].sclPin = _preferences->getInt(preference_ssd1306_second_scl, -1);
    _slots[1].address = _preferences->getInt(preference_ssd1306_second_address, 0x3c);
    for(auto& slot : _slots) if(slot.address < 0x08 || slot.address > 0x77) slot.address = 0x3c;
    int hz = _preferences->getInt("ssd1306hz", SSD1306_I2C_HZ);
    _clockHz = hz == 100000 || hz == 400000 || hz == 1000000 ? hz : 400000;
    _frameIntervalMs = _clockHz > 400000 ? FRAME_MS : 33;
}
TwoWire& Ssd1306StatusDisplay::wireForSlot(const DisplaySlot& slot) const
{ return slot.index == 0 ? Wire : SECOND_DISPLAY_WIRE; }
void Ssd1306StatusDisplay::stopSlot(DisplaySlot& slot)
{
    if(slot.activeSdaPin < 0) return;
    if(slot.initialized)
    {
        DisplaySlot previous = slot;
        previous.address = slot.activeAddress;
        const uint8_t off[] = {0xae};
        sendCommands(previous, off, sizeof(off));
    }
    wireForSlot(slot).end();
    slot.initialized = false;
    slot.activeSdaPin = slot.activeSclPin = slot.activeAddress = -1;
}
bool Ssd1306StatusDisplay::configureDisplay()
{
    bool ready = false;
    bool overlap = _slots[0].enabled && validPins(_slots[0].sdaPin, _slots[0].sclPin)
        && (_slots[1].sdaPin == _slots[0].sdaPin || _slots[1].sdaPin == _slots[0].sclPin
            || _slots[1].sclPin == _slots[0].sdaPin || _slots[1].sclPin == _slots[0].sclPin);
    // Release both old assignments before beginning either bus (including a pin swap).
    for(auto& slot : _slots)
        if(slot.activeSdaPin >= 0 && (!slot.enabled || !validPins(slot.sdaPin, slot.sclPin)
            || slot.activeSdaPin != slot.sdaPin || slot.activeSclPin != slot.sclPin
            || (slot.initialized && slot.activeAddress != slot.address) || (slot.index == 1 && overlap))) stopSlot(slot);
    for(auto& slot : _slots)
    {
        if(!slot.enabled || !validPins(slot.sdaPin, slot.sclPin) || (slot.index == 1 && overlap)) { stopSlot(slot); continue; }
        ready = configureSlot(slot) || ready;
    }
    return ready;
}
bool Ssd1306StatusDisplay::configureSlot(DisplaySlot& slot)
{
    if(slot.initialized && slot.activeSdaPin == slot.sdaPin && slot.activeSclPin == slot.sclPin
        && slot.activeAddress == slot.address) return true;
    int64_t now = espMillis();
    if(slot.lastConfigureAttempt >= 0 && now - slot.lastConfigureAttempt < RETRY_MS) return false;
    slot.lastConfigureAttempt = now;
    TwoWire& wire = wireForSlot(slot);
    if(slot.activeSdaPin != slot.sdaPin || slot.activeSclPin != slot.sclPin)
    {
        stopSlot(slot);
        if(!wire.begin(slot.sdaPin, slot.sclPin)) return false;
        slot.activeSdaPin = slot.sdaPin;
        slot.activeSclPin = slot.sclPin;
        wire.setTimeOut(20);
    }
    wire.setClock(_clockHz);
    // A0/C0 preserves the physical 180-degree mounting of BOTH panels.
    const uint8_t init[] = {0xae, 0xd5, 0x80, 0xa8, 0x1f, 0xd3, 0x00, 0x40,
        0x8d, 0x14, 0x20, 0x00, 0xa0, 0xc0, 0xda, 0x02, 0x81, 0x8f,
        0xd9, 0xf1, 0xdb, 0x40, 0xa4, 0xa6, 0x2e};
    if(!sendCommands(slot, init, sizeof(init))) { transmissionFailed(slot); return false; }
    slot.initialized = true;
    slot.activeAddress = slot.address;
    memset(_buffer + slot.index * 512, 0, 512);
    if(!flushSlot(slot)) return false;
    const uint8_t on[] = {0xaf};
    if(!sendCommands(slot, on, sizeof(on))) { transmissionFailed(slot); return false; }
    slot.lastConfigureAttempt = -1;
    _lastRefresh = -1000;
    return true;
}
bool Ssd1306StatusDisplay::sendCommands(const DisplaySlot& slot, const uint8_t* commands, size_t count)
{
    TwoWire& wire = wireForSlot(slot);
    wire.beginTransmission(slot.address);
    wire.write(0x00);
    wire.write(commands, count);
    return wire.endTransmission() == 0;
}
void Ssd1306StatusDisplay::transmissionFailed(DisplaySlot& slot)
{
    slot.initialized = false;
    slot.lastConfigureAttempt = espMillis();
    if(_clockHz > 400000)
    {
        _clockHz = 400000;
        for(auto& other : _slots) if(other.activeSdaPin >= 0) wireForSlot(other).setClock(_clockHz);
        Log->println("SSD1306: transfer failed; falling back to 400 kHz");
    }
}
bool Ssd1306StatusDisplay::flushSlot(DisplaySlot& slot)
{
    const uint8_t position[] = {0x21, 0, 127, 0x22, 0, 3};
    if(!sendCommands(slot, position, sizeof(position))) { transmissionFailed(slot); return false; }
    TwoWire& wire = wireForSlot(slot);
    for(int offset = 0; offset < 512; offset += 64)
    {
        wire.beginTransmission(slot.address);
        wire.write(0x40);
        wire.write(_buffer + slot.index * 512 + offset, 64);
        if(wire.endTransmission() != 0) { transmissionFailed(slot); return false; }
    }
    return true;
}
void Ssd1306StatusDisplay::update()
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked() || !configureDisplay()) return;
    int64_t now = espMillis();
    if(now - _lastRefresh < _frameIntervalMs) return;
    _lastRefresh = now;
    renderScene(now); // Generate both slices ONCE with one timestamp.
    bool complete = true;
    for(auto& slot : _slots) if(slot.initialized) complete = flushSlot(slot) && complete;
    int cost = static_cast<int>(espMillis() - now);
    int minimum = _clockHz > 400000 ? FRAME_MS : (FRAME_MS > 33 ? FRAME_MS : 33);
    _frameIntervalMs = static_cast<uint16_t>(clamp(cost + 2, minimum, 1000));
    if(cost > _maxFrameMs) _maxFrameMs = static_cast<uint16_t>(clamp(cost, 0, 65535));
    if(_statsStarted < 0) _statsStarted = now;
    if(complete) ++_frameCount;
    if(now - _statsStarted >= 10000)
    {
        char message[112];
        snprintf(message, sizeof(message), "SSD1306: %lu frames/10s, max render+flush %u ms, interval %u ms, I2C %lu Hz",
            static_cast<unsigned long>(_frameCount * 10000 / (now - _statsStarted)), _maxFrameMs,
            _frameIntervalMs, static_cast<unsigned long>(_clockHz));
        Log->println(message);
        _statsStarted = now;
        _frameCount = 0;
        _maxFrameMs = 0;
    }
}
void Ssd1306StatusDisplay::renderScene(int64_t now)
{
    memset(_buffer, 0, sizeof(_buffer));
    bool stacked = _slots[0].initialized && _slots[1].initialized;
    _canvasHeight = stacked ? HEIGHT * 2 + GAP : HEIGHT;
    _bufferOffset = stacked || _slots[0].initialized ? 0 : 512;
    bool ring = active(_doorbellStarted, now, RING_MS);
    const DisplaySlot* event = nullptr;
    for(const auto& slot : _slots)
        if(slot.initialized && active(slot.animationStarted, now)
            && (event == nullptr || slot.animationStarted >= event->animationStarted)) event = &slot;
    Motion motion = ring ? Motion::Ring : (event != nullptr ? event->motion : Motion::Quiet);
    float progress = ring ? (now - _doorbellStarted) / static_cast<float>(RING_MS)
        : (event != nullptr ? (now - event->animationStarted) / static_cast<float>(TRANSITION_MS) : 0);
    drawWaveSurface(motion, progress, now);
    for(const auto& slot : _slots)
        if(slot.initialized) drawStatus(slot, stacked ? slot.index * (HEIGHT + GAP) : 0, ring || event != nullptr, now);
    if(ring)
    {
        int y = stacked ? _canvasHeight - 20 : 13;
        fillRect(46, y - 1, 81, y + 7);
        drawCenteredText(y, "RING");
    }
    if(now < _testUntil)
        for(const auto& slot : _slots)
        {
            if(!slot.initialized) continue;
            int top = stacked ? slot.index * (HEIGHT + GAP) : 0;
            fillRect(0, top, 127, top + 31);
            drawCenteredText(top + 3, slot.index == 0 ? "NUKI OPENER" : "NUKI LOCK");
            drawCenteredText(top + 17, "SSD1306 TEST OK");
        }
}
void Ssd1306StatusDisplay::drawWaveSurface(Motion motion, float progress, int64_t now)
{
    // Bounded phases; all periods divide 120 seconds so wrapping is seamless.
    float t = (now % 120000) * .001f;
    float energy = motion == Motion::Quiet ? 0 : envelope(progress, .16f, .70f);
    float curl = 0, fold = 0, release = 0, travel = 0;
    if(motion == Motion::Ring)
    {
        curl = smooth((progress - .08f) / .24f) * (1 - smooth((progress - .73f) / .27f));
        energy *= .80f + .20f * wave((now - _doorbellStarted) / 1500.f);
    }
    else if(motion == Motion::Lock) fold = energy * smooth(progress / .48f);
    else if(motion == Motion::Unlock) release = energy;
    else if(motion == Motion::Unlatch) { release = energy * .8f; travel = energy; }
    else if(motion == Motion::Rto) curl = energy * .42f;
    else if(motion == Motion::Continuous) curl = energy * .65f;

    // Smooth the actual deformation too: a new event may interrupt any phase.
    float dt = _lastSceneAt < 0 ? 0 : clamp(static_cast<int>(now - _lastSceneAt), 0, 1000);
    float blend = _lastSceneAt < 0 ? 1 : dt / (180.f + dt);
    _lastSceneAt = now;
    _waveEnergy = mix(_waveEnergy, energy, blend);
    _waveCurl = mix(_waveCurl, curl, blend);
    _waveFold = mix(_waveFold, fold, blend);
    _waveRelease = mix(_waveRelease, release, blend);
    _waveTravel = mix(_waveTravel, travel, blend);
    _waveAlert = mix(_waveAlert, motion == Motion::Alert ? energy : 0, blend);
    _waveRidge = mix(_waveRidge, -1.4f + 2.8f * smooth(progress), blend);
    energy = _waveEnergy; curl = _waveCurl; fold = _waveFold; release = _waveRelease; travel = _waveTravel;

    bool stacked = _canvasHeight > HEIGHT;
    float verticalScale = stacked ? mix(.28f, 1.f, energy) : mix(.18f, .48f, energy);
    float yaw = wave(t / 20) * (.08f + .19f * energy);
    float roll = wave(t / 30) * (.02f + .10f * energy);
    float sy = wave(yaw), cy = wave(yaw + .25f), sr = wave(roll), cr = wave(roll + .25f);
    float pitch = .10f + .035f * wave(t / 12) * energy;
    float sp = wave(pitch), cp = wave(pitch + .25f);
    float amplitude = 2.f + energy * 10.f;
    float centerY = stacked ? _canvasHeight * .5f : 16.f;
    constexpr int LAYERS = 7, POINTS = 49;
    int16_t previousX[POINTS], previousY[POINTS];
    for(int layer = LAYERS - 1; layer >= 0; --layer)
    {
        float v = (layer - 3) / 3.f;
        int lastX = 0, lastY = 0;
        for(int point = 0; point < POINTS; ++point)
        {
            float u = (point - 24) / 24.f, a = u < 0 ? -u : u;
            float carrier = wave(u * .85f - t / 4 + v * .20f);
            float swell = wave(u * .42f + t / 6 + v * .30f);
            float x = u * (67.f - fold * 27.f + release * 8.f);
            float y = amplitude * (carrier + .32f * swell), z = v * 25.f;
            // Inward crests to lock, unfolding crests to unlock.
            y += fold * (1 - a) * wave(t / 3 + v * .25f) * 15.f;
            y += release * wave(u * .5f) * (1 - a * .5f) * 14.f;
            float ridge = u - _waveRidge;
            float ridgeEnvelope = 1 / (1 + ridge * ridge * 32);
            y += travel * ridgeEnvelope * 18.f;
            z += travel * ridgeEnvelope * wave(v * .5f) * 12.f;
            // The same sheet closes into a resonating, rippled annulus.
            float angle = (u + 1) * .5f;
            float radius = 32.f + v * 5.f + wave(angle * 3 - t / 3 + v * .14f) * energy * 2.5f;
            x = mix(x, wave(angle + .25f) * radius * 1.35f, curl);
            y = mix(y, wave(angle) * radius * .64f, curl);
            z = mix(z, wave(angle * 2 + t / 6) * 7.f + v * 7.f, curl);
            y *= 1 - .40f * _waveAlert * (1 + wave(t / 2));
            float rx = x * cy + z * sy, rz = -x * sy + z * cy;
            float ry = y * cp - rz * sp;
            rz = y * sp + rz * cp;
            float px = rx * cr - ry * sr, py = rx * sr + ry * cr;
            float perspective = 96.f / (100.f + rz);
            int screenX = static_cast<int>(64 + px * perspective);
            int screenY = static_cast<int>(centerY - py * perspective * verticalScale);
            if(point != 0) drawLine(lastX, lastY, screenX, screenY);
            if(layer < LAYERS - 1 && point % 8 == 0 && energy > .15f)
                drawLine(previousX[point], previousY[point], screenX, screenY);
            previousX[point] = static_cast<int16_t>(screenX);
            previousY[point] = static_cast<int16_t>(screenY);
            lastX = screenX; lastY = screenY;
        }
    }
}
void Ssd1306StatusDisplay::drawStatus(const DisplaySlot& slot, int top, bool compact, int64_t now)
{
    // Slow text drift distributes wear; it cannot guarantee prevention of burn-in.
    int drift = static_cast<int>(wave((now % 60000) / 60000.f + slot.index * .25f) * 3);
    int bob = static_cast<int>(wave((now % 40000) / 40000.f + slot.index * .25f) * 1.5f);
    bool stacked = _canvasHeight > HEIGHT;
    if(compact)
    {
        char label[24];
        snprintf(label, sizeof(label), "%s: %.15s", slot.index == 0 ? "OPEN" : "LOCK", slot.status);
        int y = top + (stacked && slot.index == 1 ? 23 : 2) + bob;
        int width = textWidth(label, 1), x = clamp((WIDTH - width) / 2 + drift, 0, WIDTH - width);
        fillRect(0, y - 1, WIDTH - 1, y + 7);
        drawText(x, y, label);
    }
    else
    {
        int scale = textWidth(slot.status, 2) <= 122 ? 2 : 1;
        bool lowerPanel = stacked && slot.index == 1;
        int titleY = top + (lowerPanel ? 23 : 2) + bob;
        int statusY = top + (lowerPanel ? (scale == 2 ? 6 : 10) : (scale == 2 ? 13 : 17)) + bob;
        int width = textWidth(slot.status, scale), x = clamp((WIDTH - width) / 2 + drift, 1, WIDTH - width - 1);
        fillRect(0, titleY - 1, 127, titleY + 7);
        drawCenteredText(titleY, slot.index == 0 ? "NUKI OPENER" : "NUKI LOCK", 1, drift);
        fillRect(x - 2, statusY - 1, x + width + 1, statusY + 7 * scale);
        drawText(x, statusY, slot.status, scale);
    }
    if(!_networkConnected) drawLine(clamp(2 + drift, 0, 5), top + 30, 5 + drift, top + 30);
    if(!_mqttConnected) drawLine(122 + drift, top + 30, clamp(125 + drift, 122, 127), top + 30);
}
void Ssd1306StatusDisplay::setPixel(int x, int y, bool on)
{
    if(x < 0 || x >= WIDTH || y < 0 || y >= _canvasHeight) return;
    if(_canvasHeight > HEIGHT)
    {
        if(y >= HEIGHT && y < HEIGHT + GAP) return;
        if(y >= HEIGHT + GAP) y -= GAP;
    }
    int offset = _bufferOffset + (y / 8) * WIDTH + x;
    uint8_t mask = 1 << (y & 7);
    if(on) _buffer[offset] |= mask;
    else _buffer[offset] &= ~mask;
}
void Ssd1306StatusDisplay::drawLine(int x0, int y0, int x1, int y1)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1, error = dx + dy;
    while(true)
    {
        setPixel(x0, y0);
        if(x0 == x1 && y0 == y1) break;
        int twice = error * 2;
        if(twice >= dy) { error += dy; x0 += sx; }
        if(twice <= dx) { error += dx; y0 += sy; }
    }
}
void Ssd1306StatusDisplay::fillRect(int x0, int y0, int x1, int y1, bool on)
{
    for(int y = clamp(y0, 0, _canvasHeight); y <= clamp(y1, -1, _canvasHeight - 1); ++y)
        for(int x = clamp(x0, 0, WIDTH); x <= clamp(x1, -1, WIDTH - 1); ++x) setPixel(x, y, on);
}
void Ssd1306StatusDisplay::drawText(int x, int y, const char* text, int scale)
{
    for(size_t i = 0; text[i] && x < WIDTH; ++i, x += 6 * scale)
    {
        const char* glyph = strchr(GLYPHS, text[i]);
        if(glyph == nullptr) continue;
        for(int column = 0; column < 5; ++column)
            for(int row = 0; row < 7; ++row)
                if(GLYPH_DATA[glyph - GLYPHS][column] & (1 << row))
                    fillRect(x + column * scale, y + row * scale,
                        x + (column + 1) * scale - 1, y + (row + 1) * scale - 1, true);
    }
}
void Ssd1306StatusDisplay::drawCenteredText(int y, const char* text, int scale, int drift)
{
    int width = textWidth(text, scale);
    drawText(clamp((WIDTH - width) / 2 + drift, 0, WIDTH - width), y, text, scale);
}
Ssd1306StatusDisplay::Motion Ssd1306StatusDisplay::motionFor(const char* status)
{
    if(strstr(status, "UNLATCH")) return Motion::Unlatch;
    if(strstr(status, "UNLOCK") || strcmp(status, "OPEN") == 0 || strcmp(status, "OPENING") == 0) return Motion::Unlock;
    if(strcmp(status, "LOCKED") == 0 || strcmp(status, "LOCKING") == 0) return Motion::Lock;
    if(strstr(status, "RTO")) return Motion::Rto;
    if(strstr(status, "CM")) return Motion::Continuous;
    if(strcmp(status, "BLOCKED") == 0 || strcmp(status, "UNKNOWN") == 0) return Motion::Alert;
    return Motion::Quiet;
}
void Ssd1306StatusDisplay::setStatus(uint8_t index, const char* status)
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked()) return;
    DisplaySlot& slot = _slots[index];
    char label[sizeof(slot.status)];
    statusLabel(status, label, sizeof(label));
    if(slot.hasStatus && strcmp(slot.status, label) == 0) return;
    int64_t now = espMillis();
    Motion motion = motionFor(label);
    bool settling = (slot.motion == motion || (slot.motion == Motion::Unlatch && motion == Motion::Unlock))
        && active(slot.animationStarted, now);
    if(slot.hasStatus && !settling) { slot.motion = motion; slot.animationStarted = now; }
    snprintf(slot.status, sizeof(slot.status), "%s", label);
    slot.hasStatus = true;
}
void Ssd1306StatusDisplay::setLockStatus(const char* status) { setStatus(1, status); }
void Ssd1306StatusDisplay::setOpenerStatus(const char* status) { setStatus(0, status); }
void Ssd1306StatusDisplay::setConnectivity(bool networkConnected, bool mqttConnected)
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked()) return;
    _networkConnected = networkConnected; _mqttConnected = mqttConnected;
}
void Ssd1306StatusDisplay::triggerDoorbell(bool locked)
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked()) return;
    (void)locked; // Describes OPENER mode, not the separate Nuki lock's actual state.
    _doorbellStarted = espMillis(); _testUntil = 0;
}
void Ssd1306StatusDisplay::test()
{
    DisplayMutexGuard guard(_updateMutex);
    if(!guard.locked()) return;
    reload(); _testUntil = espMillis() + 5000; _doorbellStarted = -1;
    update();
}
bool Ssd1306StatusDisplay::enabled() const
{
    for(const auto& slot : _slots) if(slot.enabled && validPins(slot.sdaPin, slot.sclPin)) return true;
    return false;
}
int Ssd1306StatusDisplay::sdaPin() const { return _slots[0].sdaPin; }
int Ssd1306StatusDisplay::sclPin() const { return _slots[0].sclPin; }
