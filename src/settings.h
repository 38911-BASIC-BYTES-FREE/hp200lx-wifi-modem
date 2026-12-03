#pragma once
#include <Arduino.h>
#include <IPAddress.h>
#include "config.h"

struct Gateway {
    uint16_t lport = 0;     // listening port on the SLIP side (0 = disabled)
    String   host;          // target server
    uint16_t rport = 0;     // target port
    bool     tls = true;    // true = connect to the server over TLS
};

struct Settings {
    String   ssid, pass;
    uint32_t baud = DEFAULT_BAUD;
    bool     flow = false;          // RTS/CTS
    bool     tlsVerify = true;      // certificate verification
    String   term = "vt100";        // terminal type for SSH
    String   pb[MAX_PHONEBOOK];     // "phone number" book
    Gateway  gw[MAX_GATEWAYS];
    uint16_t proxyPort = DEFAULT_PROXY_PORT;  // 0 = disabled
    bool     proxyUpgrade = true;   // HTTP proxy connects to servers over HTTPS
    bool     dnsFwd = true;         // DNS forwarder on the SLIP address
    bool     autoSlip = true;       // SLIP frame in command mode = switch to SLIP automatically
    String   mailUser, mailPass;    // IMAP account (Gmail: app password)
    String   mailHost = "imap.gmail.com";
    uint16_t mailPort = 993;
    String   webPass;               // password for the web file manager (empty = disabled)
    float    batCal = 1.0f;         // battery reading correction (AT*BATCAL)
    uint8_t  pageLines = 22;        // AT*PAGE - lines per page (0 = no pause)
    bool     lineMode = true;       // TLS/raw: Enter sends CR+LF, with local echo (POP3, SMTP, HTTP...)
    IPAddress slipLocal, slipPeer;
    String   sshKey;                // SSH private key (base64, OpenSSH format)
    String   knownHosts;            // lines "host:port SHA256:..."
};

extern Settings cfg;

void settingsLoad();
void settingsSave();
void settingsFactory();             // erases everything (Wi-Fi, keys, known hosts)

namespace KnownHosts {
String get(const String& host, uint16_t port);
void   put(const String& host, uint16_t port, const String& fp);
bool   remove(const String& hostPort);   // "host" or "host:port" or "ALL"
void   list(Print& p);
}
