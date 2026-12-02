#pragma once

#include <Preferences.h>
#include "ArduinoJson.h"
#include <PsychicHttp.h>
#include <vector>
#include <mutex>

class ImportExport
{
public:
    explicit ImportExport(Preferences* preferences, const std::vector<uint8_t>* availablePins = nullptr);
    void exportHttpsJson(JsonDocument &json);
    void exportMqttsJson(JsonDocument &json);
    void exportNukiHubJson(JsonDocument &json, bool redacted = false, bool pairing = false, bool nuki = false, bool nukiOpener = false);
    JsonDocument importJson(JsonDocument &doc);
    static bool importSucceeded(const JsonDocument& result, bool& changed);
    int checkDuoAuth(const String& id, const String& cookie, const String& owner, int type);
    bool consumeApproval(const String& cookie, const String& owner, const String& action);
    int checkDuoApprove();
    bool startDuoAuth(char* pushType, int type = -1, const String& id = "", const String& owner = "",
                      const String& action = "", bool remember = false);
    bool getTOTPEnabled();
    bool getBypassEnabled();
    bool checkTOTP(String* totpKey);
    bool checkBypass(String bypass);
    bool getDuoEnabled();
    bool getBypassGPIOEnabled();
    int getBypassGPIOHigh();
    int getBypassGPIOLow();
    void readSettings();
    JsonDocument _duoSessions;
    JsonDocument _totpSessions;
    JsonDocument _bypassSessions;
    int64_t _lastCodeCheck = 0;
    int64_t _lastCodeCheck2 = 0;
    int _invalidCount = 0;
    int _invalidCount2 = 0;
private:
    void saveSessions();
    Preferences* _preferences;
    const std::vector<uint8_t>* _availablePins;
    struct tm timeinfo;
    bool _totpEnabled = false;
    bool _bypassEnabled = false;
    bool _duoActiveRequest = false;
    bool _duoEnabled = false;
    bool _bypassGPIO = false;
    bool _updateTime = false;
    int _bypassGPIOHigh = -1;
    int _bypassGPIOLow = -1;
    int64_t _duoRequestTS = 0;
    String _duoTransactionId;
    String _duoHost;
    String _duoSkey;
    String _duoIkey;
    String _duoUser;
    String _duoCheckId;
    String _duoOwner, _duoAction;
    int _duoType = -1;
    bool _duoRemember = false;
    bool _duoApproved = false;
    std::mutex _duoMutex;
    String _totpKey;
    String _bypassKey;
};

