#pragma once
#include <Arduino.h>

// microSD slot diagnostics: checks whether the card answers in SPI mode (CS=PIN_SD_CS)
// and, if not, in SDMMC 1-bit mode.
namespace SdCard {
void test(Print& p);
}
