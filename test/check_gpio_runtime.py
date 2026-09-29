"""Run the actual ISR handoff and checkbox helper against small host doubles."""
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
#include <cstdint>
#include <string>
#include <vector>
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
};
struct WebCfgServer { bool isParameterTrue(PsychicRequest*, const char*); };
'''
source += function("src/Gpio.cpp", "void Gpio::isrOnTimer(")
source += function("src/Gpio.cpp", "void Gpio::pollInputs(")
source += function("src/WebCfgServer.cpp", "bool WebCfgServer::isParameterTrue(")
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
}
'''
with tempfile.TemporaryDirectory(prefix="nuki-gpio-check-") as folder:
    cpp = Path(folder) / "check.cpp"
    binary = Path(folder) / "check"
    cpp.write_text(source, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("PASS: actual ISR-to-worker handoff, coalesced polls and duplicate checkbox values")
