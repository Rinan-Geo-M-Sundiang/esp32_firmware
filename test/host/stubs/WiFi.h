#pragma once
#include <Arduino.h>
#define WL_CONNECTED 3
struct WiFiStub { int state = WL_CONNECTED; int status() { return state; } void begin(const char*, const char*) {} };
extern WiFiStub WiFi;
