#pragma once
#include <Arduino.h>

// E-mail over IMAP (default imap.gmail.com:993, TLS). The ESP32 fetches and decodes messages,
// the HP gets plain ASCII text. Gmail requires an app password.
namespace Mail {
void list(Print& out, int count);          // AT*MAIL[=n] - latest messages
void read(Print& out, int index);          // AT*READ=n - message body (saved to the card as /MAIL/<uid>.TXT)
void setDebug(Print* p);                   // AT*MAILDEBUG=1 - show the IMAP conversation
bool debug();
}
