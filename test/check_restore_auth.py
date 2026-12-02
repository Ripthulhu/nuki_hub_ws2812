"""Exercise the firmware's approval, pairing export and import-result logic on the host."""
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
src = (root / "src/ImportExport.cpp").read_text()


def block(signature, src=src):
    start = src.index(signature)
    i = src.index("{", start) + 1
    depth = 1
    while depth:
        depth += (src[i] == "{") - (src[i] == "}")
        i += 1
    return src[start:i]


code = r'''
#include <ArduinoJson.h>
#include "util/HexDecode.h"
#include <cassert>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <sys/time.h>
#include <vector>
using String = std::string;
#define isEmpty empty
int64_t clockUs = 0;
int64_t esp_timer_get_time() { return clockUs; }
int64_t espMillis() { return clockUs / 1000; }
const char *preference_mfa_reconfigure="", *preference_cred_duo_enabled="",
    *preference_cred_session_lifetime_duo_remember="", *preference_cred_session_lifetime_duo="";
struct Logger { void println(const char*) {} } logger, *Log=&logger;
struct Preferences {
    static inline String missing;
    bool begin(const char*,bool) { return true; }
    size_t getBytes(const char* key, void* dest, size_t size) {
        if(missing == key) return 0;
        memset(dest, 1, size); return size;
    }
    bool getBool(const char*,bool value) { return value; }
    int getInt(const char*,int value) { return value; }
    void putBool(const char*,bool) {}
};
struct DuoAuthLib {
    static inline unsigned polls=0;
    void begin(const char*,const char*,const char*,tm*) {}
    void setPushType(char*) {}
    bool pushAuth(char*,bool) { return true; }
    String getAuthTxId() { return "tx"; }
    void authStatus(String) { ++polls; }
    bool pushWaiting() { return false; }
    bool authSuccessful() { return true; }
};
struct TOTP {
    static inline bool failed=false;
    static String* currentOTP(time_t,const String&,int,int,int) {
        return failed ? nullptr : new String("012345");
    }
};
struct ImportExport {
    Preferences prefs,*_preferences=&prefs;
    std::mutex _duoMutex;
    String _duoHost,_duoIkey,_duoSkey,_duoUser,_duoTransactionId,_duoOwner,_duoAction,_duoCheckId,_totpKey;
    bool _duoActiveRequest=false,_duoApproved=false,_duoRemember=false,_duoEnabled=true,_totpEnabled=true;
    int _duoType=-1,_invalidCount=0;
    int64_t _duoRequestTS=0,_lastCodeCheck=0;
    tm timeinfo{};
    JsonDocument _duoSessions;
    void saveSessions() {}
    bool startDuoAuth(char*,int,const String&,const String&,const String&,bool);
    int checkDuoAuth(const String&,const String&,int);
    int checkDuoApprove();
    bool consumeApproval(const String&,const String&,const String&);
    bool checkTOTP(String*);
    static bool importSucceeded(const JsonDocument&,bool&);
};
'''
for signature in ("bool ImportExport::startDuoAuth", "int ImportExport::checkDuoAuth",
                  "int ImportExport::checkDuoApprove", "bool ImportExport::consumeApproval",
                  "bool ImportExport::checkTOTP", "bool ImportExport::importSucceeded"):
    code += block(signature) + "\n"
code += 'void capture(JsonDocument& json, bool opener) {\n' + block("const auto exportPairing =") + '; exportPairing(opener); }\n'
# Capture the bytes handed to SHA-256, independent of the platform crypto backend.
code += r'''
struct Param {
    String key,val; bool post;
    bool isPost() const { return post; }
    const String& name() const { return key; }
    const String& value() const { return val; }
};
struct PsychicRequest {
    String method,url;
    std::vector<Param*> fields;
    const String& methodStr() const { return method; }
    const String& uri() const { return url; }
    auto& parameters() { return fields; }
};
using mbedtls_sha256_context = String;
String hashed;
void mbedtls_sha256_init(String*) {}
int mbedtls_sha256_starts(String* ctx,int) { ctx->clear(); return 0; }
int mbedtls_sha256_update(String* ctx,const uint8_t* v,size_t n) { ctx->append((const char*)v,n); return 0; }
int mbedtls_sha256_finish(String* ctx,uint8_t* v) { hashed=*ctx; memset(v,0,32); return 0; }
void mbedtls_sha256_free(String*) {}
'''
code += block("static String approvalAction(", (root/"src/WebCfgServerAuth.cpp").read_text())
code += r'''
int main() {
    Param field{"page","savecfg",true}, option{"pin","2",true};
    PsychicRequest request{"POST","/post",{&field,&option}};
    auto signedFields = [&]{assert(approvalAction(&request).size()==64); return hashed;};
    const String original=signedFields();
    option.val="3"; assert(signedFields()!=original);
    option.val="2"; assert(signedFields()==original);
    request.url="/post?pairing=1"; assert(signedFields()!=original);
    request.url="/post"; request.method="GET"; assert(signedFields()!=original);

    ImportExport hub;
    char prompt[]="approve";
    const String exportAction(64,'a'), importAction(64,'b');
    assert(hub.startDuoAuth(prompt,1,"nonce1","session-a",exportAction,false));
    assert(!hub.startDuoAuth(prompt,2,"nonce2","session-b",importAction,false));
    assert(!hub.checkDuoApprove());
    assert(!hub.checkDuoAuth("nonce1","session-b",1));
    assert(!hub.checkDuoAuth("other","session-a",1));
    assert(!hub.checkDuoAuth("nonce1","session-a",0));
    assert(!DuoAuthLib::polls);
    assert(hub.checkDuoAuth("nonce1","session-a",1)==1);
    assert(!hub.consumeApproval("nonce1","session-a",importAction));
    assert(!hub.consumeApproval("nonce1","session-b",exportAction));
    assert(hub.consumeApproval("nonce1","session-a",exportAction));
    assert(!hub.consumeApproval("nonce1","session-a",exportAction));
    assert(hub.startDuoAuth(prompt,1,"nonce2","browser",exportAction,false));
    assert(hub.checkDuoAuth("nonce2","browser",1)==1);
    clockUs += 31000000;
    assert(!hub.consumeApproval("nonce2","browser",exportAction));

    for(String wrong : {"12345", "012345x", "01234x"}) {
        assert(!hub.checkTOTP(&wrong)); clockUs += 1000000000;
    }
    String good="012345";
    assert(hub.checkTOTP(&good));
    TOTP::failed=true;
    assert(!hub.checkTOTP(&good));
    TOTP::failed=false;
    String wrong="999999";
    for(int i=0;i<100;++i) {
        hub._invalidCount=0; clockUs+=10000000;
        assert(!hub.checkTOTP(&wrong));
    }

    for(const char* name : {"bleAddress", "secretKeyK", "authorizationId"}) {
        JsonDocument backup;
        Preferences::missing=name;
        capture(backup,false);
        assert(backup["pairingWarnings"]["Lock"].is<const char*>());
        assert(backup["bleAddressLock"].isNull() && backup["securityPinCodeLock"].isNull());
        Preferences::missing="";
        capture(backup,true);
        assert(backup["bleAddressOpener"].as<String>()=="010101010101");
        assert(backup["secretKeyKOpener"].as<String>().size()==64);
    }
    bool changed;
    JsonDocument result;
    assert(ImportExport::importSucceeded(result,changed) && !changed);
    result["error"]="Invalid pairing";
    assert(!ImportExport::importSucceeded(result,changed) && !changed);
    result.clear(); result["pin"]="changed"; result["blob"]="error";
    assert(!ImportExport::importSucceeded(result,changed) && changed);
    result.remove("blob");
    assert(ImportExport::importSucceeded(result,changed) && changed);
}
'''
with tempfile.TemporaryDirectory() as folder:
    cpp, exe = Path(folder)/"check.cpp", Path(folder)/"check"
    cpp.write_text(code)
    subprocess.run(["g++", "-std=c++17", "-fsanitize=address", "-I", str(root/"src"),
                    "-I", str(root/"lib/ArduinoJson/src"), str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS: isolated one-shot approvals, TOTP ownership/format, pairing backup and restore results")
