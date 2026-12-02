"""Exercise GPIO handoff, pin validation and manual pairing with host doubles."""
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]


def function(path, signature):
    text = (root / path).read_text(encoding="utf-8")
    start = text.index(signature)
    opening = text.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


assert "pollInputs();" not in function("src/Gpio.cpp", "void Gpio::ws2812Task(")
assert function("src/Gpio.cpp", "void Gpio::update(").index("pollInputs();") < function("src/Gpio.cpp", "void Gpio::update(").index("if(_ws2812Task")

source = r'''
#include <cassert>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
using String = std::string;
#include <deque>
#include <cstring>
''' + "enum class PinRole" + (root / "src/Gpio.h").read_text().split("enum class PinRole", 1)[1].split("struct PinEntry", 1)[0] + r'''
struct PinEntry { uint8_t pin; PinRole role; };
#define GPIO_IS_VALID_OUTPUT_GPIO(pin) ((pin) != 46)
using TickType_t = unsigned;
unsigned tick = 0;
unsigned xTaskGetTickCount() { return tick; }
#define pdMS_TO_TICKS(t) (t)
#define pdTRUE 1
#define LOW 0
int level = 1;
int digitalRead(int) { return level; }
struct Gpio {
    static Gpio* _inst;
    struct InputEvent { GpioAction action; uint8_t pin; TickType_t sampled; };
    std::deque<InputEvent> events;
    std::deque<InputEvent>* _inputEvents = &events;
    std::vector<PinEntry> _pinConfiguration{{4,PinRole::InputUnlock},{5,PinRole::DoorSensorDoorOpenOnConnected}};
    std::vector<uint8_t> _triggerState = std::vector<uint8_t>(8);
    std::vector<GpioAction> delivered;
    void notify(GpioAction action, int) { delivered.push_back(action); }
    bool isTriggered(const PinEntry&);
    GpioAction getGpioAction(const PinEntry&) const;
    const std::vector<uint8_t> _availablePins = {4, 5, 6, 7, 8, 46, 48};
    std::vector<int> getDisabledPins(bool displays) const {
        assert(!displays);
        return {8};
    }
    bool validAccessoryPins(const std::vector<PinEntry>&, int, const std::vector<int>&) const;
    void onTimer();
    void pollInputs();
};
Gpio* Gpio::_inst = nullptr;
int xQueueSend(std::deque<Gpio::InputEvent>* q, const Gpio::InputEvent* e, int) {
    q->push_back(*e); return 1;
}
int xQueueReceive(std::deque<Gpio::InputEvent>* q, Gpio::InputEvent* e, int) {
    if(q->empty()) return 0;
    *e = q->front(); q->pop_front(); return 1;
}
struct PsychicWebParameter {
    std::string key, text;
    const std::string& value() const { return text; }
};
struct PsychicRequest {
    std::vector<PsychicWebParameter> params;
    std::vector<PsychicWebParameter*> getAllParam(const char* key) {
        std::vector<PsychicWebParameter*> found;
        for(auto& p: params) if(p.key == key) found.push_back(&p);
        return found;
    }
    bool hasParam(const char* key) { return !getAllParam(key).empty(); }
    const PsychicWebParameter* getParam(const char* key) {
        auto found = getAllParam(key);
        return found.empty() ? nullptr : found.front();
    }
};
struct Preferences {
    static inline int writes = 0;
    static inline bool ultra = false;
    void begin(const char*, bool) {}
    void end() {}
    void putBytes(const char*, const uint8_t*, size_t) { ++writes; }
    void putBool(const char*, bool value) { ultra = value; ++writes; }
};
struct {
    void print(const char*) {}
    void println(const char*) {}
} logger, *Log = &logger;
static constexpr int advancedSettings = 0, advancedSettingsCount = 0;
struct WebCfgServer {
    struct ProcessArgsState { bool restartServicesNoReconnect = false; };
    bool isParameterTrue(PsychicRequest*, const char*);
    bool processAdvancedArgs(PsychicRequest*, ProcessArgsState&, String&);
    bool processEspHomeProxyArgs(PsychicRequest*, ProcessArgsState&, String&) { return true; }
    void applySettings(PsychicRequest*, int, int, ProcessArgsState&) {}
};
'''
for signature in ("bool Gpio::isTriggered(", "void Gpio::onTimer(", "GpioAction Gpio::getGpioAction("):
    source += function("src/Gpio.cpp", signature)
source += function("src/Gpio.cpp", "void Gpio::pollInputs(")
source += function("src/Gpio.cpp", "bool Gpio::validAccessoryPins(")
source += function("src/WebCfgServer.cpp", "bool WebCfgServer::isParameterTrue(")
source += '\n#include "util/HexDecode.h"\n'
source += '\n#include "util/MfaPin.h"\n'
source += function("src/WebCfgServerAdvanced.cpp", "bool WebCfgServer::processAdvancedArgs(")
source += r'''
int main() {
    Gpio gpio;
    Gpio::_inst = &gpio;
    auto sample = [&](int v, int n) { level = v; while(n--) { tick += 100; gpio.onTimer(); } };
    sample(1,3);
    while(!gpio.events.empty()) gpio.pollInputs();
    gpio.delivered.clear();
    sample(0,1); sample(1,3); // Contact bounce is not a press.
    sample(0,3); sample(1,14); // Press and release entirely while the consumer is busy.
    assert(gpio.delivered.empty());
    while(!gpio.events.empty()) gpio.pollInputs();
    assert((gpio.delivered == std::vector<GpioAction>{GpioAction::Unlock,GpioAction::DoorSensorOpen,GpioAction::DoorSensorClosed}));
    gpio.delivered.clear();
    sample(0,3); tick += 5100; gpio.pollInputs();
    assert(gpio.delivered.empty());
    WebCfgServer web;
    PsychicRequest request;
    assert(!web.isParameterTrue(&request, "SSDENA"));
    request.params = {{"SSDENA", "0"}};
    assert(!web.isParameterTrue(&request, "SSDENA"));
    request.params.push_back({"SSDENA", "1"});
    assert(web.isParameterTrue(&request, "SSDENA"));
    assert(!web.isParameterTrue(&request, "SSD2ENA"));
    request.params = {{"SSDENA", "1"}, {"SSDENA", "0"}};
    assert(web.isParameterTrue(&request, "SSDENA"));

    assert(gpio.validAccessoryPins({}, 48, {4, 5, 6, 7}));
    assert(!gpio.validAccessoryPins({}, 4, {4, 5}));
    assert(!gpio.validAccessoryPins({}, 48, {4, 5, 5, 6}));
    assert(!gpio.validAccessoryPins({}, -1, {4, 8}));
    assert(!gpio.validAccessoryPins({}, -1, {4, 35}));
    assert(!gpio.validAccessoryPins({}, -1, {4, -1}));
    assert(!gpio.validAccessoryPins({}, 46, {}));
    assert(!gpio.validAccessoryPins({{4, PinRole::GeneralOutput}}, 48, {4, 5}));

    String message;
    WebCfgServer::ProcessArgsState state;
    request.params = {{"LCKMANPAIR", "0"}, {"LCKMANPAIR", "1"}, {"LCKISULTRA", "1"},
                      {"LCKBLEADDR", "a1b2C3d4E5f6"}, {"LCKAUTHID", "abcd1234"},
                      {"LCKSECRETK", std::string(64, 'f')}, {"OPNMANPAIR", "1"}};
    assert(!web.processAdvancedArgs(&request, state, message));
    assert(!state.restartServicesNoReconnect && Preferences::writes == 0);
    request.params.pop_back();
    assert(web.processAdvancedArgs(&request, state, message));
    assert(state.restartServicesNoReconnect && Preferences::writes == 6 && Preferences::ultra);

    uint8_t permissions[104];
    assert(decodeHex(std::string(208, 'a').c_str(), permissions, sizeof permissions));
    assert(permissions[103] == 0xaa);
    assert(!decodeHex("a", permissions, 1));
    assert(!decodeHex("ax", permissions, 1));

    PairingBytes pairing{};
    const std::string secret(64, 'f');
    assert(decodePairing("a1b2c3d4e5f6", secret.c_str(), "abcd1234", pairing));
    assert(pairing.address[0] == 0xa1 && pairing.key[31] == 0xff && pairing.authorization[3] == 0x34);
    assert(!decodePairing("a1b2c3d4e5f6", nullptr, "abcd1234", pairing));
    assert(!decodePairing("a1b2c3d4e5f6", secret.c_str(), "", pairing));

    assert(!decodePairing("a1b2c3d4e5f6", std::string(64,'0').c_str(), "abcd1234", pairing));
    assert(!decodePairing("000000000000", secret.c_str(), "abcd1234", pairing));
    int pin = 0;
    const std::vector<uint8_t> pins = {4, 5};
    assert(parseMfaPin(" 5 ", &pins, pin) && pin == 5);
    assert(parseMfaPin("", &pins, pin) && pin == -1);
    assert(parseMfaPin("-1", &pins, pin) && pin == -1);
    assert(!parseMfaPin("invalid", &pins, pin));
    assert(!parseMfaPin("6", &pins, pin));
    assert(!validMfaPin(4, nullptr));
}
'''
with tempfile.TemporaryDirectory(prefix="nuki-gpio-check-") as folder:
    cpp = Path(folder) / "check.cpp"
    binary = Path(folder) / "check"
    cpp.write_text(source, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root / "src"),
                    str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("PASS: GPIO handoff, exclusive pin ownership, checkbox handling and validated pairing")
