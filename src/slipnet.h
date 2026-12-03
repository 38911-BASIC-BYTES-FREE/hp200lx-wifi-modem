#pragma once
#include <Arduino.h>

// SLIP network interface: packets from the HP go either to services on the ESP32
// (local SLIP address) or through NAT to the internet over Wi-Fi.
namespace SlipNet {
bool   begin();                         // creates the lwIP interface (once, at boot)
void   poll();                          // call from the main loop: keeps the Wi-Fi traffic hook installed
void   start();                         // the HP switched to SLIP mode
void   stop();
bool   active();
void   fromHost(const uint8_t* pkt, size_t len);   // packet received from the HP
size_t nextToHost(uint8_t* buf, size_t max);       // packet to send to the HP (0 = none)
void   printStatus(Print& p);
}
