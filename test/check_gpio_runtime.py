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
enum class PinRole { Disabled, Ethernet, Ws2812Data, Ssd1306I2c, GeneralOutput };
struct PinEntry { uint8_t pin; PinRole role; };
#define GPIO_IS_VALID_OUTPUT_GPIO(pin) ((pin) != 46)
bool inIsr = false;
struct portMUX_TYPE { bool held = false; };
void enter(portMUX_TYPE* mux) { assert(!mux->held); mux->held = true; }
void leave(portMUX_TYPE* mux) { assert(mux->held); mux->held = false; }
void portENTER_CRITICAL_ISR(portMUX_TYPE* mux) { assert(inIsr); enter(mux); }
void portEXIT_CRITICAL_ISR(portMUX_TYPE* mux) { assert(inIsr); leave(mux); }
void portENTER_CRITICAL(portMUX_TYPE* mux) { assert(!inIsr); enter(mux); }
void portEXIT_CRITICAL(portMUX_TYPE* mux) { assert(!inIsr); leave(mux); }
struct Gpio {
    static Gpio* _inst;
    static bool _inputPollPending;
    static portMUX_TYPE _inputPollMux;
    int polls = 0;
    const std::vector<uint8_t> _availablePins = {4, 5, 6, 7, 8, 46, 48};
    std::vector<int> getDisabledPins(bool displays) const {
        assert(!displays);
        return {8};
    }
    bool validAccessoryPins(const std::vector<PinEntry>&, int, const std::vector<int>&) const;
    void onTimer() { assert(!inIsr && !_inputPollMux.held); ++polls; }
    static void isrOnTimer();
    void pollInputs();
};
Gpio* Gpio::_inst = nullptr;
bool Gpio::_inputPollPending = false;
portMUX_TYPE Gpio::_inputPollMux;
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
source += function("src/Gpio.cpp", "void Gpio::isrOnTimer(")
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
    gpio.pollInputs();
    assert(gpio.polls == 0);
    inIsr = true;
    Gpio::isrOnTimer();
    Gpio::isrOnTimer();
    assert(gpio.polls == 0 && gpio._inputPollPending);
    inIsr = false;
    gpio.pollInputs();
    assert(gpio.polls == 1 && !gpio._inputPollPending);
    gpio.pollInputs();
    assert(gpio.polls == 1);
    inIsr = true;
    Gpio::isrOnTimer();
    inIsr = false;
    gpio.pollInputs();
    assert(gpio.polls == 2);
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
