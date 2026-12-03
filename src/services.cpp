#include "services.h"
#include "config.h"
#include "settings.h"
#include "link.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <string>
#include <memory>
#include <errno.h>
#include "lwip/sockets.h"
#include "freertos/semphr.h"

namespace {
enum Kind : uint8_t { K_GATEWAY, K_PROXY };

struct Listener { int fd = -1; Kind kind; int idx; };
Listener listeners[MAX_GATEWAYS + 1];
int nListeners = 0;
int dnsFd = -1, upFd = -1;
volatile bool reloadReq = true;
SemaphoreHandle_t relaySlots = nullptr;
volatile uint32_t stRelays = 0, stRejected = 0, stDns = 0;

struct ConnArg { int fd; Kind kind; int idx; };

// ------------------------------------------------------------ helpers
bool sendAll(int fd, const void* data, size_t n) {
    const uint8_t* d = (const uint8_t*)data;
    while (n) {
        int r = lwip_send(fd, d, n, 0);
        if (r <= 0) return false;
        d += r; n -= r;
    }
    return true;
}
bool sendStr(int fd, const std::string& s) { return sendAll(fd, s.data(), s.size()); }

WiFiClient* openRemote(const String& host, uint16_t port, bool tls) {
    if (tls) {
        auto* s = new WiFiClientSecure();
        if (cfg.tlsVerify) s->setCACertBundle(crt_bundle_start); else s->setInsecure();
        s->setHandshakeTimeout(30);
        if (s->connect(host.c_str(), port)) return s;
        delete s;
        return nullptr;
    }
    auto* c = new WiFiClient();
    if (c->connect(host.c_str(), port)) return c;
    delete c;
    return nullptr;
}

// Rewrites "https://" to "http://" in the stream (so links work in a DOS browser).
struct HttpsRewriter {
    std::string carry;
    void feed(const uint8_t* d, size_t n, std::string& out) {
        std::string s = carry;
        s.append((const char*)d, n);
        carry.clear();
        out.clear();
        size_t pos = 0;
        for (;;) {
            size_t f = s.find("https://", pos);
            if (f == std::string::npos) break;
            out.append(s, pos, f - pos);
            out += "http://";
            pos = f + 8;
        }
        size_t rem = s.size() - pos, keep = 0;
        for (size_t k = std::min(rem, (size_t)7); k > 0; k--) {
            if (s.compare(s.size() - k, k, "https://", 0, k) == 0) { keep = k; break; }
        }
        out.append(s, pos, rem - keep);
        carry = s.substr(s.size() - keep);
    }
};

// Relays data both ways until one side closes the connection.
void relay(int fd, WiFiClient& rc, HttpsRewriter* rw) {
    uint8_t buf[1024];
    std::string out;
    uint32_t idleSince = millis();
    for (;;) {
        bool idle = true;
        int r = lwip_recv(fd, buf, sizeof buf, MSG_DONTWAIT);
        if (r > 0) { rc.write(buf, r); idle = false; }
        else if (r == 0) break;
        else if (errno != EAGAIN && errno != EWOULDBLOCK) break;

        int a = rc.available();
        if (a > 0) {
            int n = rc.read(buf, std::min((size_t)a, sizeof buf));
            if (n > 0) {
                idle = false;
                if (rw) { rw->feed(buf, n, out); if (!sendStr(fd, out)) break; }
                else if (!sendAll(fd, buf, n)) break;
            }
        } else if (!rc.connected()) break;

        if (idle) {
            if (millis() - idleSince > 30UL * 60 * 1000) break;   // 30 min without traffic
            vTaskDelay(pdMS_TO_TICKS(5));
        } else idleSince = millis();
    }
    if (rw && rw->carry.size()) sendStr(fd, rw->carry);
}

void httpError(int fd, int code, const char* reason, const String& msg) {
    std::string body = "<html><body><h2>LXModem: " + std::to_string(code) + " " + reason +
                       "</h2><p>" + msg.c_str() + "</p></body></html>";
    std::string h = "HTTP/1.0 " + std::to_string(code) + " " + reason +
                    "\r\nContent-Type: text/html\r\nContent-Length: " + std::to_string(body.size()) +
                    "\r\nConnection: close\r\n\r\n";
    sendStr(fd, h + body);
}

std::string lower(std::string s) { for (auto& c : s) c = tolower((unsigned char)c); return s; }

// ------------------------------------------------------------ TLS gateway
void gatewayConn(int fd, int idx) {
    Gateway g = cfg.gw[idx];
    std::unique_ptr<WiFiClient> rc(openRemote(g.host, g.rport, g.tls));
    if (!rc) return;
    rc->setNoDelay(true);
    relay(fd, *rc, nullptr);
    rc->stop();
}

// ------------------------------------------------------------ HTTP proxy
void proxyConn(int fd) {
    std::string req;
    uint8_t buf[512];
    uint32_t t0 = millis();
    size_t he;
    while ((he = req.find("\r\n\r\n")) == std::string::npos) {
        if (req.size() > 8192 || millis() - t0 > 20000) return;
        int r = lwip_recv(fd, buf, sizeof buf, MSG_DONTWAIT);
        if (r > 0) req.append((const char*)buf, r);
        else if (r == 0) return;
        else vTaskDelay(pdMS_TO_TICKS(10));
    }
    std::string head = req.substr(0, he), body = req.substr(he + 4);
    size_t le = head.find("\r\n");
    std::string first = head.substr(0, le);
    std::string hdrs = (le == std::string::npos) ? "" : head.substr(le + 2);
    size_t s1 = first.find(' '), s2 = first.rfind(' ');
    if (s1 == std::string::npos || s2 == s1) { httpError(fd, 400, "Bad Request", "Malformed request"); return; }
    std::string method = first.substr(0, s1), uri = first.substr(s1 + 1, s2 - s1 - 1);

    // --- CONNECT host:port (unmodified tunnel)
    if (method == "CONNECT") {
        size_t c = uri.rfind(':');
        String host = uri.substr(0, c).c_str();
        uint16_t port = c == std::string::npos ? 443 : atoi(uri.c_str() + c + 1);
        std::unique_ptr<WiFiClient> rc(openRemote(host, port, false));
        if (!rc) { httpError(fd, 502, "Bad Gateway", "Cannot connect to " + host); return; }
        sendStr(fd, "HTTP/1.0 200 Connection established\r\n\r\n");
        if (body.size()) rc->write((const uint8_t*)body.data(), body.size());
        relay(fd, *rc, nullptr);
        rc->stop();
        return;
    }

    // --- GET/POST http://host[:port]/path
    if (lower(uri.substr(0, 7)) != "http://") { httpError(fd, 400, "Bad Request", "Set this address as the HTTP proxy in your browser"); return; }
    std::string rest = uri.substr(7);
    size_t slash = rest.find('/');
    std::string hostport = rest.substr(0, slash), path = slash == std::string::npos ? "/" : rest.substr(slash);
    size_t c = hostport.rfind(':');
    String host = hostport.substr(0, c).c_str();
    uint16_t port = c == std::string::npos ? 80 : atoi(hostport.c_str() + c + 1);

    std::unique_ptr<WiFiClient> rc;
    bool upgraded = false;
    if (cfg.proxyUpgrade && port == 80) {
        rc.reset(openRemote(host, 443, true));
        upgraded = (bool)rc;
    }
    if (!rc) rc.reset(openRemote(host, port, false));
    if (!rc) { httpError(fd, 502, "Bad Gateway", "Cannot connect to " + host); return; }

    // request headers
    std::string out = method + " " + path + " HTTP/1.0\r\n";
    bool hasHost = false;
    size_t pos = 0;
    while (pos < hdrs.size()) {
        size_t e = hdrs.find("\r\n", pos);
        if (e == std::string::npos) e = hdrs.size();
        std::string line = hdrs.substr(pos, e - pos);
        pos = e + 2;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = lower(line.substr(0, colon));
        if (name == "proxy-connection" || name == "connection" || name == "keep-alive" ||
            name == "accept-encoding" || name == "upgrade" || name == "te" ||
            name == "proxy-authorization" || name == "upgrade-insecure-requests") continue;
        if (name == "host") hasHost = true;
        out += line + "\r\n";
    }
    if (!hasHost) out += "Host: " + std::string(host.c_str()) + "\r\n";
    out += "Accept-Encoding: identity\r\nConnection: close\r\n\r\n";
    rc->write((const uint8_t*)out.data(), out.size());
    if (body.size()) rc->write((const uint8_t*)body.data(), body.size());

    // response headers
    std::string resp;
    t0 = millis();
    while ((he = resp.find("\r\n\r\n")) == std::string::npos) {
        if (resp.size() > 16384 || millis() - t0 > 30000) break;
        int a = rc->available();
        if (a > 0) {
            int n = rc->read(buf, std::min((size_t)a, sizeof buf));
            if (n > 0) resp.append((const char*)buf, n);
        } else if (!rc->connected()) break;
        else vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (he == std::string::npos) {           // odd response - pass it through as is
        sendStr(fd, resp);
        relay(fd, *rc, nullptr);
        rc->stop();
        return;
    }
    std::string rhead = resp.substr(0, he), rbody = resp.substr(he + 4);
    bool html = lower(rhead).find("content-type: text/html") != std::string::npos;
    bool rewrite = upgraded && html;
    std::string newHead;
    pos = 0;
    bool firstLine = true;
    while (pos < rhead.size()) {
        size_t e = rhead.find("\r\n", pos);
        if (e == std::string::npos) e = rhead.size();
        std::string line = rhead.substr(pos, e - pos);
        pos = e + 2;
        if (firstLine) { newHead += line + "\r\n"; firstLine = false; continue; }
        std::string ln = lower(line);
        if (ln.rfind("connection:", 0) == 0 || ln.rfind("strict-transport-security:", 0) == 0 ||
            ln.rfind("alt-svc:", 0) == 0 || ln.rfind("keep-alive:", 0) == 0) continue;
        if (rewrite && ln.rfind("content-length:", 0) == 0) continue;
        if (cfg.proxyUpgrade && ln.rfind("location:", 0) == 0) {
            size_t h = ln.find("https://");
            if (h != std::string::npos) line = line.substr(0, h) + "http://" + line.substr(h + 8);
        }
        newHead += line + "\r\n";
    }
    newHead += "Connection: close\r\n\r\n";
    if (!sendStr(fd, newHead)) { rc->stop(); return; }

    HttpsRewriter rw;
    if (rbody.size()) {
        if (rewrite) { std::string o; rw.feed((const uint8_t*)rbody.data(), rbody.size(), o); sendStr(fd, o); }
        else sendStr(fd, rbody);
    }
    relay(fd, *rc, rewrite ? &rw : nullptr);
    rc->stop();
}

// ------------------------------------------------------------ tasks
void connTask(void* p) {
    ConnArg a = *(ConnArg*)p;
    delete (ConnArg*)p;
    stRelays++;
    if (a.kind == K_GATEWAY) gatewayConn(a.fd, a.idx);
    else proxyConn(a.fd);
    lwip_shutdown(a.fd, SHUT_RDWR);
    lwip_close(a.fd);
    xSemaphoreGive(relaySlots);
    vTaskDelete(nullptr);
}

int openTcpListener(uint16_t port) {
    int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa = {};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = (uint32_t)cfg.slipLocal;
    if (lwip_bind(fd, (struct sockaddr*)&sa, sizeof sa) < 0 || lwip_listen(fd, 4) < 0) { lwip_close(fd); return -1; }
    return fd;
}

int openUdp(uint32_t addr, uint16_t port) {
    int fd = lwip_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in sa = {};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = addr;
    if (lwip_bind(fd, (struct sockaddr*)&sa, sizeof sa) < 0) { lwip_close(fd); return -1; }
    return fd;
}

void closeAll() {
    for (int i = 0; i < nListeners; i++) if (listeners[i].fd >= 0) lwip_close(listeners[i].fd);
    nListeners = 0;
    if (dnsFd >= 0) { lwip_close(dnsFd); dnsFd = -1; }
    if (upFd >= 0) { lwip_close(upFd); upFd = -1; }
}

void openAll() {
    for (int i = 0; i < MAX_GATEWAYS; i++) {
        if (!cfg.gw[i].lport || !cfg.gw[i].host.length()) continue;
        int fd = openTcpListener(cfg.gw[i].lport);
        if (fd >= 0) listeners[nListeners++] = {fd, K_GATEWAY, i};
    }
    if (cfg.proxyPort) {
        int fd = openTcpListener(cfg.proxyPort);
        if (fd >= 0) listeners[nListeners++] = {fd, K_PROXY, 0};
    }
    if (cfg.dnsFwd) {
        dnsFd = openUdp((uint32_t)cfg.slipLocal, 53);
        upFd = openUdp(0, 0);
    }
}

// ---- DNS forwarder
struct DnsPending { bool used; uint16_t origId, newId; struct sockaddr_in client; uint32_t t; };
DnsPending pend[16];
uint16_t dnsNextId = 1;

void dnsFromHost() {
    uint8_t b[512];
    struct sockaddr_in from; socklen_t fl = sizeof from;
    int n = lwip_recvfrom(dnsFd, b, sizeof b, 0, (struct sockaddr*)&from, &fl);
    if (n < 12 || upFd < 0) return;
    IPAddress up = WiFi.dnsIP(0);
    if ((uint32_t)up == 0) up = IPAddress(1, 1, 1, 1);
    DnsPending* slot = &pend[0];
    for (auto& p : pend) { if (!p.used) { slot = &p; break; } if (p.t < slot->t) slot = &p; }
    slot->used = true;
    slot->origId = (b[0] << 8) | b[1];
    slot->newId = dnsNextId++;
    slot->client = from;
    slot->t = millis();
    b[0] = slot->newId >> 8; b[1] = slot->newId & 0xFF;
    struct sockaddr_in to = {};
    to.sin_family = AF_INET; to.sin_port = htons(53); to.sin_addr.s_addr = (uint32_t)up;
    lwip_sendto(upFd, b, n, 0, (struct sockaddr*)&to, sizeof to);
    stDns++;
}

void dnsFromUpstream() {
    uint8_t b[1500];
    struct sockaddr_in from; socklen_t fl = sizeof from;
    int n = lwip_recvfrom(upFd, b, sizeof b, 0, (struct sockaddr*)&from, &fl);
    if (n < 12) return;
    uint16_t id = (b[0] << 8) | b[1];
    for (auto& p : pend) {
        if (p.used && p.newId == id) {
            b[0] = p.origId >> 8; b[1] = p.origId & 0xFF;
            lwip_sendto(dnsFd, b, n, 0, (struct sockaddr*)&p.client, sizeof p.client);
            p.used = false;
            return;
        }
    }
}

void servicesTask(void*) {
    for (;;) {
        if (reloadReq) { reloadReq = false; closeAll(); openAll(); }
        fd_set rf;
        FD_ZERO(&rf);
        int maxfd = -1;
        for (int i = 0; i < nListeners; i++) { FD_SET(listeners[i].fd, &rf); maxfd = std::max(maxfd, listeners[i].fd); }
        if (dnsFd >= 0) { FD_SET(dnsFd, &rf); maxfd = std::max(maxfd, dnsFd); }
        if (upFd >= 0) { FD_SET(upFd, &rf); maxfd = std::max(maxfd, upFd); }
        if (maxfd < 0) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        struct timeval tv = {1, 0};
        int r = lwip_select(maxfd + 1, &rf, nullptr, nullptr, &tv);
        if (r <= 0) continue;
        for (int i = 0; i < nListeners; i++) {
            if (!FD_ISSET(listeners[i].fd, &rf)) continue;
            int c = lwip_accept(listeners[i].fd, nullptr, nullptr);
            if (c < 0) continue;
            if (xSemaphoreTake(relaySlots, 0) != pdTRUE) { stRejected++; lwip_close(c); continue; }
            auto* arg = new ConnArg{c, listeners[i].kind, listeners[i].idx};
            uint32_t stack = listeners[i].kind == K_PROXY ? 12288 : 10240;
            if (xTaskCreatePinnedToCore(connTask, "relay", stack, arg, 4, nullptr, 1) != pdPASS) {
                delete arg; lwip_close(c); xSemaphoreGive(relaySlots); stRejected++;
            }
        }
        if (dnsFd >= 0 && FD_ISSET(dnsFd, &rf)) dnsFromHost();
        if (upFd >= 0 && FD_ISSET(upFd, &rf)) dnsFromUpstream();
    }
}
}

namespace Services {
void begin() {
    relaySlots = xSemaphoreCreateCounting(MAX_RELAYS, MAX_RELAYS);
    xTaskCreatePinnedToCore(servicesTask, "services", 6144, nullptr, 3, nullptr, 1);
}

void reload() { reloadReq = true; }

void printStatus(Print& p) {
    for (int i = 0; i < MAX_GATEWAYS; i++) {
        const Gateway& g = cfg.gw[i];
        if (!g.lport) continue;
        String host = g.host.length() > 40 ? g.host.substring(0, 40) : g.host;
        p.printf("Gateway %d: :%u -> %s:%u%s\r\n", i, g.lport, host.c_str(), g.rport, g.tls ? " TLS" : "");
    }
    String ip = cfg.slipLocal.toString();
    p.printf("Services on %s:", ip.c_str());
    if (cfg.proxyPort) p.printf(" proxy :%u%s", cfg.proxyPort, cfg.proxyUpgrade ? " (HTTPS)" : "");
    if (cfg.dnsFwd) p.print(" DNS :53");
    p.print("\r\n");
    p.printf("Sockets %d, connections %lu, rejected %lu, DNS queries %lu\r\n",
             nListeners, (unsigned long)stRelays, (unsigned long)stRejected, (unsigned long)stDns);
}
}
