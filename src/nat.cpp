#include "nat.h"
#include "config.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

namespace {
enum : uint8_t { P_ICMP = 1, P_TCP = 6, P_UDP = 17 };

struct Entry {
    bool     used;
    uint8_t  proto;
    uint32_t lanIp, remIp;          // network byte order (as in the packet)
    uint16_t lanPort, remPort, wanPort;
    uint32_t expires;               // seconds since boot
};

Entry tbl[NAT_TABLE_SIZE];
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
uint16_t nextPort = NAT_PORT_MIN;

inline uint32_t nowS() { return (uint32_t)(esp_timer_get_time() / 1000000ULL); }
inline uint16_t rd16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
inline void wr16(uint8_t* p, uint16_t v) { p[0] = v >> 8; p[1] = v & 0xFF; }

// Incremental checksum update (RFC 1624).
void adj16(uint8_t* cs, uint16_t o, uint16_t n) {
    uint32_t s = (uint16_t)~rd16(cs);
    s += (uint16_t)~o;
    s += n;
    s = (s & 0xFFFF) + (s >> 16);
    s = (s & 0xFFFF) + (s >> 16);
    wr16(cs, (uint16_t)~s);
}
void adj32(uint8_t* cs, const uint8_t* o, const uint8_t* n) {
    adj16(cs, rd16(o), rd16(n));
    adj16(cs, rd16(o + 2), rd16(n + 2));
}

uint32_t lifetime(uint8_t proto, uint8_t tcpFlags) {
    if (proto == P_TCP) {
        if (tcpFlags & 0x04) return 10;     // RST
        if (tcpFlags & 0x01) return 120;    // FIN
        return 3600;
    }
    if (proto == P_UDP) return 120;
    return 30;
}

// Header parsing. Returns false for unsupported packets.
struct Parsed {
    uint8_t  proto, ihl, tcpFlags;
    uint8_t* l4;
    uint8_t* csum;
    uint16_t sport, dport;   // for ICMP: identifier in sport and dport
};

bool parse(uint8_t* ip, size_t len, Parsed& p, bool outbound) {
    if (len < 20 || (ip[0] >> 4) != 4) return false;
    p.ihl = (ip[0] & 0x0F) * 4;
    if (p.ihl < 20 || p.ihl + 8 > len) return false;
    if (rd16(ip + 6) & 0x1FFF) return false;      // non-first fragments are not supported
    p.proto = ip[9];
    p.l4 = ip + p.ihl;
    p.tcpFlags = 0;
    size_t l4len = len - p.ihl;
    switch (p.proto) {
    case P_TCP:
        if (l4len < 20) return false;
        p.sport = rd16(p.l4); p.dport = rd16(p.l4 + 2);
        p.csum = p.l4 + 16; p.tcpFlags = p.l4[13];
        return true;
    case P_UDP:
        p.sport = rd16(p.l4); p.dport = rd16(p.l4 + 2);
        p.csum = p.l4 + 6;
        return true;
    case P_ICMP:
        if (p.l4[0] != (outbound ? 8 : 0)) return false;   // echo request / reply
        p.sport = p.dport = rd16(p.l4 + 4);
        p.csum = p.l4 + 2;
        return true;
    }
    return false;
}

bool portInUse(uint8_t proto, uint16_t port, uint32_t now) {
    for (auto& e : tbl)
        if (e.used && e.proto == proto && e.wanPort == port && e.expires > now) return true;
    return false;
}
}

namespace Nat {

bool outbound(uint8_t* ip, size_t len, uint32_t wanIp) {
    Parsed p;
    if (!parse(ip, len, p, true)) return false;
    uint32_t lanIp, remIp;
    memcpy(&lanIp, ip + 12, 4);
    memcpy(&remIp, ip + 16, 4);
    uint16_t lanPort = p.sport;
    uint16_t remPort = (p.proto == P_ICMP) ? 0 : p.dport;
    uint32_t now = nowS();
    uint16_t wanPort = 0;

    portENTER_CRITICAL(&mux);
    Entry* hit = nullptr;
    for (auto& e : tbl) {
        if (e.used && e.proto == p.proto && e.lanIp == lanIp && e.lanPort == lanPort &&
            e.remIp == remIp && e.remPort == remPort && e.expires > now) { hit = &e; break; }
    }
    if (!hit) {
        // new entry: free/expired slot or the oldest one
        Entry* victim = nullptr;
        for (auto& e : tbl) {
            if (!e.used || e.expires <= now) { victim = &e; break; }
            if (!victim || e.expires < victim->expires) victim = &e;
        }
        victim->used = false;
        uint16_t port = 0;
        for (int i = 0; i <= NAT_PORT_MAX - NAT_PORT_MIN; i++) {
            uint16_t c = nextPort++;
            if (nextPort > NAT_PORT_MAX) nextPort = NAT_PORT_MIN;
            if (!portInUse(p.proto, c, now)) { port = c; break; }
        }
        if (port) {
            *victim = Entry{true, p.proto, lanIp, remIp, lanPort, remPort, port, 0};
            hit = victim;
        }
    }
    if (hit) {
        hit->expires = now + lifetime(p.proto, p.tcpFlags);
        wanPort = hit->wanPort;
    }
    portEXIT_CRITICAL(&mux);
    if (!wanPort) return false;

    uint8_t newIp[4];
    memcpy(newIp, &wanIp, 4);
    if (p.proto == P_ICMP) {
        adj16(p.csum, lanPort, wanPort);
        wr16(p.l4 + 4, wanPort);
    } else {
        bool udpNoSum = (p.proto == P_UDP && rd16(p.csum) == 0);
        if (!udpNoSum) {
            adj32(p.csum, ip + 12, newIp);
            adj16(p.csum, lanPort, wanPort);
            if (p.proto == P_UDP && rd16(p.csum) == 0) wr16(p.csum, 0xFFFF);
        }
        wr16(p.l4, wanPort);
    }
    adj32(ip + 10, ip + 12, newIp);
    memcpy(ip + 12, newIp, 4);
    return true;
}

bool inboundCandidate(const uint8_t* ip, size_t avail) {
    if (avail < 28 || (ip[0] >> 4) != 4) return false;
    size_t ihl = (ip[0] & 0x0F) * 4;
    if (ihl < 20 || ihl + 8 > avail) return false;
    const uint8_t* l4 = ip + ihl;
    uint16_t port;
    switch (ip[9]) {
    case P_TCP: case P_UDP: port = rd16(l4 + 2); break;
    case P_ICMP: if (l4[0] != 0) return false; port = rd16(l4 + 4); break;
    default: return false;
    }
    return port >= NAT_PORT_MIN && port <= NAT_PORT_MAX;
}

bool inbound(uint8_t* ip, size_t len) {
    Parsed p;
    if (!parse(ip, len, p, false)) return false;
    uint32_t remIp;
    memcpy(&remIp, ip + 12, 4);
    uint16_t wanPort = p.dport;
    uint16_t remPort = (p.proto == P_ICMP) ? 0 : p.sport;
    uint32_t now = nowS();
    uint32_t lanIp = 0; uint16_t lanPort = 0; bool found = false;

    portENTER_CRITICAL(&mux);
    for (auto& e : tbl) {
        if (e.used && e.proto == p.proto && e.wanPort == wanPort && e.remIp == remIp &&
            e.remPort == remPort && e.expires > now) {
            lanIp = e.lanIp; lanPort = e.lanPort; found = true;
            e.expires = now + lifetime(p.proto, p.tcpFlags);
            break;
        }
    }
    portEXIT_CRITICAL(&mux);
    if (!found) return false;

    uint8_t newIp[4];
    memcpy(newIp, &lanIp, 4);
    if (p.proto == P_ICMP) {
        adj16(p.csum, wanPort, lanPort);
        wr16(p.l4 + 4, lanPort);
    } else {
        bool udpNoSum = (p.proto == P_UDP && rd16(p.csum) == 0);
        if (!udpNoSum) {
            adj32(p.csum, ip + 16, newIp);
            adj16(p.csum, wanPort, lanPort);
            if (p.proto == P_UDP && rd16(p.csum) == 0) wr16(p.csum, 0xFFFF);
        }
        wr16(p.l4 + 2, lanPort);
    }
    adj32(ip + 10, ip + 16, newIp);
    memcpy(ip + 16, newIp, 4);
    return true;
}

int count() {
    uint32_t now = nowS(); int n = 0;
    portENTER_CRITICAL(&mux);
    for (auto& e : tbl) if (e.used && e.expires > now) n++;
    portEXIT_CRITICAL(&mux);
    return n;
}

void print(Print& out) {
    Entry copy[NAT_TABLE_SIZE];
    portENTER_CRITICAL(&mux);
    memcpy(copy, tbl, sizeof tbl);
    portEXIT_CRITICAL(&mux);
    uint32_t now = nowS(); int n = 0;
    for (auto& e : copy) {
        if (!e.used || e.expires <= now) continue;
        const uint8_t* r = (const uint8_t*)&e.remIp;
        char line[96];
        snprintf(line, sizeof line, "%s :%u -> :%u -> %u.%u.%u.%u:%u (%lus)\r\n",
                 e.proto == P_TCP ? "TCP " : e.proto == P_UDP ? "UDP " : "ICMP",
                 e.lanPort, e.wanPort, r[0], r[1], r[2], r[3], e.remPort,
                 (unsigned long)(e.expires - now));
        out.print(line);
        n++;
    }
    if (!n) out.print("(no connections)\r\n");
}
}
