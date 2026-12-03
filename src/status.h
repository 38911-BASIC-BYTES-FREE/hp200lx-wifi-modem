#pragma once
#include <Arduino.h>

// Shared device state - read by the e-Paper display and the LED.
namespace Status {
enum Mode : uint8_t { IDLE, TELNET, RAW, TLS, SSH, SLIP };

void     setMode(Mode m);
Mode     mode();
const char* modeName(Mode m);
void     activity();             // data transferred (LED blink)
uint32_t lastActivity();         // millis()
}
