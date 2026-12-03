// Telnet / raw TCP / TLS connections for AT modem mode.
#include "link.h"
#include "settings.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>

class SshLink;
Link* createSshLink();   // link_ssh.cpp

// ---------------------------------------------------------------- parse
bool parseTarget(const String& in, Target& t) {
    t = Target();
    String s = in; s.trim();
    if (!s.length()) return false;
    String lower = s; lower.toLowerCase();
    int p = lower.indexOf("://");
    if (p > 0) {
        String sch = lower.substring(0, p);
        s = s.substring(p + 3);
        if (sch == "ssh")                    { t.type = LinkType::SSH; t.telnet = false; t.port = 22; }
        else if (sch == "telnet")            { t.type = LinkType::TCP; t.telnet = true;  t.port = 23; }
        else if (sch == "raw" || sch == "tcp"){ t.type = LinkType::TCP; t.telnet = false; t.port = 23; }
        else if (sch == "tls" || sch == "ssl"){ t.type = LinkType::TLS; t.telnet = false; t.port = 443; }
        else if (sch == "telnets")           { t.type = LinkType::TLS; t.telnet = true;  t.port = 992; }
        else return false;
    }
    while (s.endsWith("/")) s.remove(s.length() - 1);
    int at = s.lastIndexOf('@');
    if (at >= 0) { t.user = s.substring(0, at); s = s.substring(at + 1); }
    int colon = s.lastIndexOf(':');
    if (colon > 0) {
        long port = s.substring(colon + 1).toInt();
        if (port <= 0 || port > 65535) return false;
        t.port = (uint16_t)port;
        s = s.substring(0, colon);
    }
    t.host = s;
    return t.host.length() > 0;
}

// ---------------------------------------------------------------- TcpLink
namespace {
enum : uint8_t { IAC = 255, DONT = 254, DO = 253, WONT = 252, WILL = 251, SB = 250, SE = 240,
                 OPT_ECHO = 1, OPT_SGA = 3, OPT_TTYPE = 24, OPT_NAWS = 31 };

class TcpLink : public Link {
public:
    ~TcpLink() override { close(); }

    bool open(const Target& t, String& msg) override {
        telnet = t.telnet;
        WiFiClientSecure* sec = nullptr;
        if (t.type == LinkType::TLS) {
            auto* s = sec = new WiFiClientSecure();
            if (cfg.tlsVerify) s->setCACertBundle(crt_bundle_start);
            else s->setInsecure();
            s->setHandshakeTimeout(30);
            c = s;
        } else {
            c = new WiFiClient();
        }
        if (!c->connect(t.host.c_str(), t.port)) {
            if (sec) {
                char eb[120] = "";
                int e = sec->lastError(eb, sizeof eb);
                msg = "TLS error " + String(e) + ": " + eb;
            } else msg = "connection failed";
            delete c; c = nullptr;
            return false;
        }
        c->setNoDelay(true);
        return true;
    }

    int read(uint8_t* buf, size_t max) override {
        if (!c) return -1;
        size_t n = 0;
        // first send pending Telnet negotiation replies
        if (reply.length()) { c->write((const uint8_t*)reply.c_str(), reply.length()); reply = ""; }
        int avail = c->available();
        if (avail <= 0) return c->connected() ? 0 : -1;
        uint8_t tmp[256];
        int r = c->read(tmp, min((size_t)avail, min(max, sizeof tmp)));
        if (r <= 0) return 0;
        if (!telnet) { memcpy(buf, tmp, r); return r; }
        for (int i = 0; i < r; i++) {
            int b = telnetIn(tmp[i]);
            if (b >= 0) buf[n++] = (uint8_t)b;
        }
        if (reply.length()) { c->write((const uint8_t*)reply.c_str(), reply.length()); reply = ""; }
        return (int)n;
    }

    void write(const uint8_t* buf, size_t len) override {
        if (!c) return;
        if (!telnet) { c->write(buf, len); return; }
        uint8_t out[512]; size_t n = 0;
        for (size_t i = 0; i < len; i++) {
            if (n > sizeof(out) - 3) { c->write(out, n); n = 0; }
            uint8_t b = buf[i];
            if (b == IAC) { out[n++] = IAC; out[n++] = IAC; }
            else if (b == '\r') { out[n++] = '\r'; out[n++] = 0; }   // NVT: CR NUL
            else out[n++] = b;
        }
        if (n) c->write(out, n);
    }

    void close() override {
        if (c) { c->stop(); delete c; c = nullptr; }
    }

private:
    WiFiClient* c = nullptr;
    bool telnet = true;
    uint8_t st = 0, verb = 0;
    String sb, reply;

    void send3(uint8_t v, uint8_t o) { reply += (char)IAC; reply += (char)v; reply += (char)o; }

    // Returns a data byte, or -1 when the byte was part of a Telnet sequence.
    int telnetIn(uint8_t b) {
        switch (st) {
        case 0:
            if (b == IAC) { st = 1; return -1; }
            return b;
        case 1:
            if (b == IAC) { st = 0; return IAC; }
            if (b == WILL || b == WONT || b == DO || b == DONT) { verb = b; st = 2; return -1; }
            if (b == SB) { sb = ""; st = 3; return -1; }
            st = 0; return -1;
        case 2: {
            st = 0;
            if (verb == WILL) send3((b == OPT_ECHO || b == OPT_SGA) ? DO : DONT, b);
            else if (verb == DO) {
                if (b == OPT_SGA || b == OPT_TTYPE) send3(WILL, b);
                else if (b == OPT_NAWS) {
                    send3(WILL, b);
                    const uint8_t naws[] = {IAC, SB, OPT_NAWS, 0, 80, 0, 25, IAC, SE};
                    for (uint8_t x : naws) reply += (char)x;
                } else send3(WONT, b);
            }
            return -1;
        }
        case 3:
            if (b == IAC) { st = 4; return -1; }
            if (sb.length() < 64) sb += (char)b;
            return -1;
        case 4:
            if (b == SE) {
                st = 0;
                if (sb.length() >= 2 && (uint8_t)sb[0] == OPT_TTYPE && sb[1] == 1) {  // SEND
                    reply += (char)IAC; reply += (char)SB; reply += (char)OPT_TTYPE; reply += (char)0;
                    String tt = cfg.term; tt.toUpperCase(); reply += tt;
                    reply += (char)IAC; reply += (char)SE;
                }
            } else { if (sb.length() < 64) sb += (char)b; st = 3; }
            return -1;
        }
        st = 0; return -1;
    }
};
}

Link* createLink(const Target& t) {
    if (t.type == LinkType::SSH) return createSshLink();
    return new TcpLink();
}
