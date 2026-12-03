#include "slipnet.h"
#include "config.h"
#include "settings.h"
#include "nat.h"
#include <WiFi.h>
#include "esp_netif.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
#include "freertos/message_buffer.h"
#include "freertos/semphr.h"

extern "C" void* esp_netif_get_netif_impl(esp_netif_t* esp_netif);

namespace {
struct netif slipIf;
bool slipIfAdded = false;
struct netif* staIf = nullptr;
netif_input_fn staOrigInput = nullptr;

MessageBufferHandle_t toHost = nullptr;
SemaphoreHandle_t toHostMtx = nullptr;
volatile bool isActive = false;
uint32_t subnetNet = 0, subnetMask = 0;

volatile uint32_t stFromHost = 0, stToHost = 0, stLocal = 0, stNatOut = 0, stNatIn = 0, stDrop = 0;

void queueToHost(const uint8_t* d, size_t n) {
    if (!isActive || !toHost || n > SLIP_PKT_MAX) { stDrop++; return; }
    if (xSemaphoreTake(toHostMtx, pdMS_TO_TICKS(5)) != pdTRUE) { stDrop++; return; }
    size_t r = xMessageBufferSend(toHost, d, n, 0);
    xSemaphoreGive(toHostMtx);
    if (r == 0) stDrop++; else stToHost++;
}

// lwIP -> HP (called in the tcpip thread)
err_t slipOutput(struct netif* n, struct pbuf* p, const ip4_addr_t* addr) {
    (void)n; (void)addr;
    static uint8_t buf[SLIP_PKT_MAX];
    if (p->tot_len > sizeof buf) { stDrop++; return ERR_OK; }
    pbuf_copy_partial(p, buf, p->tot_len, 0);
    queueToHost(buf, p->tot_len);
    return ERR_OK;
}

err_t slipIfInit(struct netif* n) {
    n->name[0] = 's'; n->name[1] = 'l';
    n->output = slipOutput;
    n->mtu = SLIP_MTU;
    n->hwaddr_len = 0;
    n->flags = 0;            // point-to-point, no ARP
    return ERR_OK;
}

SemaphoreHandle_t addDone = nullptr;

void addNetifCb(void*) {
    ip4_addr_t ip, mask, gw;
    ip.addr = (uint32_t)cfg.slipLocal;
    mask.addr = (uint32_t)IPAddress(255, 255, 255, 0);
    gw.addr = 0;
    if (!slipIfAdded) {
        if (netif_add(&slipIf, &ip, &mask, &gw, nullptr, slipIfInit, tcpip_input)) slipIfAdded = true;
    } else {
        netif_set_addr(&slipIf, &ip, &mask, &gw);
    }
    if (slipIfAdded) { netif_set_up(&slipIf); netif_set_link_up(&slipIf); }
    xSemaphoreGive(addDone);
}

// --- traffic arriving from Wi-Fi (Ethernet frames), called in the Wi-Fi driver task
uint8_t staRxBuf[SLIP_PKT_MAX];

err_t staInputHook(struct pbuf* p, struct netif* inp) {
    if (p->tot_len >= 14 + 28) {
        uint8_t hdr[14 + 68];
        size_t hl = min((size_t)p->tot_len, sizeof hdr);
        pbuf_copy_partial(p, hdr, hl, 0);
        if (hdr[12] == 0x08 && hdr[13] == 0x00) {
            const uint8_t* ip = hdr + 14;
            uint32_t dst;
            memcpy(&dst, ip + 16, 4);
            // do not let traffic from the Wi-Fi network into the SLIP subnet (services are for the HP only)
            if ((dst & subnetMask) == subnetNet) { pbuf_free(p); return ERR_OK; }
            if (dst == netif_ip4_addr(inp)->addr && Nat::inboundCandidate(ip, hl - 14)) {
                size_t tot = ((size_t)ip[2] << 8) | ip[3];
                if (tot >= 20 && tot <= sizeof staRxBuf && tot <= (size_t)p->tot_len - 14) {
                    pbuf_copy_partial(p, staRxBuf, tot, 14);
                    if (Nat::inbound(staRxBuf, tot)) { stNatIn++; queueToHost(staRxBuf, tot); }
                    else stDrop++;
                } else stDrop++;
                pbuf_free(p);
                return ERR_OK;
            }
        }
    }
    return staOrigInput(p, inp);
}

// HP -> internet (called in the tcpip thread)
void wanSendCb(void* ctx) {
    struct pbuf* p = (struct pbuf*)ctx;
    struct netif* n = staIf;
    if (n && netif_is_up(n) && netif_is_link_up(n)) {
        uint32_t dst;
        pbuf_copy_partial(p, &dst, 4, 16);
        uint32_t ip = netif_ip4_addr(n)->addr, m = netif_ip4_netmask(n)->addr;
        ip4_addr_t nh;
        nh.addr = ((dst & m) == (ip & m)) ? dst : netif_ip4_gw(n)->addr;
        n->output(n, p, &nh);
    }
    pbuf_free(p);
}

void updateSubnet() {
    subnetMask = (uint32_t)IPAddress(255, 255, 255, 0);
    subnetNet = (uint32_t)cfg.slipLocal & subnetMask;
}
}

namespace SlipNet {

bool begin() {
    if (!toHost) {
        toHost = xMessageBufferCreate(16384);
        toHostMtx = xSemaphoreCreateMutex();
        addDone = xSemaphoreCreateBinary();
    }
    if (!toHost || !toHostMtx || !addDone) return false;
    updateSubnet();
    if (tcpip_callback(addNetifCb, nullptr) != ERR_OK) return false;
    xSemaphoreTake(addDone, pdMS_TO_TICKS(2000));
    return slipIfAdded;
}

void poll() {
    // esp_netif sets netif->input when Wi-Fi (re)starts - make sure our filter stays installed.
    if (!WiFi.isConnected()) return;
    esp_netif_t* en = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!en) return;
    struct netif* n = (struct netif*)esp_netif_get_netif_impl(en);
    if (!n || !n->input) return;
    if (n->input != staInputHook) {
        staOrigInput = n->input;
        staIf = n;
        n->input = staInputHook;
    }
}

void start() {
    updateSubnet();
    if (toHost) {
        xSemaphoreTake(toHostMtx, portMAX_DELAY);
        xMessageBufferReset(toHost);
        xSemaphoreGive(toHostMtx);
    }
    isActive = true;
}

void stop() { isActive = false; }
bool active() { return isActive; }

void fromHost(const uint8_t* pkt, size_t len) {
    stFromHost++;
    if (len < 20 || (pkt[0] >> 4) != 4) { stDrop++; return; }
    uint32_t dst;
    memcpy(&dst, pkt + 16, 4);
    if ((dst & subnetMask) == subnetNet || dst == 0xFFFFFFFF) {
        if (!slipIfAdded) { stDrop++; return; }
        struct pbuf* p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);
        if (!p) { stDrop++; return; }
        pbuf_take(p, pkt, len);
        if (slipIf.input(p, &slipIf) != ERR_OK) { pbuf_free(p); stDrop++; return; }
        stLocal++;
        return;
    }
    if (!staIf || !WiFi.isConnected()) { stDrop++; return; }
    static uint8_t buf[SLIP_PKT_MAX];
    if (len > sizeof buf) { stDrop++; return; }
    memcpy(buf, pkt, len);
    if (!Nat::outbound(buf, len, netif_ip4_addr(staIf)->addr)) { stDrop++; return; }
    struct pbuf* p = pbuf_alloc(PBUF_LINK, len, PBUF_RAM);
    if (!p) { stDrop++; return; }
    pbuf_take(p, buf, len);
    if (tcpip_try_callback(wanSendCb, p) != ERR_OK) { pbuf_free(p); stDrop++; return; }
    stNatOut++;
}

size_t nextToHost(uint8_t* buf, size_t max) {
    if (!toHost) return 0;
    return xMessageBufferReceive(toHost, buf, max, 0);
}

void printStatus(Print& p) {
    char line[96];
    snprintf(line, sizeof line, "SLIP: %s, ESP32 %s, HP %s, MTU %d\r\n", isActive ? "active" : "inactive",
             cfg.slipLocal.toString().c_str(), cfg.slipPeer.toString().c_str(), SLIP_MTU);
    p.print(line);
    snprintf(line, sizeof line, "Packets: from HP %lu, to HP %lu, local %lu\r\n",
             (unsigned long)stFromHost, (unsigned long)stToHost, (unsigned long)stLocal);
    p.print(line);
    snprintf(line, sizeof line, "NAT: out %lu, in %lu, dropped %lu, connections %d\r\n",
             (unsigned long)stNatOut, (unsigned long)stNatIn, (unsigned long)stDrop, Nat::count());
    p.print(line);
}
}
