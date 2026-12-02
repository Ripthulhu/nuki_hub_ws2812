#include <esp32-hal.h>
#include <algorithm>
#include "driver/gpio.h"
#include "Gpio.h"
#include "Config.h"
#include "Arduino.h"
#include "Logger.h"
#include "PreferencesKeys.h"
#include "RestartReason.h"
#include "util/MfaPin.h"
#include "networkDevices/LAN8720Definitions.h"
#include "networkDevices/DM9051Definitions.h"
#include "networkDevices/W5500Definitions.h"

Gpio* Gpio::_inst = nullptr;

namespace
{
bool isSsd1306DisplayPin(Preferences* preferences, int pin)
{
    if(preferences == nullptr || pin < 0)
    {
        return false;
    }

    if(preferences->getBool(preference_ssd1306_enabled, false) &&
            (pin == preferences->getInt(preference_ssd1306_sda, -1) ||
             pin == preferences->getInt(preference_ssd1306_scl, -1)))
    {
        return true;
    }

    return preferences->getBool(preference_ssd1306_second_enabled, false) &&
           (pin == preferences->getInt(preference_ssd1306_second_sda, -1) ||
            pin == preferences->getInt(preference_ssd1306_second_scl, -1));
}

void addSsd1306DisplayPins(Preferences* preferences, std::vector<int>& disabledPins, char* enabledKey, char* sdaKey, char* sclKey)
{
    if(preferences == nullptr || !preferences->getBool(enabledKey, false))
    {
        return;
    }

    int sdaPin = preferences->getInt(sdaKey, -1);
    int sclPin = preferences->getInt(sclKey, -1);
    if(sdaPin >= 0 && sdaPin < GPIO_NUM_MAX && std::find(disabledPins.begin(), disabledPins.end(), sdaPin) == disabledPins.end())
    {
        disabledPins.push_back(sdaPin);
    }
    if(sclPin >= 0 && sclPin < GPIO_NUM_MAX && std::find(disabledPins.begin(), disabledPins.end(), sclPin) == disabledPins.end())
    {
        disabledPins.push_back(sclPin);
    }
}
}

Gpio::Gpio(Preferences* preferences)
    : _preferences(preferences)
{
    _inst = this;
    _inst->init();
}


bool Gpio::isTriggered(const PinEntry& entry)
{
//    Log->println(" ------------ ");

    if(entry.pin >= _triggerState.size())
    {
        return false;
    }
    uint8_t state = digitalRead(entry.pin);
    uint8_t lastState = (_triggerState[entry.pin] & 0x80) >> 7;

    uint8_t pinState = _triggerState[entry.pin] & 0x7f;
    pinState = pinState << 1 | state;
    _triggerState[entry.pin] = (pinState & 0x7f) | lastState << 7;
//    Log->print("Trigger state: ");
//    Log->println(_triggerState[entry.pin], 2);

    pinState = pinState & 0x07;
//    Log->print("Val: ");
//    Log->println(pinState);


    if(pinState != 0x00 && pinState != 0x07)
    {
        return false;
    }
//    Log->print("Last State: ");
//    Log->println(lastState);
//    Log->print("State: ");
//    Log->println(state);

    if(state != lastState)
    {
//        Log->print("State changed: ");
//        Log->println(state);
        _triggerState[entry.pin] = (pinState & 0x7f) | state << 7;
    }
    else
    {
        return false;
    }

    if(entry.role == PinRole::GeneralInputPullDown || entry.role == PinRole::GeneralInputPullUp || entry.role == PinRole::DoorSensorDoorOpenOnConnected || entry.role == PinRole::DoorSensorDoorClosedOnConnected)
    {
        return true;
    }

    return state == LOW;
}

void Gpio::onTimer()
{
    for(const auto& entry : _inst->_pinConfiguration)
    {
        switch(entry.role)
        {
            case PinRole::InputLock:
            case PinRole::InputUnlock:
            case PinRole::InputUnlatch:
            case PinRole::InputLockNgo:
            case PinRole::InputLockNgoUnlatch:
            case PinRole::InputElectricStrikeActuation:
            case PinRole::InputActivateRTO:
            case PinRole::InputActivateCM:
            case PinRole::InputDeactivateRtoCm:
            case PinRole::InputDeactivateRTO:
            case PinRole::InputDeactivateCM:
            case PinRole::GeneralInputPullDown:
            case PinRole::GeneralInputPullUp:
            case PinRole::DoorSensorDoorOpenOnConnected:
            case PinRole::DoorSensorDoorClosedOnConnected:
                if(isTriggered(entry))
                {
                    const InputEvent event{getGpioAction(entry), entry.pin, xTaskGetTickCount()};
                    xQueueSend(_inputEvents, &event, 0);
                }
                break;
            case PinRole::OutputHighLocked:
            case PinRole::OutputHighUnlocked:
            case PinRole::OutputHighMotorBlocked:
            case PinRole::OutputHighRtoActive:
            case PinRole::OutputHighCmActive:
            case PinRole::OutputHighRtoOrCmActive:
            case PinRole::GeneralOutput:
            case PinRole::Ethernet:
            // ignore. This case should not occur since pins are configured as output
            default:
                break;
        }
    }
}

void Gpio::sampleInputs(TimerHandle_t)
{
    _inst->onTimer();
}

void Gpio::pollInputs()
{
    InputEvent event;
    while(_inputEvents && xQueueReceive(_inputEvents, &event, 0) == pdTRUE)
    {
        // Never replay an old physical command after a long network stall.
        if(xTaskGetTickCount() - event.sampled <= pdMS_TO_TICKS(5000))
        {
            notify(event.action, event.pin);
            break;
        }
    }
}

void Gpio::init()
{
    _inst->_triggerState.assign(GPIO_NUM_MAX, 0);
    _inst->setPins();
    auto* preferences = _inst->_preferences;
    std::vector<int> displayPins;
    if(preferences->getBool(preference_ssd1306_enabled, false))
    {
        displayPins.push_back(preferences->getInt(preference_ssd1306_sda, -1));
        displayPins.push_back(preferences->getInt(preference_ssd1306_scl, -1));
    }
    if(preferences->getBool(preference_ssd1306_second_enabled, false))
    {
        displayPins.push_back(preferences->getInt(preference_ssd1306_second_sda, -1));
        displayPins.push_back(preferences->getInt(preference_ssd1306_second_scl, -1));
    }
    if(!_inst->validAccessoryPins(_inst->_pinConfiguration, preferences->getInt(preference_ws2812_gpio, -1), displayPins))
    {
        Log->println("Invalid saved OLED or LED GPIO assignment. Correct it on the GPIO page and reboot.");
        return;
    }
    _inst->_ws2812 = new Ws2812StatusLed(preferences);
    _inst->_statusDisplay = new Ssd1306StatusDisplay(preferences);
    _inst->_ws2812->begin();
    _inst->_statusDisplay->begin();
    _inst->startWs2812Task();
}

void Gpio::startWs2812Task()
{
    if(_ws2812 != nullptr && _ws2812Task == nullptr &&
            xTaskCreate(ws2812Task, "ws2812", 3072, this, 1, &_ws2812Task) != pdPASS)
    {
        Log->println("LED task creation failed; using main-loop fallback");
    }
    if(_statusDisplay != nullptr && _statusDisplayTask == nullptr &&
            xTaskCreate(statusDisplayTask, "oled", 6144, this, 1, &_statusDisplayTask) != pdPASS)
    {
        Log->println("Display task creation failed; using main-loop fallback");
    }
}

void Gpio::ws2812Task(void* parameter)
{
    Gpio* gpio = static_cast<Gpio*>(parameter);
    TickType_t wakeTime = xTaskGetTickCount();
    while(true)
    {
        if(gpio != nullptr && gpio->_ws2812 != nullptr)
        {
            gpio->_ws2812->update();
        }
        vTaskDelayUntil(&wakeTime, pdMS_TO_TICKS(10));
    }
}

void Gpio::statusDisplayTask(void* parameter)
{
    Gpio* gpio = static_cast<Gpio*>(parameter);
    while(true)
    {
        gpio->_statusDisplay->update();
        vTaskDelay(1);
    }
}

void Gpio::setPins()
{
    loadPinConfiguration();

    bool hasInputPin = false;

    if (_inst->_preferences->getBool(preference_cred_bypass_boot_btn_enabled, false))
    {
        pinMode(BOOT_BUTTON_GPIO, INPUT);
    }
    for(const char* key : {preference_cred_bypass_gpio_high, preference_cred_bypass_gpio_low})
    {
        const int pin = _inst->_preferences->getInt(key, -1);
        if(pin >= 0 && validMfaPin(pin, &_inst->availablePins()))
            pinMode(pin, INPUT);
    }

    for(const auto& entry : _inst->_pinConfiguration)
    {
        const auto it = std::find(_inst->availablePins().begin(), _inst->availablePins().end(), entry.pin);

        if(it == _inst->availablePins().end())
        {
            continue;
        }

        switch(entry.role)
        {
            case PinRole::InputLock:
            case PinRole::InputUnlock:
            case PinRole::InputUnlatch:
            case PinRole::InputLockNgo:
            case PinRole::InputLockNgoUnlatch:
            case PinRole::InputElectricStrikeActuation:
            case PinRole::InputActivateRTO:
            case PinRole::InputActivateCM:
            case PinRole::InputDeactivateRtoCm:
            case PinRole::InputDeactivateRTO:
            case PinRole::InputDeactivateCM:
            case PinRole::GeneralInputPullUp:
            case PinRole::DoorSensorDoorOpenOnConnected:
            case PinRole::DoorSensorDoorClosedOnConnected:
                pinMode(entry.pin, INPUT_PULLUP);
                hasInputPin = true;
                break;
            case PinRole::GeneralInputPullDown:
                pinMode(entry.pin, INPUT_PULLDOWN);
                hasInputPin = true;
                break;
            case PinRole::OutputHighLocked:
            case PinRole::OutputHighUnlocked:
            case PinRole::OutputHighMotorBlocked:
            case PinRole::OutputHighRtoActive:
            case PinRole::OutputHighCmActive:
            case PinRole::OutputHighRtoOrCmActive:
            case PinRole::GeneralOutput:
            case PinRole::OutputHighMqttConnected:
            case PinRole::OutputHighNetworkConnected:
            case PinRole::OutputHighBluetoothCommError:
            case PinRole::OutputHighBluetoothComm:
            case PinRole::OutputHighDoorOpen:
            case PinRole::OutputHighDoorClosed:
                pinMode(entry.pin, OUTPUT);
                break;
            case PinRole::Ws2812Data:
            case PinRole::Ssd1306I2c:
            case PinRole::Ethernet:
            default:
                break;
        }
    }

    if(hasInputPin && _first)
    {
        _first = false;
        _inputEvents = xQueueCreate(32, sizeof(InputEvent));
        TimerHandle_t timer = _inputEvents ? xTimerCreate("gpio-in", pdMS_TO_TICKS(100), pdTRUE, nullptr, sampleInputs) : nullptr;
        if(!timer || xTimerStart(timer, 0) != pdPASS)
        {
            if(timer) xTimerDelete(timer, portMAX_DELAY);
            if(_inputEvents) vQueueDelete(_inputEvents);
            _inputEvents = nullptr;
            Log->println("Could not start GPIO input sampling");
        }
    }
}

const std::vector<uint8_t>& Gpio::availablePins() const
{
    return _availablePins;
}

void Gpio::loadPinConfiguration()
{
    Log->println("Load GPIO configuration");
    size_t storedLength = _preferences->getBytesLength(preference_gpio_configuration);
    if(storedLength == 0)
    {
        return;
    }

    uint8_t serialized[storedLength];
    memset(serialized, 0, sizeof(serialized));

    size_t size = _preferences->getBytes(preference_gpio_configuration, serialized, sizeof(serialized));

    if(size == 0)
    {
        return;
    }

    size_t numEntries = size / 2;

    _pinConfiguration.clear();
    _pinConfiguration.reserve(numEntries);

    std::vector<int> disabledPins = getDisabledPins();

    for(int i=0; i < numEntries; i++)
    {
        PinEntry entry;
        entry.pin = serialized[i * 2];
        Log->print("Pin ");
        Log->println(entry.pin);

        if(std::find(disabledPins.begin(), disabledPins.end(), entry.pin) == disabledPins.end())
        {
            entry.role = (PinRole) serialized[(i * 2 + 1)];
            Log->println("Not found in Ethernet disabled pins");
            Log->print("Role: ");
            Log->println(getRoleDescription(entry.role));
        }
        else
        {
            if(isSsd1306DisplayPin(_preferences, entry.pin))
            {
                entry.role = PinRole::Ssd1306I2c;
            }
            else
            {
                entry.role = PinRole::Ethernet;
            }
            Log->println("Found in Ethernet disabled pins");
            Log->print("Role: ");
            Log->println(getRoleDescription(entry.role));
        }
        if(entry.role != PinRole::Disabled)
        {
            if(entry.role == PinRole::Ws2812Data)
            {
                _preferences->putInt(preference_ws2812_gpio, entry.pin);
            }
            else if(entry.role == PinRole::Ssd1306I2c)
            {
                // I2C display pins are configured through dedicated SSD1306 settings.
            }
            else
            {
                _pinConfiguration.push_back(entry);
            }
        }
    }
}

const std::vector<int> Gpio::getDisabledPins(bool includeDisplays) const
{
    std::vector<int> disabledPins;

    if (_preferences->getBool(preference_cred_bypass_boot_btn_enabled, false))
    {
        disabledPins.push_back(BOOT_BUTTON_GPIO);
    }
    if (_preferences->getInt(preference_cred_bypass_gpio_high, -1) > -1)
    {
        disabledPins.push_back(_preferences->getInt(preference_cred_bypass_gpio_high, -1));
    }
    if (_preferences->getInt(preference_cred_bypass_gpio_low, -1) > -1)
    {
        disabledPins.push_back(_preferences->getInt(preference_cred_bypass_gpio_low, -1));
    }

    switch(_preferences->getInt(preference_network_hardware, 0))
    {
    case 2:
        disabledPins.push_back(ETH_PHY_CS_GENERIC_W5500);
        disabledPins.push_back(ETH_PHY_IRQ_GENERIC_W5500);
        disabledPins.push_back(ETH_PHY_RST_GENERIC_W5500);
        disabledPins.push_back(ETH_PHY_SPI_SCK_GENERIC_W5500);
        disabledPins.push_back(ETH_PHY_SPI_MISO_GENERIC_W5500);
        disabledPins.push_back(ETH_PHY_SPI_MOSI_GENERIC_W5500);
        break;
    case 3:
        disabledPins.push_back(ETH_PHY_CS_M5_W5500);
        disabledPins.push_back(ETH_PHY_IRQ_M5_W5500);
        disabledPins.push_back(ETH_PHY_RST_M5_W5500);
        disabledPins.push_back(ETH_PHY_SPI_SCK_M5_W5500);
        disabledPins.push_back(ETH_PHY_SPI_MISO_M5_W5500);
        disabledPins.push_back(ETH_PHY_SPI_MOSI_M5_W5500);
        break;
    case 10:
        disabledPins.push_back(ETH_PHY_CS_M5_W5500_S3);
        disabledPins.push_back(ETH_PHY_IRQ_M5_W5500);
        disabledPins.push_back(ETH_PHY_RST_M5_W5500);
        disabledPins.push_back(ETH_PHY_SPI_SCK_M5_W5500_S3);
        disabledPins.push_back(ETH_PHY_SPI_MISO_M5_W5500_S3);
        disabledPins.push_back(ETH_PHY_SPI_MOSI_M5_W5500_S3);
        break;
    case 9:
        disabledPins.push_back(ETH_PHY_CS_ETH01EVO);
        disabledPins.push_back(ETH_PHY_IRQ_ETH01EVO);
        disabledPins.push_back(ETH_PHY_RST_ETH01EVO);
        disabledPins.push_back(ETH_PHY_SPI_SCK_ETH01EVO);
        disabledPins.push_back(ETH_PHY_SPI_MISO_ETH01EVO);
        disabledPins.push_back(ETH_PHY_SPI_MOSI_ETH01EVO);
        break;
    case 6:
        disabledPins.push_back(ETH_PHY_CS_M5_W5500);
        disabledPins.push_back(ETH_PHY_IRQ_M5_W5500);
        disabledPins.push_back(ETH_PHY_RST_M5_W5500);
        disabledPins.push_back(ETH_PHY_SPI_SCK_M5_W5500);
        disabledPins.push_back(ETH_PHY_SPI_MISO_M5_W5500);
        disabledPins.push_back(ETH_PHY_SPI_MOSI_M5_W5500);
        break;
    case 12:
        disabledPins.push_back(ETH_PHY_CS_ELITE_W5500);
        disabledPins.push_back(ETH_PHY_IRQ_ELITE_W5500);
        disabledPins.push_back(ETH_PHY_RST_ELITE_W5500);
        disabledPins.push_back(ETH_PHY_SPI_SCK_ELITE_W5500);
        disabledPins.push_back(ETH_PHY_SPI_MISO_ELITE_W5500);
        disabledPins.push_back(ETH_PHY_SPI_MOSI_ELITE_W5500);
        break;
    case 11:
        disabledPins.push_back(_preferences->getInt(preference_network_custom_cs, -1));
        disabledPins.push_back(_preferences->getInt(preference_network_custom_irq, -1));
        disabledPins.push_back(_preferences->getInt(preference_network_custom_rst, -1));
        disabledPins.push_back(_preferences->getInt(preference_network_custom_sck, -1));
        disabledPins.push_back(_preferences->getInt(preference_network_custom_miso, -1));
        disabledPins.push_back(_preferences->getInt(preference_network_custom_mosi, -1));
        disabledPins.push_back(_preferences->getInt(preference_network_custom_pwr, -1));
        disabledPins.push_back(_preferences->getInt(preference_network_custom_mdc, -1));
        disabledPins.push_back(_preferences->getInt(preference_network_custom_mdio, -1));
        break;
#if defined(CONFIG_IDF_TARGET_ESP32) || defined(CONFIG_IDF_TARGET_ESP32P4)
    case 4:
        disabledPins.push_back(12);
        disabledPins.push_back(ETH_RESET_PIN_LAN8720);
        disabledPins.push_back(ETH_PHY_MDC_LAN8720);
        disabledPins.push_back(ETH_PHY_MDIO_LAN8720);
        break;
    case 5:
        disabledPins.push_back(16);
        disabledPins.push_back(ETH_RESET_PIN_LAN8720);
        disabledPins.push_back(ETH_PHY_MDC_LAN8720);
        disabledPins.push_back(ETH_PHY_MDIO_LAN8720);
        break;
    case 8:
        disabledPins.push_back(5);
        disabledPins.push_back(ETH_RESET_PIN_LAN8720);
        disabledPins.push_back(ETH_PHY_MDC_LAN8720);
        disabledPins.push_back(ETH_PHY_MDIO_LAN8720);
        break;
    case 7:
        disabledPins.push_back(-1);
        disabledPins.push_back(ETH_RESET_PIN_LAN8720);
        disabledPins.push_back(ETH_PHY_MDC_LAN8720);
        disabledPins.push_back(ETH_PHY_MDIO_LAN8720);
        break;
#endif
    default:
        break;
    }

    if(includeDisplays)
    {
        addSsd1306DisplayPins(_preferences, disabledPins, preference_ssd1306_enabled, preference_ssd1306_sda, preference_ssd1306_scl);
        addSsd1306DisplayPins(_preferences, disabledPins, preference_ssd1306_second_enabled, preference_ssd1306_second_sda, preference_ssd1306_second_scl);
    }

    Log->print("GPIO Boot button and Ethernet disabled pins:");
    for_each_n(disabledPins.begin(), disabledPins.size(),
               [](int x)
    {
        Log->print(" ");
        Log->print(x);
    });
    Log->println();
    return disabledPins;
}

bool Gpio::validAccessoryPins(const std::vector<PinEntry>& roles, int ledPin, const std::vector<int>& displayPins) const
{
    auto claimed = getDisabledPins(false);
    const auto claimOutput = [&](int pin)
    {
        if(std::find(_availablePins.begin(), _availablePins.end(), pin) == _availablePins.end() ||
           !GPIO_IS_VALID_OUTPUT_GPIO(pin) || std::find(claimed.begin(), claimed.end(), pin) != claimed.end())
        {
            return false;
        }
        claimed.push_back(pin);
        return true;
    };
    for(int pin : displayPins)
    {
        if(!claimOutput(pin)) return false;
    }
    if(ledPin != -1 && !claimOutput(ledPin)) return false;
    for(const auto& entry : roles)
    {
        if(entry.role == PinRole::Ws2812Data || entry.role == PinRole::Ssd1306I2c ||
           entry.role == PinRole::Disabled || entry.role == PinRole::Ethernet) continue;
        if(std::find(claimed.begin(), claimed.end(), entry.pin) != claimed.end()) return false;
    }
    return true;
}

void Gpio::savePinConfiguration(const std::vector<PinEntry> &pinConfiguration)
{
    Log->println("Save GPIO configuration");
    int8_t serialized[std::max(pinConfiguration.size() * 2, _preferences->getBytesLength(preference_gpio_configuration))];
    memset(serialized, 0, sizeof(serialized));

    std::vector<int> disabledPins = getDisabledPins();
    int ws2812Pin = -1;

    int len = pinConfiguration.size();
    for(int i=0; i < len; i++)
    {
        const auto& entry = pinConfiguration[i];
        Log->print("Pin ");
        Log->println(entry.pin);

        if(entry.role == PinRole::Ws2812Data)
        {
            if(std::find(disabledPins.begin(), disabledPins.end(), entry.pin) == disabledPins.end())
                ws2812Pin = entry.pin;
            Log->print("Role: ");
            Log->println(getRoleDescription(entry.role));
            continue;
        }

        if(std::find(disabledPins.begin(), disabledPins.end(), entry.pin) != disabledPins.end())
        {
            serialized[i * 2] = entry.pin;
            if(isSsd1306DisplayPin(_preferences, entry.pin))
            {
                serialized[i * 2 + 1] = (int8_t)PinRole::Ssd1306I2c;
            }
            else
            {
                serialized[i * 2 + 1] = (int8_t)PinRole::Ethernet;
            }
            Log->println("Found in Ethernet disabled pins");
            Log->print("Role: ");
            Log->println(getRoleDescription((PinRole)serialized[i * 2 + 1]));

        }
        else
        {
            if(entry.role != PinRole::Disabled && entry.role != PinRole::Ethernet && entry.role != PinRole::Ws2812Data && entry.role != PinRole::Ssd1306I2c)
            {
                serialized[i * 2] = entry.pin;
                serialized[i * 2 + 1] = (int8_t) entry.role;
                Log->println("Not found in Ethernet disabled pins");
                Log->print("Role: ");
                Log->println(getRoleDescription(entry.role));
            }
        }
    }

    _preferences->putInt(preference_ws2812_gpio, ws2812Pin);
    _preferences->putBytes(preference_gpio_configuration, serialized, sizeof(serialized));
    reloadWs2812();
    reloadStatusDisplay();
}

const std::vector<PinEntry> &Gpio::pinConfiguration() const
{
    return _pinConfiguration;
}

const PinRole Gpio::getPinRole(const int &pin) const
{
    if(pin >= 0 && _preferences->getInt(preference_ws2812_gpio, -1) == pin)
    {
        return PinRole::Ws2812Data;
    }

    if(isSsd1306DisplayPin(_preferences, pin))
    {
        return PinRole::Ssd1306I2c;
    }

    for(const auto& pinEntry : _pinConfiguration)
    {
        if(pinEntry.pin == pin)
        {
            return pinEntry.role;
        }
    }
    return PinRole::Disabled;
}

const std::vector<uint8_t> Gpio::getPinsWithRole(PinRole role) const
{
    std::vector<uint8_t> result;

    for (uint8_t pin : _availablePins)
    {
        if (getPinRole(pin) == role)
        {
            result.push_back(pin);
        }
    }

    return result;
}

String Gpio::getRoleDescription(const PinRole& role) const
{
    switch(role)
    {
    case PinRole::Disabled:
        return "Disabled";
    case PinRole::InputLock:
        return "Input: Lock";
    case PinRole::InputUnlock:
        return "Input: Unlock";
    case PinRole::InputUnlatch:
        return "Input: Unlatch";
    case PinRole::InputLockNgo:
        return "Input: Lock n Go";
    case PinRole::InputLockNgoUnlatch:
        return "Input: Lock n Go and unlatch";
    case PinRole::InputElectricStrikeActuation:
        return "Input: Electric strike actuation";
    case PinRole::InputActivateRTO:
        return "Input: Activate RTO";
    case PinRole::InputActivateCM:
        return "Input: Activate CM";
    case PinRole::InputDeactivateRtoCm:
        return "Input: Deactivate RTO/CM";
    case PinRole::InputDeactivateRTO:
        return "Input: Deactivate RTO";
    case PinRole::InputDeactivateCM:
        return "Input: Deactivate CM";
    case PinRole::OutputHighLocked:
        return "Output: High when locked";
    case PinRole::OutputHighUnlocked:
        return "Output: High when unlocked";
    case PinRole::OutputHighMotorBlocked:
        return "Output: High when motor blocked";
    case PinRole::OutputHighRtoActive:
        return "Output: High when RTO active";
    case PinRole::OutputHighCmActive:
        return "Output: High when CM active";
    case PinRole::OutputHighRtoOrCmActive:
        return "Output: High when RTO or CM active";
    case PinRole::GeneralOutput:
        return "General output";
    case PinRole::GeneralInputPullDown:
        return "General input (Pull-down)";
    case PinRole::GeneralInputPullUp:
        return "General input (Pull-up)";
    case PinRole::Ethernet:
        return "Ethernet";
    case PinRole::OutputHighMqttConnected:
        return "Output: High when MQTT connected";
    case PinRole::OutputHighNetworkConnected:
        return "Output: High when network connected";
    case PinRole::OutputHighBluetoothComm:
        return "Output: High on bluetooth communication active";
    case PinRole::OutputHighBluetoothCommError:
        return "Output: High on bluetooth communication error";
    case PinRole::Ws2812Data:
        return "WS2812/NeoPixel data";
    case PinRole::Ssd1306I2c:
        return "SSD1306 I2C";
    case PinRole::DoorSensorDoorOpenOnConnected:
        return "Door sensor: Door open on connected";
    case PinRole::DoorSensorDoorClosedOnConnected:
        return "Door sensor: Door closed on connected";
    case PinRole::OutputHighDoorOpen:
        return "Output: High when door is open";
    case PinRole::OutputHighDoorClosed:
        return "Output: High when door is closed";
    default:
        return "Unknown";
    }
}

GpioAction Gpio::getGpioAction(const PinEntry& entry) const
{
    switch(entry.role)
    {
        case PinRole::Disabled:
            return GpioAction::None;
        case PinRole::InputLock:
            return GpioAction::Lock;
        case PinRole::InputUnlock:
            return GpioAction::Unlock;
        case PinRole::InputUnlatch:
            return GpioAction::Unlatch;
        case PinRole::InputLockNgo:
            return GpioAction::LockNgo;
        case PinRole::InputLockNgoUnlatch:
            return GpioAction::LockNgoUnlatch;
        case PinRole::InputElectricStrikeActuation:
            return GpioAction::ElectricStrikeActuation;
        case PinRole::InputActivateRTO:
            return GpioAction::ActivateRTO;
        case PinRole::InputActivateCM:
            return GpioAction::ActivateCM;
        case PinRole::InputDeactivateRtoCm:
            return GpioAction::DeactivateRtoCm;
        case PinRole::InputDeactivateRTO:
            return GpioAction::DeactivateRTO;
        case PinRole::InputDeactivateCM:
            return GpioAction::DeactivateCM;
        case PinRole::DoorSensorDoorOpenOnConnected:
            return (_triggerState[entry.pin] & 0x80) == 0 ? GpioAction::DoorSensorOpen : GpioAction::DoorSensorClosed;
        case PinRole::DoorSensorDoorClosedOnConnected:
            return (_triggerState[entry.pin] & 0x80) == 0 ? GpioAction::DoorSensorClosed : GpioAction::DoorSensorOpen;
        case PinRole::GeneralInputPullDown:
        case PinRole::GeneralInputPullUp:
            return GpioAction::GeneralInput;

        case PinRole::GeneralOutput:
        case PinRole::Ethernet:
        case PinRole::OutputHighLocked:
        case PinRole::OutputHighUnlocked:
        case PinRole::OutputHighMotorBlocked:
        case PinRole::OutputHighRtoActive:
        case PinRole::OutputHighCmActive:
        case PinRole::OutputHighRtoOrCmActive:
        case PinRole::OutputHighMqttConnected:
        case PinRole::OutputHighNetworkConnected:
        case PinRole::OutputHighBluetoothComm:
        case PinRole::OutputHighBluetoothCommError:
        case PinRole::OutputHighDoorOpen:
        case PinRole::OutputHighDoorClosed:
        default:
            return GpioAction::None;
    }
}


void Gpio::getConfigurationText(String& text, const std::vector<PinEntry>& pinConfiguration, const String& linebreak) const
{
    for(const auto& entry : pinConfiguration)
    {
        if(entry.role != PinRole::Disabled)
        {
            text.concat("GPIO ");
            text.concat(entry.pin);
            if(entry.pin < 10)
            {
                text.concat(' ');
            }
            text.concat(": ");
            text.concat(getRoleDescription(entry.role));
            text.concat(linebreak);
        }
    }

    int ws2812Pin = _preferences->getInt(preference_ws2812_gpio, -1);
    if(ws2812Pin > -1)
    {
        text.concat("GPIO ");
        text.concat(ws2812Pin);
        if(ws2812Pin < 10)
        {
            text.concat(' ');
        }
        text.concat(": ");
        text.concat(getRoleDescription(PinRole::Ws2812Data));
        text.concat(linebreak);
    }

    if(_preferences->getBool(preference_ssd1306_enabled, false))
    {
        int sdaPin = _preferences->getInt(preference_ssd1306_sda, -1);
        int sclPin = _preferences->getInt(preference_ssd1306_scl, -1);
        if(sdaPin > -1)
        {
            text.concat("GPIO ");
            text.concat(sdaPin);
            if(sdaPin < 10)
            {
                text.concat(' ');
            }
            text.concat(": SSD1306 display 1 SDA");
            text.concat(linebreak);
        }
        if(sclPin > -1)
        {
            text.concat("GPIO ");
            text.concat(sclPin);
            if(sclPin < 10)
            {
                text.concat(' ');
            }
            text.concat(": SSD1306 display 1 SCL");
            text.concat(linebreak);
        }
    }
    if(_preferences->getBool(preference_ssd1306_second_enabled, false))
    {
        int sdaPin = _preferences->getInt(preference_ssd1306_second_sda, -1);
        int sclPin = _preferences->getInt(preference_ssd1306_second_scl, -1);
        if(sdaPin > -1)
        {
            text.concat("GPIO ");
            text.concat(sdaPin);
            if(sdaPin < 10)
            {
                text.concat(' ');
            }
            text.concat(": SSD1306 display 2 SDA");
            text.concat(linebreak);
        }
        if(sclPin > -1)
        {
            text.concat("GPIO ");
            text.concat(sclPin);
            if(sclPin < 10)
            {
                text.concat(' ');
            }
            text.concat(": SSD1306 display 2 SCL");
            text.concat(linebreak);
        }
    }
}

const std::vector<PinRole>& Gpio::getAllRoles() const
{
    return _allRoles;
}

void Gpio::notify(const GpioAction &action, const int& pin)
{
    for(auto& callback : _callbacks)
    {
        callback(action, pin);
    }
}

void Gpio::addCallback(std::function<void(const GpioAction&, const int&)> callback)
{
    _callbacks.push_back(callback);
}

void Gpio::update()
{
    // Run callbacks with the network loop that owns their MQTT state map.
    pollInputs();
    if(_ws2812Task == nullptr)
    {
        if(_ws2812 != nullptr) _ws2812->update();
    }
    if(_statusDisplayTask == nullptr && _statusDisplay != nullptr)
    {
        _statusDisplay->update();
    }
}

void Gpio::reloadWs2812()
{
    if(_ws2812 != nullptr)
    {
        _ws2812->reload();
    }
}

void Gpio::reloadStatusDisplay()
{
    if(_statusDisplay != nullptr)
    {
        _statusDisplay->reload();
    }
}

void Gpio::testWs2812()
{
    if(_ws2812 != nullptr)
    {
        _ws2812->test();
    }
}

void Gpio::testStatusDisplay()
{
    if(_statusDisplay != nullptr)
    {
        _statusDisplay->test();
    }
}

void Gpio::triggerWs2812(Ws2812Trigger trigger)
{
    if(_ws2812 != nullptr)
    {
        _ws2812->trigger(trigger);
    }
}

void Gpio::setStatusDisplayConnectivity(bool networkConnected, bool mqttConnected)
{
    if(_statusDisplay != nullptr)
    {
        _statusDisplay->setConnectivity(networkConnected, mqttConnected);
    }
}

void Gpio::setStatusDisplayLockStatus(const char* status)
{
    if(_statusDisplay != nullptr)
    {
        _statusDisplay->setLockStatus(status);
    }
}

void Gpio::setStatusDisplayOpenerStatus(const char* status)
{
    if(_statusDisplay != nullptr)
    {
        _statusDisplay->setOpenerStatus(status);
    }
}

void Gpio::triggerStatusDisplayDoorbell(bool locked)
{
    if(_statusDisplay != nullptr)
    {
        _statusDisplay->triggerDoorbell(locked);
    }
}

void Gpio::setWs2812TriggerState(Ws2812Trigger trigger, bool active)
{
    if(_ws2812 != nullptr)
    {
        _ws2812->setTriggerState(trigger, active);
    }
}

void Gpio::setPinOutput(const uint8_t& pin, const uint8_t& state)
{
    digitalWrite(pin, state);
}

void Gpio::setPinOutput(const std::vector<uint8_t>& pins, const uint8_t& state)
{
    for(const auto& pin : pins)
    {
        digitalWrite(pin, state);
    }
}
