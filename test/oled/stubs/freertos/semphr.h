#pragma once
using SemaphoreHandle_t = void*;
inline void* xSemaphoreCreateRecursiveMutex() { return reinterpret_cast<void*>(1); }
inline int xSemaphoreTakeRecursive(void*, unsigned) { return 1; }
inline void xSemaphoreGiveRecursive(void*) {}
inline void vSemaphoreDelete(void*) {}
