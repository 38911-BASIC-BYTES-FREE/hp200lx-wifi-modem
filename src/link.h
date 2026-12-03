#pragma once
#include <Arduino.h>

// Connection types "dialled" with ATD.
enum class LinkType { TCP, TLS, SSH };

struct Target {
    LinkType type = LinkType::TCP;
    bool     telnet = true;   // Telnet protocol handling (IAC)
    String   host;
    uint16_t port = 23;
    String   user;            // SSH only
};

// Accepts: host[:port] | telnet://host[:port] | raw://host:port |
//             tls://host:port | telnets://host[:port] | ssh://[user@]host[:port]
bool parseTarget(const String& in, Target& t);

class Link {
public:
    virtual ~Link() {}
    // Opens the connection. Returns false on failure (msg = reason).
    virtual bool open(const Target& t, String& msg) = 0;
    // Non-blocking read: >0 bytes, 0 no data, -1 connection closed.
    virtual int  read(uint8_t* buf, size_t max) = 0;
    virtual void write(const uint8_t* buf, size_t len) = 0;
    virtual void close() = 0;
};

Link* createLink(const Target& t);

// Shared CA certificate bundle (embedded in the firmware).
extern const uint8_t crt_bundle_start[] asm("_binary_data_cert_x509_crt_bundle_bin_start");
