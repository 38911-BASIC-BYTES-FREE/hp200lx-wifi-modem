#pragma once
#include <Arduino.h>

// Simple NAT (NAPT) for one host behind the SLIP link: TCP, UDP and ICMP echo.
// Packets are raw IPv4 datagrams (no Ethernet header).
namespace Nat {
// Packet from the HP to the internet: replaces source address/port with the ESP32 address (wanIp, network order).
bool outbound(uint8_t* ip, size_t len, uint32_t wanIp);
// Quick check whether a packet arriving from Wi-Fi belongs to NAT (IP header + 8 bytes is enough).
bool inboundCandidate(const uint8_t* ip, size_t avail);
// Packet from the internet to the HP: restores destination address/port. false = no entry (drop).
bool inbound(uint8_t* ip, size_t len);
int  count();
void print(Print& p);
}
