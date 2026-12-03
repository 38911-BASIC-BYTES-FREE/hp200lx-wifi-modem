#pragma once
#include <Arduino.h>
#include <FS.h>

// microSD card (SPI, CS = PIN_SD_CS, bus shared with the e-Paper display).
namespace Storage {
bool   begin();                       // mount at boot
bool   ensure();                      // remounts if the card was missing
bool   mounted();
String norm(const String& path);      // "/..." without "..", "" = invalid path
void   list(Print& p, const String& dir);
void   info(Print& p);
fs::FS& fs();
}
