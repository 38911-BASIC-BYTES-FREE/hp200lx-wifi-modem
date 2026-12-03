#pragma once
#include <Arduino.h>
#include <FS.h>

// XMODEM (128 B blocks, CRC-16 or checksum; receiving also accepts 1 KB blocks).
// Compatible with Datacomm and most DOS terminals.
namespace Xmodem {
bool send(Stream& io, File& f, String& msg);       // card -> HP
bool receive(Stream& io, File& f, String& msg);    // HP -> card
}
