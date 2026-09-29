#pragma once
#include "Arduino.h"
extern int64_t hostNow;
inline int64_t espMillis() { return hostNow; }
