#pragma once
#include "Arduino.h"
extern "C" {
void* memset(void*, int, size_t);
void* memcpy(void*, const void*, size_t);
size_t strlen(const char*);
int strcmp(const char*, const char*);
int strncmp(const char*, const char*, size_t);
char* strncpy(char*, const char*, size_t);
char* strchr(const char*, int);
char* strstr(const char*, const char*);
}
