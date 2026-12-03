#pragma once
#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// Status display on a 2.13" e-Paper HAT (B) (black/red, 212x104).
// A refresh takes about 15 s, so it runs in its own task and only when the state changes,
// no more often than EPD_MIN_INTERVAL_S.
namespace Display {
void begin();
void requestRefresh();                                   // AT*EPD - at the next opportunity, without waiting for a change
void drawMessageNow(const char* title, const char* msg); // blocking (e.g. before going to sleep)
void printStatus(Print& p);
SemaphoreHandle_t spiMutex();                            // bus shared with the SD card
}
