#pragma once
#include <Arduino.h>

// SD card file manager in a web browser: http://<ESP32 IP>/ (user "lx", password AT*WEBPASS).
// Without a password the server is disabled.
namespace WebFiles {
void begin();
void printStatus(Print& p);
}
