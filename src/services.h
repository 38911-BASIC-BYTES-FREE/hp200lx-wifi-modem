#pragma once
#include <Arduino.h>

// Services available to the HP on the ESP32 SLIP address:
//  - TLS gateways (e.g. POP3 110 -> pop.gmail.com:995 over TLS),
//  - HTTP proxy (default :8080) that connects to servers over HTTPS,
//  - DNS forwarder (:53).
namespace Services {
void begin();
void reload();          // after a configuration change
void printStatus(Print& p);
}
