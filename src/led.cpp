#include "led.h"
#include "config.h"
#include "status.h"
#include "battery.h"
#include <WiFi.h>

namespace {
bool state = false;
void set(bool on) {
    if (on == state) return;
    state = on;
    digitalWrite(PIN_LED, on ? LED_ON_LEVEL : !LED_ON_LEVEL);
}
}

namespace Led {
void begin() {
    if (PIN_LED < 0) return;
    pinMode(PIN_LED, OUTPUT);
    state = true;
    set(false);
}

void loop() {
    if (PIN_LED < 0) return;
    uint32_t now = millis();
    Status::Mode m = Status::mode();

    if (m != Status::IDLE) {                         // connection or SLIP
        set(now - Status::lastActivity() > 40);       // blink on data
        return;
    }
    if (Battery::low()) {                             // double flash
        uint32_t t = now % 2000;
        set(t < 80 || (t >= 200 && t < 280));
        return;
    }
    if (!WiFi.isConnected()) { set(now % 1000 < 200); return; }
    set(now % 3000 < 60);                              // ready
}
}
