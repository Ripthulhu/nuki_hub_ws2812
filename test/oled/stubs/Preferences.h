#pragma once
extern "C" int hostPreference(const char*, int);
struct Preferences {
    bool getBool(const char* key, bool fallback) { return hostPreference(key, fallback); }
    int getInt(const char* key, int fallback) { return hostPreference(key, fallback); }
    unsigned getUInt(const char* key, unsigned fallback) { return hostPreference(key, fallback); }
};
