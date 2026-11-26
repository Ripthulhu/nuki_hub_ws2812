#include "WebCfgServer.h"
#include <cstdlib>
#include "driver/gpio.h"
#include "WebCfgServerConstants.h"
#include "PreferencesKeys.h"
#include "Logger.h"
#include "RestartReason.h"

#ifndef NUKI_HUB_UPDATER
esp_err_t WebCfgServer::buildGpioConfigHtml(PsychicRequest *request, PsychicResponse* resp)
{
    PsychicStreamResponse response(resp, "text/html");
    response.beginSend();
    buildHtmlHeader(&response);
    response.print("<form method=\"post\" action=\"post\">");
    response.print("<input type=\"hidden\" name=\"page\" value=\"savegpiocfg\">");
    response.print("<h3>GPIO Configuration</h3>");
    response.print("<table>");
    printCheckBox(&response, "RETGPIO", "Retain Input GPIO MQTT state", _preferences->getBool(preference_retain_gpio, false), "");

    const auto& availablePins = _gpio->availablePins();
    const auto& disabledPins = _gpio->getDisabledPins();

    for(const auto& pin : availablePins)
    {
        String pinStr = String(pin);
        bool disabled = std::find(disabledPins.begin(), disabledPins.end(), pin) != disabledPins.end();
        String role = getPreselectionForGpio(pin);
        if(disabled && role != String((int)PinRole::Ssd1306I2c))
            role = String((int)PinRole::Ethernet);
        response.print("<tr><td>Gpio " + pinStr + "</td><td><select class=\"gpioselect\" name=\"" + pinStr + "\" data-value=\"" + role + (disabled ? "\" disabled" : "\"") + "></select></td></tr>");
    }

    response.print("</table>");

    std::vector<std::pair<String, String>> ws2812EffectOptions;
    for(uint8_t effect = 0; effect < WS2812_EFFECT_COUNT; effect++)
    {
        Ws2812Effect wsEffect = static_cast<Ws2812Effect>(effect);
        if(wsEffect == Ws2812Effect::LegacyRainbowFast)
        {
            continue;
        }
        ws2812EffectOptions.push_back(std::make_pair(String((int)effect), Ws2812StatusLed::getEffectDescription(wsEffect)));
    }

    Ws2812Effect ws2812Effects[WS2812_TRIGGER_COUNT];
    uint8_t ws2812Brightnesses[WS2812_TRIGGER_COUNT];
    Ws2812StatusLed::loadEffects(_preferences, ws2812Effects);
    Ws2812StatusLed::loadBrightnesses(_preferences, ws2812Brightnesses, _preferences->getInt(preference_ws2812_brightness, 32));

    response.print("<h3>WS2812/NeoPixel Effects</h3>");
    response.print("<table>");
    for(uint8_t trigger = 0; trigger < WS2812_TRIGGER_COUNT; trigger++)
    {
        String triggerDescription = Ws2812StatusLed::getTriggerDescription(static_cast<Ws2812Trigger>(trigger));
        String effectToken = "WSFX" + String(trigger);
        String effectLabel = triggerDescription + " effect";
        printDropDown(&response,
                      effectToken.c_str(),
                      effectLabel.c_str(),
                      String((int)static_cast<uint8_t>(ws2812Effects[trigger])),
                      ws2812EffectOptions,
                      "");
        String brightnessToken = "WSBR" + String(trigger);
        String brightnessLabel = triggerDescription + " brightness (1-255)";
        printInputField(&response, brightnessToken.c_str(), brightnessLabel.c_str(), ws2812Brightnesses[trigger], 3, "");
    }
    response.print("</table>");

    response.print("<h3>SSD1306 Status Displays (128x32)</h3>");
    response.print("<table>");
    const std::vector<std::pair<String, String>> displayClocks = {
        {"100000", "100 kHz"}, {"400000", "400 kHz"}, {"1000000", "1 MHz (overclock)"}
    };
    printDropDown(&response, "SSDCLK", "Display I2C speed", String(_preferences->getInt(preference_ssd1306_clock, 1000000)), displayClocks, "");
    printCheckBox(&response, "SSDENA", "Enable SSD1306 display 1", _preferences->getBool(preference_ssd1306_enabled, false), "");
    printInputField(&response, "SSDSDA", "Display 1 I2C SDA GPIO", _preferences->getInt(preference_ssd1306_sda, -1), 3, "");
    printInputField(&response, "SSDSCL", "Display 1 I2C SCL GPIO", _preferences->getInt(preference_ssd1306_scl, -1), 3, "");
    printInputField(&response, "SSDADDR", "Display 1 I2C address (decimal, 60 = 0x3C)", _preferences->getInt(preference_ssd1306_address, 60), 3, "");
    printCheckBox(&response, "SSD2ENA", "Enable SSD1306 display 2", _preferences->getBool(preference_ssd1306_second_enabled, false), "");
    printInputField(&response, "SSD2SDA", "Display 2 I2C SDA GPIO", _preferences->getInt(preference_ssd1306_second_sda, -1), 3, "");
    printInputField(&response, "SSD2SCL", "Display 2 I2C SCL GPIO", _preferences->getInt(preference_ssd1306_second_scl, -1), 3, "");
    printInputField(&response, "SSD2ADDR", "Display 2 I2C address (decimal, 60 = 0x3C)", _preferences->getInt(preference_ssd1306_second_address, 60), 3, "");
    response.print("</table>");

    response.print("<div class=\"actions\"><input type=\"submit\" name=\"submit\" value=\"Save\">");
    response.print(" <input type=\"submit\" name=\"WSTEST\" value=\"Save and test WS2812/NeoPixel\">");
    response.print(" <input type=\"submit\" name=\"SSDTEST\" value=\"Save and test SSD1306 displays\">");
    response.print("</div>");
    response.print("</form>");

    response.print("<template id=\"gpiooptions\">");

    for(const auto& option : getGpioOptions())
    {
        response.print("<option value=\"");
        response.print(htmlEscape(option.first.c_str()));
        response.print("\">");
        response.print(htmlEscape(option.second.c_str()));
        response.print("</option>");
    }

    response.print("</template>");
    buildHtmlFooter(&response);
    return response.endSend();
}

bool WebCfgServer::processGpioArgs(PsychicRequest *request)
{
    std::vector<PinEntry> pinConfiguration;
    int ws2812Pin = -1;
    int ws2812Brightness = _preferences->getInt(preference_ws2812_brightness, 32);
    bool ssd1306Enabled = _preferences->getBool(preference_ssd1306_enabled, false);
    int ssd1306Sda = _preferences->getInt(preference_ssd1306_sda, -1);
    int ssd1306Scl = _preferences->getInt(preference_ssd1306_scl, -1);
    int ssd1306Address = _preferences->getInt(preference_ssd1306_address, 60);
    int ssd1306Clock = _preferences->getInt(preference_ssd1306_clock, 1000000);
    bool ssd1306SecondEnabled = _preferences->getBool(preference_ssd1306_second_enabled, false);
    int ssd1306SecondSda = _preferences->getInt(preference_ssd1306_second_sda, -1);
    int ssd1306SecondScl = _preferences->getInt(preference_ssd1306_second_scl, -1);
    int ssd1306SecondAddress = _preferences->getInt(preference_ssd1306_second_address, 60);
    bool testWs2812 = false;
    bool testSsd1306 = false;
    Ws2812Effect ws2812Effects[WS2812_TRIGGER_COUNT];
    uint8_t ws2812Brightnesses[WS2812_TRIGGER_COUNT];
    Ws2812StatusLed::loadEffects(_preferences, ws2812Effects);
    Ws2812StatusLed::loadBrightnesses(_preferences, ws2812Brightnesses, ws2812Brightness);

    const auto readPin = [request](const char* key, int current)
    {
        const auto* param = request->getParam(key);
        if(param == nullptr) return current;
        const String value = param->value();
        const char* text = value.c_str();
        char* end;
        long pin = std::strtol(text, &end, 10);
        return end != text && *end == '\0' && pin >= 0 && pin < GPIO_NUM_MAX ? static_cast<int>(pin) : -1;
    };
    if(request->hasParam("WSBRIGHT"))
    {
        ws2812Brightness = constrain(request->getParam("WSBRIGHT")->value().toInt(), 1L, 255L);
    }
    for(int trigger = 0; trigger < WS2812_TRIGGER_COUNT; trigger++)
    {
        String brightnessKey = "WSBR" + String(trigger);
        String effectKey = "WSFX" + String(trigger);
        if(request->hasParam(brightnessKey.c_str()))
        {
            ws2812Brightnesses[trigger] = constrain(request->getParam(brightnessKey.c_str())->value().toInt(), 1L, 255L);
        }
        if(request->hasParam(effectKey.c_str()))
        {
            int effect = request->getParam(effectKey.c_str())->value().toInt();
            if(effect >= 0 && effect < WS2812_EFFECT_COUNT)
            {
                ws2812Effects[trigger] = static_cast<Ws2812Effect>(effect);
            }
        }
    }
    if(request->hasParam("SSDENA")) ssd1306Enabled = isParameterTrue(request, "SSDENA");
    ssd1306Sda = readPin("SSDSDA", ssd1306Sda);
    ssd1306Scl = readPin("SSDSCL", ssd1306Scl);
    if(request->hasParam("SSDADDR")) ssd1306Address = request->getParam("SSDADDR")->value().toInt();
    if(ssd1306Address < 1 || ssd1306Address > 127) ssd1306Address = 60;
    if(request->hasParam("SSDCLK")) ssd1306Clock = request->getParam("SSDCLK")->value().toInt();
    if(ssd1306Clock != 100000 && ssd1306Clock != 400000 && ssd1306Clock != 1000000) ssd1306Clock = 400000;
    if(request->hasParam("SSD2ENA")) ssd1306SecondEnabled = isParameterTrue(request, "SSD2ENA");
    ssd1306SecondSda = readPin("SSD2SDA", ssd1306SecondSda);
    ssd1306SecondScl = readPin("SSD2SCL", ssd1306SecondScl);
    if(request->hasParam("SSD2ADDR")) ssd1306SecondAddress = request->getParam("SSD2ADDR")->value().toInt();
    if(ssd1306SecondAddress < 1 || ssd1306SecondAddress > 127) ssd1306SecondAddress = 60;
    testWs2812 = request->hasParam("WSTEST");
    testSsd1306 = request->hasParam("SSDTEST");

    const auto& roles = _gpio->getAllRoles();
    for(const auto pin : _gpio->availablePins())
    {
        String gpio = String(pin);
        if(!request->hasParam(gpio.c_str())) continue;
        PinRole role = static_cast<PinRole>(request->getParam(gpio.c_str())->value().toInt());
        if(std::find(roles.begin(), roles.end(), role) == roles.end()) continue;
        if(role == PinRole::Ws2812Data)
        {
            // A single LED data output is supported.
            if(ws2812Pin >= 0) return false;
            ws2812Pin = pin;
        }
        if(role != PinRole::Disabled && role != PinRole::Ssd1306I2c)
        {
            PinEntry entry;
            entry.pin = pin;
            entry.role = role;
            pinConfiguration.push_back(entry);
        }
    }

    std::vector<int> displayPins;
    if(ssd1306Enabled) displayPins.insert(displayPins.end(), {ssd1306Sda, ssd1306Scl});
    if(ssd1306SecondEnabled) displayPins.insert(displayPins.end(), {ssd1306SecondSda, ssd1306SecondScl});
    if(!_gpio->validAccessoryPins(pinConfiguration, ws2812Pin, displayPins)) return false;

    if(request->hasParam("RETGPIO"))
    {
        _preferences->putBool(preference_retain_gpio, isParameterTrue(request, "RETGPIO"));
    }
    _preferences->putInt(preference_ws2812_brightness, ws2812Brightness);
    _preferences->putBool(preference_ssd1306_enabled, ssd1306Enabled);
    _preferences->putInt(preference_ssd1306_sda, ssd1306Sda);
    _preferences->putInt(preference_ssd1306_scl, ssd1306Scl);
    _preferences->putInt(preference_ssd1306_address, ssd1306Address);
    _preferences->putInt(preference_ssd1306_clock, ssd1306Clock);
    _preferences->putBool(preference_ssd1306_second_enabled, ssd1306SecondEnabled);
    _preferences->putInt(preference_ssd1306_second_sda, ssd1306SecondSda);
    _preferences->putInt(preference_ssd1306_second_scl, ssd1306SecondScl);
    _preferences->putInt(preference_ssd1306_second_address, ssd1306SecondAddress);
    Ws2812StatusLed::saveEffects(_preferences, ws2812Effects);
    Ws2812StatusLed::saveBrightnesses(_preferences, ws2812Brightnesses);
    _gpio->savePinConfiguration(pinConfiguration);
    if(testWs2812)
    {
        _gpio->testWs2812();
    }
    if(testSsd1306)
    {
        _gpio->testStatusDisplay();
    }
    return true;
}

const std::vector<std::pair<String, String>> WebCfgServer::getGpioOptions() const
{
    std::vector<std::pair<String, String>> options;

    const auto& roles = _gpio->getAllRoles();

    for(const auto& role : roles)
    {
        options.push_back( std::make_pair(String((int)role), _gpio->getRoleDescription(role)));
    }

    return options;
}

const String WebCfgServer::getPreselectionForGpio(const uint8_t &pin) const
{
    return String((int)_gpio->getPinRole(pin));
}

#endif
