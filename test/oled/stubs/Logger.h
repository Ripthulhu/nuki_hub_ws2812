#pragma once
struct HostLogger {
    template<class... T> void print(T...) {}
    template<class... T> void println(T...) {}
};
extern HostLogger* Log;
