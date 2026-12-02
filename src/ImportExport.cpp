#include <algorithm>
#include <memory>
#include "ImportExport.h"
#include "EspMillis.h"
#include "SPIFFS.h"
#include "Logger.h"
#include "PreferencesKeys.h"
#include "util/HexDecode.h"
#include "util/MfaPin.h"
#include "util/LowMemory.h"
#include <DuoAuthLib.h>
#include <TOTP-RC6236-generator.hpp>

ImportExport::ImportExport(Preferences *preferences, const std::vector<uint8_t>* availablePins)
    : _preferences(preferences), _availablePins(availablePins)
{
    readSettings();
}

void ImportExport::readSettings()
{
    _duoEnabled = _bypassGPIO = false;
    _bypassGPIOHigh = _bypassGPIOLow = -1;
    if (_preferences->getBool(preference_cred_duo_enabled, false) && !lowMemoryMode())
    {
        _duoEnabled = true;
        _duoHost = _preferences->getString(preference_cred_duo_host, "");
        _duoIkey = _preferences->getString(preference_cred_duo_ikey, "");
        _duoSkey = _preferences->getString(preference_cred_duo_skey, "");
        _duoUser = _preferences->getString(preference_cred_duo_user, "");

        if (_duoHost == "" || _duoIkey == "" || _duoSkey == "" || _duoUser == "" || !_preferences->getBool(preference_update_time, false))
        {
            _duoEnabled = false;
        }
        else
        {
            _bypassGPIO = _preferences->getBool(preference_cred_bypass_boot_btn_enabled, false);
            const int high = _preferences->getInt(preference_cred_bypass_gpio_high, -1);
            const int low = _preferences->getInt(preference_cred_bypass_gpio_low, -1);
            if(validMfaPin(high, _availablePins)) _bypassGPIOHigh = high;
            if(validMfaPin(low, _availablePins)) _bypassGPIOLow = low;
        }
    }

    _totpKey = _preferences->getString(preference_totp_secret, "");
    _totpEnabled = _preferences->getBool(preference_totp_enabled, false) && _totpKey.length() > 0;
    _bypassKey = _preferences->getString(preference_bypass_secret, "");
    _bypassEnabled = _bypassKey.length() > 0;
    _updateTime = _preferences->getBool(preference_update_time, false);
}

bool ImportExport::getDuoEnabled()
{
    return _duoEnabled;
}

bool ImportExport::getTOTPEnabled()
{
    return _totpEnabled;
}

bool ImportExport::getBypassEnabled()
{
    return _bypassEnabled;
}

bool ImportExport::getBypassGPIOEnabled()
{
    return _bypassGPIO;
}

int ImportExport::getBypassGPIOHigh()
{
    return _bypassGPIOHigh;
}
int ImportExport::getBypassGPIOLow()
{
    return _bypassGPIOLow;
}

bool ImportExport::startDuoAuth(char* pushType, int type, const String& id, const String& owner,
                                const String& action, bool remember)
{
    std::lock_guard<std::mutex> guard(_duoMutex);
    int64_t timeout = esp_timer_get_time() - (30 * 1000 * 1000L);
    if((!_duoActiveRequest && !_duoApproved) || timeout > _duoRequestTS)
    {
        _duoActiveRequest = _duoApproved = false;
        DuoAuthLib duoAuth;
        bool duoRequestResult;
        duoAuth.begin(_duoHost.c_str(), _duoIkey.c_str(), _duoSkey.c_str(), &timeinfo);
        duoAuth.setPushType(pushType);
        duoRequestResult = duoAuth.pushAuth((char*)_duoUser.c_str(), true);

        if(duoRequestResult == true)
        {
            _duoType = type;
            _duoRemember = remember;
            _duoCheckId = id;
            _duoOwner = owner;
            _duoAction = action;
            _duoTransactionId = duoAuth.getAuthTxId();
            _duoActiveRequest = true;
            _duoRequestTS = esp_timer_get_time();
            Log->println("Duo MFA Auth sent");
            return true;
        }
        else
        {
            Log->println("Failed Duo MFA Auth");
            return false;
        }
    }
    return false; // Another browser or MQTT already owns the pending push.
}

bool ImportExport::consumeApproval(const String& cookie, const String& owner, const String& action)
{
    std::lock_guard<std::mutex> guard(_duoMutex);
    if(!_duoApproved || cookie.isEmpty() || owner.isEmpty() || cookie != _duoCheckId || owner != _duoOwner ||
       action.length() != 64 || action != _duoAction || esp_timer_get_time() - _duoRequestTS > 30000000)
        return false;
    _duoApproved = false;
    return true;
}

void ImportExport::saveSessions()
{
    if(_updateTime)
    {
        if (!SPIFFS.begin(true))
        {
            Log->println("SPIFFS Mount Failed");
        }
        else
        {
            File file;
            file = SPIFFS.open("/duosessions.json", "w");
            serializeJson(_duoSessions, file);
            file.close();
        }
    }
}

int ImportExport::checkDuoAuth(const String& id, const String& cookie, const String& owner, int type)
{
    std::lock_guard<std::mutex> guard(_duoMutex);
    if(!_duoActiveRequest || type < 0 || type != _duoType || id.isEmpty() || owner.isEmpty() || id != _duoCheckId ||
       id != cookie || owner != _duoOwner || esp_timer_get_time() - _duoRequestTS > 30000000)
        return 0;
    DuoAuthLib duo;
    duo.begin(_duoHost.c_str(), _duoIkey.c_str(), _duoSkey.c_str(), &timeinfo);
    duo.authStatus(_duoTransactionId);
    if(duo.pushWaiting()) return 2;
    _duoActiveRequest = false;
    _duoTransactionId = "";
    if(!duo.authSuccessful())
    {
        if(type == 0 && _preferences->getBool(preference_mfa_reconfigure, false))
        {
            _preferences->putBool(preference_cred_duo_enabled, false);
            _duoEnabled = false;
            _preferences->putBool(preference_mfa_reconfigure, false);
        }
        return 0;
    }
    if(type == 0)
    {
        int64_t duration = _duoRemember
            ? 3600LL * _preferences->getInt(preference_cred_session_lifetime_duo_remember, 720)
            : _preferences->getInt(preference_cred_session_lifetime_duo, 3600);
        struct timeval now;
        gettimeofday(&now, nullptr);
        _duoSessions[id] = (now.tv_sec + duration) * 1000000LL + now.tv_usec;
        saveSessions();
        if(_preferences->getBool(preference_mfa_reconfigure, false))
            _preferences->putBool(preference_mfa_reconfigure, false);
    }
    else
    {
        _duoApproved = true;
        _duoRequestTS = esp_timer_get_time();
    }
    return 1;
}

int ImportExport::checkDuoApprove()
{
    std::lock_guard<std::mutex> guard(_duoMutex);
    const char* duo_host = _duoHost.c_str();
    const char* duo_ikey = _duoIkey.c_str();
    const char* duo_skey = _duoSkey.c_str();
    const char* duo_user = _duoUser.c_str();

    DuoAuthLib duoAuth;
    if(_duoActiveRequest && _duoType == -1)
    {
        duoAuth.begin(duo_host, duo_ikey, duo_skey, &timeinfo);

        Log->println("Checking Duo Push Status...");
        duoAuth.authStatus(_duoTransactionId);

        if(duoAuth.pushWaiting())
        {
            Log->println("Duo Push Waiting...");
            return 2;
        }
        else
        {
            if (duoAuth.authSuccessful())
            {
                Log->println("Successful Duo MFA Auth");
                _duoActiveRequest = false;
                _duoTransactionId = "";
                _duoCheckId = "";
                return 1;
            }
            else
            {
                Log->println("Failed Duo MFA Auth");
                _duoActiveRequest = false;
                _duoTransactionId = "";
                _duoCheckId = "";
                return 0;
            }
        }
    }
    return 0;
}

bool ImportExport::checkTOTP(String* totpKey)
{
    if(_totpEnabled)
    {
        if((pow(_invalidCount, 5) + _lastCodeCheck) > espMillis())
        {
            _lastCodeCheck = espMillis();
            return false;
        }

        _lastCodeCheck = espMillis();

        const String& key = *totpKey;

        time_t now;
        time(&now);
        int totpTime = -60;

        const bool sixDigits = key.length() == 6 && strspn(key.c_str(), "0123456789") == 6;
        while (sixDigits && totpTime <= 60)
        {
            std::unique_ptr<String> expected(TOTP::currentOTP(now, _totpKey, 30, 6, totpTime));

            if(expected && key == *expected)
            {
                _invalidCount = 0;
                Log->println("Successful TOTP MFA Auth");
                return true;
            }
            totpTime += 30;
        }
        _invalidCount++;
        Log->println("Failed TOTP MFA Auth");
    }
    return false;
}

bool ImportExport::checkBypass(String bypass)
{
    if(_bypassEnabled)
    {
        if((pow(_invalidCount2, 5) + _lastCodeCheck2) > espMillis())
        {
            _lastCodeCheck2 = espMillis();
            return false;
        }

        _lastCodeCheck2 = espMillis();

        if(bypass == _bypassKey)
        {
            _invalidCount2 = 0;
            Log->println("Successful Bypass MFA Auth");
            return true;
        }
        _invalidCount2++;
        Log->println("Failed Bypass MFA Auth");
    }
    return false;
}

void ImportExport::exportHttpsJson(JsonDocument &json)
{
    if (!SPIFFS.begin(true))
    {
        Log->println("SPIFFS Mount Failed");
    }
    else
    {
        File file = SPIFFS.open("/http_ssl.crt");
        if (!file || file.isDirectory())
        {
            Log->println("http_ssl.crt not found");
        }
        else
        {
            Log->println("Reading http_ssl.crt");
            json["http_ssl.crt"] = file.readString();
            file.close();
        }
    }

    if (!SPIFFS.begin(true))
    {
        Log->println("SPIFFS Mount Failed");
    }
    else
    {
        File file = SPIFFS.open("/http_ssl.key");
        if (!file || file.isDirectory())
        {
            Log->println("http_ssl.key not found");
        }
        else
        {
            Log->println("Reading http_ssl.key");
            json["http_ssl.key"] = file.readString();
            file.close();
        }
    }
}

void ImportExport::exportMqttsJson(JsonDocument &json)
{
    if (!SPIFFS.begin(true))
    {
        Log->println("SPIFFS Mount Failed");
    }
    else
    {
        File file = SPIFFS.open("/mqtt_ssl.ca");
        if (!file || file.isDirectory())
        {
            Log->println("mqtt_ssl.ca not found");
        }
        else
        {
            Log->println("Reading mqtt_ssl.ca");
            json["mqtt_ssl.ca"] = file.readString();
            file.close();
        }
    }

    if (!SPIFFS.begin(true))
    {
        Log->println("SPIFFS Mount Failed");
    }
    else
    {
        File file = SPIFFS.open("/mqtt_ssl.crt");
        if (!file || file.isDirectory())
        {
            Log->println("mqtt_ssl.crt not found");
        }
        else
        {
            Log->println("Reading mqtt_ssl.crt");
            json["mqtt_ssl.crt"] = file.readString();
            file.close();
        }
    }

    if (!SPIFFS.begin(true))
    {
        Log->println("SPIFFS Mount Failed");
    }
    else
    {
        File file = SPIFFS.open("/mqtt_ssl.key");
        if (!file || file.isDirectory())
        {
            Log->println("mqtt_ssl.key not found");
        }
        else
        {
            Log->println("Reading mqtt_ssl.key");
            json["mqtt_ssl.key"] = file.readString();
            file.close();
        }
    }
}

void ImportExport::exportNukiHubJson(JsonDocument &json, bool redacted, bool pairing, bool nuki, bool nukiOpener)
{
    DebugPreferences debugPreferences;

    const std::vector<char*> keysPrefs = debugPreferences.getPreferencesKeys();
    const std::vector<char*> boolPrefs = debugPreferences.getPreferencesBoolKeys();
    const std::vector<char*> redactedPrefs = debugPreferences.getPreferencesRedactedKeys();
    const std::vector<char*> bytePrefs = debugPreferences.getPreferencesByteKeys();

    for(const auto& key : keysPrefs)
    {
        if(strcmp(key, preference_show_secrets) == 0)
        {
            continue;
        }
        if(strcmp(key, preference_latest_version) == 0)
        {
            continue;
        }
        if(strcmp(key, preference_totp_secret) == 0)
        {
            continue;
        }
        if(strcmp(key, preference_bypass_secret) == 0)
        {
            continue;
        }
        if(strcmp(key, preference_admin_secret) == 0)
        {
            continue;
        }
        if(!redacted) if(std::find(redactedPrefs.begin(), redactedPrefs.end(), key) != redactedPrefs.end())
            {
                continue;
            }
        if(!_preferences->isKey(key))
        {
            json[key] = "";
        }
        else if(std::find(boolPrefs.begin(), boolPrefs.end(), key) != boolPrefs.end())
        {
            json[key] = _preferences->getBool(key) ? "1" : "0";
        }
        else
        {
            switch(_preferences->getType(key))
            {
            case PT_I8:
                json[key] = String(_preferences->getChar(key));
                break;
            case PT_I16:
                json[key] = String(_preferences->getShort(key));
                break;
            case PT_I32:
                json[key] = String(_preferences->getInt(key));
                break;
            case PT_I64:
                json[key] = String(_preferences->getLong64(key));
                break;
            case PT_U8:
                json[key] = String(_preferences->getUChar(key));
                break;
            case PT_U16:
                json[key] = String(_preferences->getUShort(key));
                break;
            case PT_U32:
                json[key] = String(_preferences->getUInt(key));
                break;
            case PT_U64:
                json[key] = String(_preferences->getULong64(key));
                break;
            case PT_STR:
                json[key] = _preferences->getString(key);
                break;
            default:
                json[key] = _preferences->getString(key);
                break;
            }
        }
    }

    const auto exportPairing = [&](bool opener)
    {
        Preferences prefs;
        PairingBytes bytes{};
        const char* device = opener ? "Opener" : "Lock";
        if(!prefs.begin(opener ? "NukiHubopener" : "NukiHub", true) ||
           prefs.getBytes("bleAddress", bytes.address, sizeof(bytes.address)) != sizeof(bytes.address) ||
           prefs.getBytes("secretKeyK", bytes.key, sizeof(bytes.key)) != sizeof(bytes.key) ||
           prefs.getBytes("authorizationId", bytes.authorization, sizeof(bytes.authorization)) != sizeof(bytes.authorization) ||
           !validPairing(bytes))
        {
            json["pairingWarnings"][device] = "Pairing unavailable; omitted from backup.";
            return;
        }
        const auto hex = [&](const char* name, const uint8_t* data, size_t size)
        {
            char encoded[sizeof(bytes.key) * 2 + 1];
            for(size_t i = 0; i < size; ++i) snprintf(encoded + i * 2, 3, "%02x", data[i]);
            json[String(name) + device] = encoded;
        };
        hex("bleAddress", bytes.address, sizeof(bytes.address));
        hex("secretKeyK", bytes.key, sizeof(bytes.key));
        hex("authorizationId", bytes.authorization, sizeof(bytes.authorization));
        uint16_t pin;
        if(prefs.getBytes("securityPinCode", &pin, sizeof(pin)) == sizeof(pin))
            json[String("securityPinCode") + device] = pin;
        if(!opener)
        {
            uint32_t ultraPin;
            if(prefs.getBytes("ultraPinCode", &ultraPin, sizeof(ultraPin)) == sizeof(ultraPin))
                json["ultraPinCodeLock"] = ultraPin;
            json["isUltra"] = prefs.getBool("isUltra", false) ? "1" : "0";
        }
    };
    if(pairing && nuki) exportPairing(false);
    if(pairing && nukiOpener) exportPairing(true);

    for(const auto& key : bytePrefs)
    {
        size_t storedLength = _preferences->getBytesLength(key);
        if(storedLength == 0)
        {
            continue;
        }
        uint8_t serialized[storedLength];
        memset(serialized, 0, sizeof(serialized));
        size_t size = _preferences->getBytes(key, serialized, sizeof(serialized));
        if(size == 0)
        {
            continue;
        }
        char text[255];
        text[0] = '\0';
        for(int i = 0 ; i < size ; i++)
        {
            size_t offset = strlen(text);
            sprintf(&(text[offset]), "%02x", serialized[i]);
        }
        json[key] = text;
        memset(text, 0, sizeof(text));
    }
}

bool ImportExport::importSucceeded(const JsonDocument& result, bool& changed)
{
    changed = false;
    bool ok = !result.overflowed() && result["error"].isNull();
    for(JsonPairConst item : result.as<JsonObjectConst>())
    {
        const char* status = item.value().as<const char*>();
        if(!status) continue;
        if(strcmp(status, "error") == 0) ok = false;
        else if(strcmp(status, "changed") == 0 || strcmp(status, "removed") == 0) changed = true;
    }
    return ok;
}

JsonDocument ImportExport::importJson(JsonDocument &doc)
{
    JsonDocument json;
    if(!doc.is<JsonObject>())
    {
        json["error"] = "Configuration must be a JSON object.";
        return json;
    }
    const char* lockFields[] = {"bleAddressLock", "secretKeyKLock", "authorizationIdLock"};
    const char* openerFields[] = {"bleAddressOpener", "secretKeyKOpener", "authorizationIdOpener"};
    PairingBytes lock{}, opener{};
    const auto hasPairing = [&doc](const char* const* fields)
    {
        return !doc[fields[0]].isNull() || !doc[fields[1]].isNull() || !doc[fields[2]].isNull();
    };
    const auto parsePairing = [&doc](const char* const* fields, PairingBytes& bytes)
    {
        return decodePairing(doc[fields[0]].as<const char*>(), doc[fields[1]].as<const char*>(),
                             doc[fields[2]].as<const char*>(), bytes);
    };
    const bool restoreLock = hasPairing(lockFields);
    const bool restoreOpener = hasPairing(openerFields);
    if((restoreLock && !parsePairing(lockFields, lock)) || (restoreOpener && !parsePairing(openerFields, opener)))
    {
        json["error"] = "Pairing data is incomplete or invalid.";
        return json;
    }
    int pin;
    for(const char* key : {preference_cred_bypass_gpio_high, preference_cred_bypass_gpio_low})
    {
        if(!doc[key].isNull() && !parseMfaPin(doc[key].as<String>().c_str(), _availablePins, pin))
        {
            json["error"] = "Configuration contains an unavailable MFA bypass GPIO.";
            return json;
        }
    }

    DebugPreferences debugPreferences;

    const std::vector<char*> keysPrefs = debugPreferences.getPreferencesKeys();
    const std::vector<char*> boolPrefs = debugPreferences.getPreferencesBoolKeys();
    const std::vector<char*> bytePrefs = debugPreferences.getPreferencesByteKeys();
    const std::vector<char*> intPrefs = debugPreferences.getPreferencesIntKeys();
    const std::vector<char*> uintPrefs = debugPreferences.getPreferencesUIntKeys();
    const std::vector<char*> uint64Prefs = debugPreferences.getPreferencesUInt64Keys();

    for(const auto& key : keysPrefs)
    {
        if(doc[key].isNull())
        {
            continue;
        }
        if(strcmp(key, preference_show_secrets) == 0)
        {
            continue;
        }
        if(strcmp(key, preference_latest_version) == 0)
        {
            continue;
        }
        const String value = doc[key].as<String>();
        if(value.isEmpty())
        {
            if(_preferences->isKey(key)) json[key] = _preferences->remove(key) ? "removed" : "error";
            continue;
        }
        size_t written;
        if(std::find(boolPrefs.begin(), boolPrefs.end(), key) != boolPrefs.end())
            written = _preferences->putBool(key, value == "1");
        else if(std::find(intPrefs.begin(), intPrefs.end(), key) != intPrefs.end())
        {
            if(strcmp(key, preference_cred_bypass_gpio_high) == 0 || strcmp(key, preference_cred_bypass_gpio_low) == 0)
                parseMfaPin(value.c_str(), _availablePins, pin);
            else pin = doc[key].as<int>();
            written = _preferences->putInt(key, pin);
        }
        else if(std::find(uintPrefs.begin(), uintPrefs.end(), key) != uintPrefs.end())
            written = _preferences->putUInt(key, doc[key].as<uint32_t>());
        else if(std::find(uint64Prefs.begin(), uint64Prefs.end(), key) != uint64Prefs.end())
            written = _preferences->putULong64(key, doc[key].as<uint64_t>());
        else written = _preferences->putString(key, value);
        json[key] = written ? "changed" : "error";
    }

    for(const auto& key : bytePrefs)
    {
        if(!doc[key].isNull() && doc[key].is<JsonVariant>())
        {
            String value = doc[key].as<String>();
            // exportNukiHubJson writes at most 127 bytes per key (254 hex characters)
            unsigned char tmpchar[127];
            size_t length = value.length() / 2;
            if(length > sizeof(tmpchar) || value.length() % 2 || !decodeHex(value.c_str(), tmpchar, length))
            {
                json[key] = "error";
                continue;
            }
            if(length) json[key] = _preferences->putBytes(key, tmpchar, length) == length ? "changed" : "error";
            else if(_preferences->isKey(key)) json[key] = _preferences->remove(key) ? "removed" : "error";
            memset(tmpchar, 0, sizeof(tmpchar));
        }
    }

    Preferences nukiBlePref;
    nukiBlePref.begin("NukiHub", false);

    const auto storePairing = [&nukiBlePref, &json](const char* const* fields, const PairingBytes& bytes)
    {
        json[fields[0]] = nukiBlePref.putBytes("bleAddress", bytes.address, sizeof(bytes.address)) ==
                          sizeof(bytes.address) ? "changed" : "error";
        json[fields[1]] = nukiBlePref.putBytes("secretKeyK", bytes.key, sizeof(bytes.key)) ==
                          sizeof(bytes.key) ? "changed" : "error";
        json[fields[2]] = nukiBlePref.putBytes("authorizationId", bytes.authorization, sizeof(bytes.authorization)) ==
                          sizeof(bytes.authorization) ? "changed" : "error";
    };
    if(restoreLock) storePairing(lockFields, lock);
    if(!doc["isUltra"].isNull() && doc["isUltra"].as<String>().length())
        json["isUltra"] = nukiBlePref.putBool("isUltra", doc["isUltra"].as<String>() == "1") ? "changed" : "error";
    const auto restorePin = [&](const char* field)
    {
        if(doc[field].isNull()) return;
        const uint16_t pin = doc[field].as<uint16_t>();
        json[field] = nukiBlePref.putBytes("securityPinCode", &pin, sizeof(pin)) == sizeof(pin) ? "changed" : "error";
    };
    restorePin("securityPinCodeLock");
    if(!doc["ultraPinCodeLock"].isNull())
    {
        const uint32_t pin = doc["ultraPinCodeLock"].as<uint32_t>();
        json["ultraPinCodeLock"] = nukiBlePref.putBytes("ultraPinCode", &pin, sizeof(pin)) == sizeof(pin) ? "changed" : "error";
        json[preference_lock_gemini_pin] = _preferences->putInt(preference_lock_gemini_pin, pin) ? "changed" : "error";
    }
    nukiBlePref.end();
    nukiBlePref.begin("NukiHubopener", false);
    if(restoreOpener) storePairing(openerFields, opener);
    restorePin("securityPinCodeOpener");
    nukiBlePref.end();
    for(const char* key : {"mqtt_ssl.ca", "mqtt_ssl.crt", "mqtt_ssl.key", "http_ssl.crt", "http_ssl.key"})
    {
        if(doc[key].isNull()) continue;
        const String path = String("/") + key;
        const String value = doc[key].as<String>();
        if(!SPIFFS.begin(false)) json[key] = "error";
        else if(value.isEmpty())
        {
            if(SPIFFS.exists(path)) json[key] = SPIFFS.remove(path) ? "removed" : "error";
        }
        else
        {
            File file = SPIFFS.open(path, FILE_WRITE);
            json[key] = file && file.print(value) == value.length() ? "changed" : "error";
        }
    }

    return json;
}
