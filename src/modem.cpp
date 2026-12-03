#include "modem.h"
#include "config.h"
#include "settings.h"
#include "slipnet.h"
#include "services.h"
#include "nat.h"
#include "ssh_util.h"
#include "status.h"
#include "battery.h"
#include "display.h"
#include "sdcard.h"
#include "storage.h"
#include "xmodem.h"
#include "download.h"
#include "mail.h"
#include "webfiles.h"
#include <SD.h>
#include "pager.h"
#include <WiFi.h>
#include <vector>
#include <time.h>

static const char* RC_TEXT[] = {"OK", "CONNECT", "RING", "NO CARRIER", "ERROR", "", "NO DIALTONE", "BUSY", "NO ANSWER"};
static const uint8_t SLIP_END = 0xC0, SLIP_ESC = 0xDB, SLIP_ESC_END = 0xDC, SLIP_ESC_ESC = 0xDD;
static uint32_t dtrOffSince = 0;

static std::vector<String> splitArgs(const String& s) {
    std::vector<String> v;
    String cur;
    bool q = false;
    for (size_t i = 0; i < s.length(); i++) {
        char ch = s[i];
        if (ch == '"') { q = !q; continue; }
        if (ch == ',' && !q) { cur.trim(); v.push_back(cur); cur = ""; continue; }
        cur += ch;
    }
    if (s.length()) { cur.trim(); v.push_back(cur); }
    return v;
}

static int parseNum(const String& s, size_t& i) {
    int v = -1;
    while (i < s.length() && isdigit((unsigned char)s[i])) { v = (v < 0 ? 0 : v * 10) + (s[i] - '0'); i++; }
    return v;
}

// ======================================================================= basics
void Modem::begin() {
    if (lx) {
        if (PIN_LX_DCD >= 0) { pinMode(PIN_LX_DCD, OUTPUT); setDCD(false); }
        if (PIN_LX_DTR >= 0) pinMode(PIN_LX_DTR, INPUT_PULLUP);
    }
    if (!lx) io.print("\r\n" FW_NAME " " FW_VERSION " - USB console. Type AT*HELP\r\n");
}

void Modem::setDCD(bool on) {
    if (lx && PIN_LX_DCD >= 0) digitalWrite(PIN_LX_DCD, on ? LOW : HIGH);   // MAX3232 inverts the level
}

void Modem::respond(Rc rc) {
    if (quiet || rc == RC_NONE) return;
    if (verbose) { io.print("\r\n"); io.print(RC_TEXT[rc]); io.print("\r\n"); }
    else { io.print((int)rc); io.print("\r"); }
}

void Modem::connectMsg() {
    if (quiet) return;
    if (verbose) { io.print("\r\nCONNECT "); io.print(lx ? cfg.baud : (uint32_t)USB_BAUD); io.print("\r\n"); }
    else io.print("1\r");
}

void Modem::loop() {
    // DTR (optional): dropped for >200 ms = hang up
    if (lx && PIN_LX_DTR >= 0 && mode != CMD) {
        if (digitalRead(PIN_LX_DTR) == HIGH) {
            if (!dtrOffSince) dtrOffSince = millis();
            else if (millis() - dtrOffSince > 200) { hangup(); respond(RC_NOCARRIER); }
        } else dtrOffSince = 0;
    }
    switch (mode) {
    case CMD:
        while (io.available() && mode == CMD) {
            uint8_t c = (uint8_t)io.read();
            if (!cmdByteOrSlip(c)) cmdChar(c);
        }
        break;
    case ONLINE: onlineLoop(); break;
    case SLIP:   slipLoop();   break;
    }
}

// ======================================================================= +++
// Returns the number of bytes to pass on (0..4) in 'outb'.
bool Modem::escapeFeed(uint8_t c, uint8_t* outb, size_t& n) {
    uint32_t now = millis(), guard = (uint32_t)sreg[12] * 20;
    n = 0;
    if (c == sreg[2] && sreg[2] < 128) {
        if ((plusCount == 0 && now - lastRx >= guard) || (plusCount > 0 && plusCount < 3)) {
            plusCount++; plusTime = now; lastRx = now;
            return true;
        }
    }
    for (uint8_t i = 0; i < plusCount; i++) outb[n++] = sreg[2];
    plusCount = 0;
    outb[n++] = c;
    lastRx = now;
    return false;
}

// true = +++ sequence complete (switch to command mode)
bool Modem::escapeDue() {
    if (!plusCount) return false;
    uint32_t guard = (uint32_t)sreg[12] * 20;
    if (millis() - plusTime < guard) return false;
    if (plusCount == 3) { plusCount = 0; return true; }
    return false;   // 1-2 pluses after the guard time - onlineLoop/slipLoop release them
}

// ======================================================================= online mode
void Modem::onlineLoop() {
    uint8_t buf[256];
    size_t n = 0;
    while (io.available() && n < sizeof(buf) - 4) {
        uint8_t tmp[4]; size_t k;
        escapeFeed((uint8_t)io.read(), tmp, k);
        memcpy(buf + n, tmp, k); n += k;
    }
    if (plusCount && plusCount < 3 && millis() - plusTime >= (uint32_t)sreg[12] * 20) {
        for (uint8_t i = 0; i < plusCount; i++) buf[n++] = sreg[2];
        plusCount = 0;
    }
    if (n && link) {
        if (lineMode) {
            // Line mode (POP3, SMTP, HTTP...): the line is edited locally and sent with CR+LF on Enter.
            // The server never sees Backspace characters, and Datacomm only sends CR anyway.
            for (size_t i = 0; i < n; i++) {
                uint8_t c = buf[i];
                if (c == '\n' && lastCR) { lastCR = false; continue; }   // the terminal already sent CR+LF
                lastCR = (c == '\r');
                if (c == '\r' || c == '\n') {
                    io.print("\r\n");
                    lineBuf += "\r\n";
                    link->write((const uint8_t*)lineBuf.c_str(), lineBuf.length());
                    lineBuf = "";
                } else if (c == 8 || c == 127) {
                    if (lineBuf.length()) { lineBuf.remove(lineBuf.length() - 1); io.print("\b \b"); }
                } else if (lineBuf.length() < 990) {
                    lineBuf += (char)c;
                    io.write(c);
                }
            }
        } else link->write(buf, n);
        if (lx) Status::activity();
    }
    if (escapeDue()) { mode = CMD; respond(RC_OK); return; }

    if (!link) { mode = CMD; respond(RC_NOCARRIER); return; }
    uint8_t rbuf[512];
    int r = link->read(rbuf, sizeof rbuf);
    if (r > 0) { io.write(rbuf, r); if (lx) Status::activity(); }
    else if (r < 0) { hangup(); respond(RC_NOCARRIER); }
}

// ======================================================================= SLIP
void Modem::startSlip() {
    if (!lx) { out("SLIP only on the HP port"); respond(RC_ERROR); return; }
    if (link) { link->close(); delete link; link = nullptr; }
    slipLen = 0; slipEsc = false; plusCount = 0; lastRx = millis();
    slipSuspended = false;
    SlipNet::start();
    mode = SLIP;
    Status::setMode(Status::SLIP);
    setDCD(true);
    connectMsg();
}

// Auto-SLIP: if a valid SLIP frame with an IPv4 packet arrives in command mode
// (e.g. after starting SLIPPER and mTCP), switch to SLIP mode right away.
bool Modem::cmdByteOrSlip(uint8_t c) {
    if (!lx || !cfg.autoSlip) return false;
    if (c == SLIP_END) {
        bool valid = sniff && slipLen >= 20 && slipLen <= SLIP_PKT_MAX && (slipBuf[0] >> 4) == 4 &&
                     (((size_t)slipBuf[2] << 8) | slipBuf[3]) == slipLen;
        if (valid) {
            if (link) { link->close(); delete link; link = nullptr; }
            slipSuspended = false; plusCount = 0; lastRx = millis();
            line = "";
            SlipNet::start();
            mode = SLIP;
            Status::setMode(Status::SLIP);
            setDCD(true);
            SlipNet::fromHost(slipBuf, slipLen);
        }
        sniff = !valid;
        slipLen = 0; slipEsc = false;
        return true;
    }
    if (!sniff) return false;
    if (c == SLIP_ESC) { slipEsc = true; return true; }
    if (slipEsc) {
        if (c == SLIP_ESC_END) c = SLIP_END;
        else if (c == SLIP_ESC_ESC) c = SLIP_ESC;
        slipEsc = false;
    }
    if (slipLen < sizeof slipBuf) slipBuf[slipLen++] = c;
    else { sniff = false; slipLen = 0; }
    return true;
}

void Modem::slipByte(uint8_t c) {
    if (c == SLIP_END) {
        if (slipLen > 0 && slipLen <= SLIP_PKT_MAX) { SlipNet::fromHost(slipBuf, slipLen); Status::activity(); }
        slipLen = 0; slipEsc = false;
        return;
    }
    if (c == SLIP_ESC) { slipEsc = true; return; }
    if (slipEsc) {
        if (c == SLIP_ESC_END) c = SLIP_END;
        else if (c == SLIP_ESC_ESC) c = SLIP_ESC;
        slipEsc = false;
    }
    // slipBuf is larger than SLIP_PKT_MAX - an oversized frame is dropped at END
    if (slipLen < sizeof slipBuf) slipBuf[slipLen++] = c;
}

void Modem::slipSend(const uint8_t* p, size_t n) {
    static uint8_t o[2 * SLIP_PKT_MAX + 2];
    size_t k = 0;
    o[k++] = SLIP_END;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == SLIP_END) { o[k++] = SLIP_ESC; o[k++] = SLIP_ESC_END; }
        else if (p[i] == SLIP_ESC) { o[k++] = SLIP_ESC; o[k++] = SLIP_ESC_ESC; }
        else o[k++] = p[i];
    }
    o[k++] = SLIP_END;
    io.write(o, k);
}

void Modem::slipLoop() {
    int budget = 512;
    while (io.available() && budget-- > 0) {
        uint8_t tmp[4]; size_t k;
        escapeFeed((uint8_t)io.read(), tmp, k);
        for (size_t i = 0; i < k; i++) slipByte(tmp[i]);
    }
    if (plusCount && plusCount < 3 && millis() - plusTime >= (uint32_t)sreg[12] * 20) {
        for (uint8_t i = 0; i < plusCount; i++) slipByte(sreg[2]);
        plusCount = 0;
    }
    if (escapeDue()) {
        SlipNet::stop();
        slipSuspended = true;
        mode = CMD;
        respond(RC_OK);
        return;
    }
    static uint8_t pkt[SLIP_PKT_MAX];
    for (int i = 0; i < 4; i++) {
        size_t n = SlipNet::nextToHost(pkt, sizeof pkt);
        if (!n) break;
        slipSend(pkt, n);
        Status::activity();
    }
}

// ======================================================================= commands
void Modem::cmdChar(uint8_t c) {
    if (c == '\r') {
        if (echo) io.write('\r');
        String l = line; line = "";
        exec(l);
        return;
    }
    if (c == '\n') return;
    if (c == 8 || c == 127) {
        if (line.length()) { line.remove(line.length() - 1); if (echo) io.print("\b \b"); }
        return;
    }
    if (c < 32 || line.length() >= 250) return;
    line += (char)c;
    if (echo) io.write(c);
    if (line.equalsIgnoreCase("A/")) { line = ""; io.print("\r"); exec(lastCmd); }
}

void Modem::hangup() {
    if (link) { link->close(); delete link; link = nullptr; }
    if (mode == SLIP || slipSuspended) SlipNet::stop();
    slipSuspended = false;
    mode = CMD;
    plusCount = 0;
    dtrOffSince = 0;
    setDCD(false);
    if (lx) Status::setMode(Status::IDLE);
}

void Modem::exec(String s) {
    s.trim();
    if (!s.length()) return;
    if (s.length() < 2 || toupper(s[0]) != 'A' || toupper(s[1]) != 'T') { respond(RC_ERROR); return; }
    lastCmd = s;
    String r = s.substring(2);
    size_t i = 0;
    Rc rc = RC_OK;
    while (i < r.length()) {
        char c = toupper(r[i]);
        if (c == ' ') { i++; continue; }
        if (c == '*') { rc = extended(r.substring(i + 1)); break; }
        if (c == 'D') { dial(r.substring(i + 1)); return; }
        if (c == '&') {
            char d = (i + 1 < r.length()) ? toupper(r[i + 1]) : 0;
            i += 2;
            parseNum(r, i);
            if (d == 'F') { echo = true; verbose = true; quiet = false;
                            uint8_t def[13] = {0, 0, 43, 13, 10, 8, 2, 50, 2, 6, 14, 95, 50};
                            memcpy(sreg, def, sizeof sreg); }
            else if (d == 'W') settingsSave();
            else if (d == 'V') printConfig();
            continue;   // &C, &D, &K... accepted and ignored
        }
        if (c == 'S') {
            i++;
            int reg = parseNum(r, i);
            if (reg < 0 || reg > 12) { rc = RC_ERROR; break; }
            if (i < r.length() && r[i] == '=') { i++; int v = parseNum(r, i); sreg[reg] = v < 0 ? 0 : (uint8_t)v; }
            else if (i < r.length() && r[i] == '?') { i++; char b[8]; snprintf(b, sizeof b, "%03u", sreg[reg]); io.print("\r\n"); io.print(b); }
            continue;
        }
        i++;
        int v = parseNum(r, i);
        if (v < 0) v = 0;
        switch (c) {
        case 'E': echo = v != 0; break;
        case 'V': verbose = v != 0; break;
        case 'Q': quiet = v != 0; break;
        case 'H': hangup(); break;
        case 'Z': hangup(); echo = verbose = true; quiet = false; settingsLoad(); break;
        case 'I':
            io.print("\r\n" FW_NAME " " FW_VERSION " (ESP32 Wi-Fi modem for HP 200LX)\r\n");
            io.print("IP: "); io.print(WiFi.isConnected() ? WiFi.localIP().toString() : String("none")); io.print("\r\n");
            break;
        case 'O':
            if (link) { mode = ONLINE; lastRx = millis(); connectMsg(); return; }
            if (slipSuspended) { slipSuspended = false; SlipNet::start(); mode = SLIP; lastRx = millis(); connectMsg(); return; }
            rc = RC_NOCARRIER;
            break;
        case 'A': rc = RC_NOANSWER; break;   // no incoming calls
        default: break;                      // X, M, L, B, N, W... - ignored
        }
    }
    respond(rc);
}

void Modem::dial(String a) {
    a.trim();
    if (a.length() && (toupper(a[0]) == 'T' || toupper(a[0]) == 'P')) a = a.substring(1);
    else if (a.length() && toupper(a[0]) == 'S') {
        a = a.substring(1); a.trim();
        int n = a.toInt();
        if (n < 0 || n >= MAX_PHONEBOOK || !cfg.pb[n].length()) { respond(RC_ERROR); return; }
        a = cfg.pb[n];
    }
    a.trim();
    bool digits = a.length() > 0 && a.length() <= 2;
    for (size_t k = 0; k < a.length(); k++) if (!isdigit((unsigned char)a[k])) digits = false;
    if (digits) {
        int n = a.toInt();
        if (n < MAX_PHONEBOOK && cfg.pb[n].length()) a = cfg.pb[n];
    }
    if (a.equalsIgnoreCase("SLIP")) { startSlip(); return; }

    Target t;
    if (!parseTarget(a, t)) { respond(RC_ERROR); return; }
    if (!WiFi.isConnected()) { respond(RC_NODIALTONE); return; }
    if (link || slipSuspended) hangup();

    link = createLink(t);
    String msg;
    if (!link->open(t, msg)) {
        delete link; link = nullptr;
        if (verbose && !quiet && msg.length()) { io.print("\r\n"); io.print(msg); }
        respond(RC_NOCARRIER);
        return;
    }
    mode = ONLINE;
    plusCount = 0;
    lastRx = millis();
    lineMode = cfg.lineMode && t.type != LinkType::SSH && !t.telnet;
    lastCR = false;
    lineBuf = "";
    setDCD(true);
    if (lx) Status::setMode(t.type == LinkType::SSH ? Status::SSH : t.type == LinkType::TLS ? Status::TLS
                            : t.telnet ? Status::TELNET : Status::RAW);
    connectMsg();
}

// ======================================================================= AT*
Modem::Rc Modem::extended(const String& s) {
    String name, arg;
    bool query = false, set = false;
    int eq = s.indexOf('=');
    if (eq >= 0) { name = s.substring(0, eq); arg = s.substring(eq + 1); set = true; }
    else if (s.endsWith("?")) { name = s.substring(0, s.length() - 1); query = true; }
    else name = s;
    name.trim(); name.toUpperCase();
    std::vector<String> a = splitArgs(arg);
    io.print("\r\n");

    if (name == "HELP") { printHelp(); return RC_OK; }

    if (name == "WIFI") {
        if (set) {
            if (a.empty() || !a[0].length()) return RC_ERROR;
            cfg.ssid = a[0];
            cfg.pass = a.size() > 1 ? a[1] : "";
            settingsSave();
            wifiConnect();
            out("Connecting to " + cfg.ssid + " ...");
            return RC_OK;
        }
        if (query) {
            out("SSID: " + (cfg.ssid.length() ? cfg.ssid : String("(not set)")));
            if (WiFi.isConnected())
                out("Connected, IP " + WiFi.localIP().toString() + ", RSSI " + String(WiFi.RSSI()) + " dBm");
            else out("Not connected");
            return RC_OK;
        }
        wifiConnect();
        return RC_OK;
    }

    if (name == "SCAN") {
        out("Scanning...");
        int n = WiFi.scanNetworks();
        for (int k = 0; k < n; k++) {
            char b[80];
            snprintf(b, sizeof b, "%2d %-32s %4d dBm %s", k, WiFi.SSID(k).c_str(), (int)WiFi.RSSI(k),
                     WiFi.encryptionType(k) == WIFI_AUTH_OPEN ? "open" : "");
            out(b);
        }
        WiFi.scanDelete();
        return RC_OK;
    }

    if (name == "BAUD") {
        if (query || !set) { out(String(cfg.baud)); return RC_OK; }
        uint32_t v = a.empty() ? 0 : (uint32_t)a[0].toInt();
        const uint32_t ok[] = {300, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200};
        bool valid = false;
        for (uint32_t b : ok) if (b == v) valid = true;
        if (!valid) return RC_ERROR;
        cfg.baud = v;
        settingsSave();
        respond(RC_OK);
        io.flush();
        delay(50);
        applyLxSerial();
        return RC_NONE;
    }

    if (name == "FLOW") {
        if (query || !set) { out(cfg.flow ? "1 (RTS/CTS)" : "0 (off)"); return RC_OK; }
        bool v = a.size() && a[0].toInt() != 0;
        if (v && (PIN_LX_RTS < 0 || PIN_LX_CTS < 0)) { out("No RTS/CTS pins defined in config.h"); return RC_ERROR; }
        cfg.flow = v; settingsSave(); applyLxSerial();
        return RC_OK;
    }

    if (name == "TLSVERIFY") {
        if (query || !set) { out(cfg.tlsVerify ? "1" : "0"); return RC_OK; }
        cfg.tlsVerify = a.size() && a[0].toInt() != 0;
        settingsSave();
        if (!cfg.tlsVerify) out("WARNING: certificates will NOT be verified!");
        return RC_OK;
    }

    if (name == "TERM") {
        if (query || !set) { out(cfg.term); return RC_OK; }
        if (a.empty() || !a[0].length()) return RC_ERROR;
        cfg.term = a[0]; settingsSave();
        return RC_OK;
    }

    if (name == "PB") {
        if (query || !set) {
            for (int k = 0; k < MAX_PHONEBOOK; k++) if (cfg.pb[k].length()) out(String(k) + ": " + cfg.pb[k]);
            return RC_OK;
        }
        if (a.empty()) return RC_ERROR;
        int n = a[0].toInt();
        if (n < 0 || n >= MAX_PHONEBOOK) return RC_ERROR;
        cfg.pb[n] = a.size() > 1 ? a[1] : "";
        settingsSave();
        return RC_OK;
    }

    if (name == "GW") {
        if (query || !set) { Services::printStatus(io); return RC_OK; }
        if (a.empty()) return RC_ERROR;
        int n = a[0].toInt();
        if (n < 0 || n >= MAX_GATEWAYS) return RC_ERROR;
        if (a.size() == 1) cfg.gw[n] = Gateway();
        else {
            if (a.size() < 4) return RC_ERROR;
            Gateway g;
            g.lport = a[1].toInt(); g.host = a[2]; g.rport = a[3].toInt();
            g.tls = a.size() > 4 ? a[4].toInt() != 0 : true;
            if (!g.lport || !g.rport || !g.host.length()) return RC_ERROR;
            cfg.gw[n] = g;
        }
        settingsSave(); Services::reload();
        return RC_OK;
    }

    if (name == "PROXY") {
        if (query || !set) { Services::printStatus(io); return RC_OK; }
        if (a.empty()) return RC_ERROR;
        cfg.proxyPort = a[0].toInt();
        if (a.size() > 1) cfg.proxyUpgrade = a[1].toInt() != 0;
        settingsSave(); Services::reload();
        return RC_OK;
    }

    if (name == "DNS") {
        if (query || !set) { out(cfg.dnsFwd ? "1" : "0"); return RC_OK; }
        cfg.dnsFwd = a.size() && a[0].toInt() != 0;
        settingsSave(); Services::reload();
        return RC_OK;
    }

    if (name == "SLIPIP") {
        if (query || !set) { out(cfg.slipLocal.toString() + "," + cfg.slipPeer.toString()); return RC_OK; }
        if (a.size() < 2) return RC_ERROR;
        IPAddress l, p;
        if (!l.fromString(a[0]) || !p.fromString(a[1])) return RC_ERROR;
        cfg.slipLocal = l; cfg.slipPeer = p;
        settingsSave();
        out("Saved. Takes effect after AT*REBOOT");
        return RC_OK;
    }

    if (name == "SLIP") { startSlip(); return RC_NONE; }

    if (name == "LINEMODE") {
        if (query || !set) { out(cfg.lineMode ? "1 (TLS/raw: local echo and CR+LF)" : "0 (transparent)"); return RC_OK; }
        cfg.lineMode = a.size() && a[0].toInt() != 0;
        settingsSave();
        return RC_OK;
    }

    if (name == "AUTOSLIP") {
        if (query || !set) { out(cfg.autoSlip ? "1" : "0"); return RC_OK; }
        cfg.autoSlip = a.size() && a[0].toInt() != 0;
        settingsSave();
        return RC_OK;
    }

    if (name == "SSHKEYGEN") {
        out("Generating Ed25519 key...");
        if (!SshUtil::generateKey()) return RC_ERROR;
        out(SshUtil::publicKey());
        out("Add the line above to ~/.ssh/authorized_keys on the server.");
        return RC_OK;
    }

    if (name == "SSHPUB") {
        String pk = SshUtil::publicKey();
        if (!pk.length()) { out("No key - use AT*SSHKEYGEN"); return RC_ERROR; }
        out(pk);
        return RC_OK;
    }

    if (name == "SSHKH") { KnownHosts::list(io); return RC_OK; }

    if (name == "SSHKHDEL") {
        if (a.empty()) return RC_ERROR;
        return KnownHosts::remove(a[0]) ? RC_OK : RC_ERROR;
    }

    if (name == "NAT") { Nat::print(io); return RC_OK; }

    if (name == "BAT") {
        if (PIN_BAT_ADC < 0) { out("Battery measurement disabled (PIN_BAT_ADC in config.h)"); return RC_OK; }
        if (!Battery::present()) {
            out("No reading: " + String(Battery::millivolts()) + " mV (check the divider on IO35)");
            return RC_OK;
        }
        char b[48];
        snprintf(b, sizeof b, "Battery: %d.%02d V, approx. %d%%%s", Battery::millivolts() / 1000,
                 (Battery::millivolts() % 1000) / 10, Battery::percent(), Battery::low() ? " - LOW" : "");
        out(b);
        snprintf(b, sizeof b, "Raw reading %d mV, correction x%.3f", Battery::rawMillivolts(), cfg.batCal);
        out(b);
        return RC_OK;
    }

    if (name == "BATCAL") {
        // AT*BATCAL=4012 - battery voltage measured with a multimeter (mV); AT*BATCAL=0 - clears the correction
        if (!set || a.empty()) return RC_ERROR;
        int v = a[0].toInt();
        if (v == 0) { cfg.batCal = 1.0f; settingsSave(); return RC_OK; }
        if (v < 2500 || v > 4500 || !Battery::present()) return RC_ERROR;
        Battery::calibrate(v);
        char b0[48];
        snprintf(b0, sizeof b0, "Correction x%.3f saved", cfg.batCal);
        out(b0);
        return RC_OK;
    }

    if (name == "EPD") {
        if (query) { Display::printStatus(io); return RC_OK; }
        Display::requestRefresh();
        out("Display refresh shortly (about 15 s)");
        return RC_OK;
    }

    if (name == "SDTEST") { SdCard::test(io); return RC_OK; }

    // ---------------- microSD card
    if (name == "DIR" || name == "TYPE" || name == "DEL" || name == "MKDIR" || name == "SEND" || name == "RECV" || name == "SD") {
        if (!Storage::ensure()) { out("No microSD card"); return RC_ERROR; }
        if (name == "SD") { Storage::info(io); return RC_OK; }
        if (name == "DIR") { Pager pg(io, cfg.pageLines); Storage::list(pg, set && a.size() ? a[0] : String("/")); return RC_OK; }
        if (!set || a.empty()) return RC_ERROR;
        String path = Storage::norm(a[0]);
        if (!path.length()) { out("Invalid path"); return RC_ERROR; }
        if (name == "MKDIR") return SD.mkdir(path) ? RC_OK : RC_ERROR;
        if (name == "DEL") {
            File f = SD.open(path);
            if (!f) { out("Not found: " + path); return RC_ERROR; }
            bool dir = f.isDirectory();
            f.close();
            return (dir ? SD.rmdir(path) : SD.remove(path)) ? RC_OK : RC_ERROR;
        }
        if (name == "TYPE") {
            File f = SD.open(path);
            if (!f || f.isDirectory()) { out("File not found: " + path); return RC_ERROR; }
            Pager pg(io, cfg.pageLines);
            int prev = 0;
            while (f.available() && !pg.aborted) {        // LF -> CR LF for the terminal
                int ch = f.read();
                if (ch == '\n' && prev != '\r') pg.write('\r');
                pg.write((uint8_t)ch);
                prev = ch;
            }
            if (prev != '\n') io.print("\r\n");
            f.close();
            return RC_OK;
        }
        if (name == "SEND") {
            File f = SD.open(path);
            if (!f || f.isDirectory()) { out("File not found: " + path); return RC_ERROR; }
            out("Sending " + path + " (" + String((unsigned long)f.size()) + " B) - start XMODEM receive now (60 s)");
            String msg;
            bool ok = Xmodem::send(io, f, msg);
            f.close();
            delay(500);
            out("\r\nXMODEM: " + String(ok ? "OK, " : "ERROR: ") + msg);
            return ok ? RC_OK : RC_ERROR;
        }
        if (name == "RECV") {
            if (SD.exists(path)) SD.remove(path);
            File f = SD.open(path, FILE_WRITE);
            if (!f) { out("Cannot create " + path); return RC_ERROR; }
            out("Receiving to " + path + " - start XMODEM send now (60 s)");
            String msg;
            bool ok = Xmodem::receive(io, f, msg);
            f.close();
            if (!ok) SD.remove(path);
            delay(500);
            out("\r\nXMODEM: " + String(ok ? "OK, " : "ERROR: ") + msg);
            return ok ? RC_OK : RC_ERROR;
        }
    }

    if (name == "GET") {
        // AT*GET=url[,/path] - commas are allowed in the URL; the path must start with "/"
        if (!set || !arg.length()) return RC_ERROR;
        String url = arg, path;
        int c = arg.lastIndexOf(',');
        if (c > 0) {
            String tail = arg.substring(c + 1); tail.trim();
            if (tail.startsWith("/")) { path = tail; url = arg.substring(0, c); }
        }
        url.trim();
        if (url.startsWith("\"") && url.endsWith("\"") && url.length() > 1) url = url.substring(1, url.length() - 1);
        return Download::get(url, path, io) ? RC_OK : RC_ERROR;
    }

    // ---------------- e-mail
    if (name == "MAILUSER") {
        if (query || !set) { out(cfg.mailUser.length() ? cfg.mailUser : String("(not set)")); return RC_OK; }
        cfg.mailUser = a.size() ? a[0] : ""; settingsSave(); return RC_OK;
    }
    if (name == "MAILPASS") {
        if (query || !set) { out(cfg.mailPass.length() ? "set" : "(not set)"); return RC_OK; }
        cfg.mailPass = a.size() ? a[0] : ""; cfg.mailPass.replace(" ", ""); settingsSave(); return RC_OK;
    }
    if (name == "MAILSRV") {
        if (query || !set) { out(cfg.mailHost + ":" + String(cfg.mailPort)); return RC_OK; }
        if (a.empty()) return RC_ERROR;
        String h = a[0]; int c = h.lastIndexOf(':');
        cfg.mailPort = c > 0 ? h.substring(c + 1).toInt() : 993;
        cfg.mailHost = c > 0 ? h.substring(0, c) : h;
        settingsSave(); return RC_OK;
    }
    if (name == "MAILDEBUG") {
        if (query || !set) { out(Mail::debug() ? "1" : "0"); return RC_OK; }
        Mail::setDebug(a.size() && a[0].toInt() ? &io : nullptr);
        return RC_OK;
    }
    if (name == "MAIL") { Pager pg(io, cfg.pageLines); Mail::list(pg, set && a.size() ? a[0].toInt() : 15); return RC_OK; }
    if (name == "READ") {
        if (!set || a.empty()) return RC_ERROR;
        Pager pg(io, cfg.pageLines);
        Mail::read(pg, a[0].toInt());
        return RC_OK;
    }
    if (name == "PAGE") {
        if (query || !set) { out(String(cfg.pageLines) + " lines per page (0 = no pause)"); return RC_OK; }
        int v = a.size() ? a[0].toInt() : 0;
        if (v < 0 || v > 200) return RC_ERROR;
        cfg.pageLines = v; settingsSave(); return RC_OK;
    }

    if (name == "WEBPASS") {
        if (query || !set) { WebFiles::printStatus(io); return RC_OK; }
        cfg.webPass = a.size() ? a[0] : ""; settingsSave();
        WebFiles::printStatus(io);
        return RC_OK;
    }
    if (name == "STATUS") { printStatus(); return RC_OK; }
    if (name == "REBOOT") { respond(RC_OK); io.flush(); delay(100); ESP.restart(); return RC_NONE; }
    if (name == "FACTORY") {
        settingsFactory();
        out("Factory defaults. Restarting...");
        io.flush(); delay(200); ESP.restart();
        return RC_NONE;
    }
    return RC_ERROR;
}

// ======================================================================= descriptions
void Modem::printHelp() {
    static const char* lines[] = {
        FW_NAME " " FW_VERSION " - commands:",
        "ATDT host[:port]           Telnet",
        "ATDT ssh://user@host[:p]   SSH (encryption done by the ESP32)",
        "ATDT telnets://host[:p]    Telnet over TLS",
        "ATDT tls://host:port       raw TCP over TLS",
        "ATDT raw://host:port       raw TCP",
        "ATDT SLIP  or  AT*SLIP     SLIP mode (mTCP)",
        "ATDS n  or  ATDT n         dial phonebook entry AT*PB",
        "+++ (1 s pause)  ATO  ATH  command mode / back online / hang up",
        "AT*WIFI=\"ssid\",\"password\"   AT*WIFI?   AT*SCAN",
        "AT*BAUD=38400  AT*FLOW=0|1  AT*TERM=vt100  AT*TLSVERIFY=1",
        "AT*PB=n,address   AT*PB?",
        "AT*GW=n,lport,host,rport[,tls]   AT*GW=n (delete)   AT*GW?",
        "AT*PROXY=port[,https]   AT*DNS=0|1",
        "AT*SLIPIP=local,hp    AT*AUTOSLIP=0|1    AT*NAT?",
        "AT*LINEMODE=0|1   (TLS/raw: local echo and CR+LF for POP3/SMTP/HTTP)",
        "AT*SSHKEYGEN  AT*SSHPUB  AT*SSHKH?  AT*SSHKHDEL=host[:port]|ALL",
        "AT*BAT?  AT*BATCAL=mV  AT*EPD (refresh display)  AT*EPD?  AT*SDTEST",
        "Card: AT*SD?  AT*DIR[=/dir]  AT*TYPE=file  AT*DEL=  AT*MKDIR=",
        "      AT*SEND=file (to HP, XMODEM)  AT*RECV=file (from HP, XMODEM)",
        "      AT*GET=https://url[,/file]   AT*WEBPASS=\"password\" (web)",
        "Mail: AT*MAILUSER=\"address\"  AT*MAILPASS=\"app password\"",
        "      AT*MAILSRV=host:port  AT*MAIL[=count]  AT*READ=n",
        "AT*PAGE=22  (lines per page for TYPE/READ/DIR/MAIL, 0 = no pause)",
        "ATI  AT&V  AT*STATUS  AT*REBOOT  AT*FACTORY",
    };
    for (const char* l : lines) out(l);
}

void Modem::printConfig() {
    io.print("\r\n");
    out("Wi-Fi: " + (cfg.ssid.length() ? cfg.ssid : String("(not set)")));
    out("HP port: " + String(cfg.baud) + " bps, RTS/CTS " + (cfg.flow ? "on" : "off"));
    out("E" + String(echo) + " V" + String(verbose) + " Q" + String(quiet) + "  S2=" + String(sreg[2]) + " S12=" + String(sreg[12]));
    out("SSH terminal: " + cfg.term + ", TLS verification: " + (cfg.tlsVerify ? "on" : "OFF"));
    out("SSH key: " + String(cfg.sshKey.length() ? "present" : "none"));
    out("SLIP: " + cfg.slipLocal.toString() + " <-> " + cfg.slipPeer.toString());
    for (int k = 0; k < MAX_PHONEBOOK; k++) if (cfg.pb[k].length()) out("PB" + String(k) + ": " + cfg.pb[k]);
    Services::printStatus(io);
}

void Modem::printStatus() {
    // Every line fits in the 80 columns of the HP 200LX screen.
    char b[96];
    out(String(FW_NAME " " FW_VERSION));
    if (WiFi.isConnected()) {
        String ssid = cfg.ssid.length() > 24 ? cfg.ssid.substring(0, 24) : cfg.ssid;
        snprintf(b, sizeof b, "Wi-Fi: %s, IP %s, RSSI %d dBm", ssid.c_str(), WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
        out(b);
        snprintf(b, sizeof b, "Gateway %s, DNS %s", WiFi.gatewayIP().toString().c_str(), WiFi.dnsIP(0).toString().c_str());
        out(b);
    } else out("Wi-Fi: not connected");
    time_t now = time(nullptr);
    char tb[32] = "not synchronized";
    if (now > 1700000000) { struct tm lt; localtime_r(&now, &lt); strftime(tb, sizeof tb, "%Y-%m-%d %H:%M:%S", &lt); }
    out(String("Clock: ") + tb);
    snprintf(b, sizeof b, "Memory: free %u kB, PSRAM %u kB", (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(ESP.getFreePsram() / 1024));
    out(b);
    if (Battery::present()) {
        snprintf(b, sizeof b, "Battery: %d.%02d V, approx. %d%%%s", Battery::millivolts() / 1000,
                 (Battery::millivolts() % 1000) / 10, Battery::percent(), Battery::low() ? " - LOW" : "");
        out(b);
    }
    out(String("Connection: ") + (link ? Status::modeName(Status::mode()) : "none"));
    SlipNet::printStatus(io);
    Services::printStatus(io);
    Display::printStatus(io);
    Storage::info(io);
    WebFiles::printStatus(io);
}
