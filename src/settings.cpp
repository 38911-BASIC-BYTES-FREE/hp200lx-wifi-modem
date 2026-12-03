#include "settings.h"
#include <Preferences.h>

Settings cfg;
static Preferences prefs;
static const char* NS = "lxm";

static void defaults() {
    cfg = Settings();
    cfg.slipLocal.fromString(SLIP_DEFAULT_LOCAL);
    cfg.slipPeer.fromString(SLIP_DEFAULT_PEER);
    // Example gateways (can be changed with AT*GW):
    cfg.gw[0] = {110, "pop.gmail.com", 995, true};     // POP3  -> POP3S
    cfg.gw[1] = {25,  "smtp.gmail.com", 465, true};    // SMTP  -> SMTPS
    cfg.gw[2] = {6667,"irc.libera.chat", 6697, true};  // IRC   -> IRC/TLS
}

static String gwToStr(const Gateway& g) {
    if (!g.lport) return "";
    return String(g.lport) + "," + g.host + "," + String(g.rport) + "," + (g.tls ? "1" : "0");
}

static void gwFromStr(const String& s, Gateway& g) {
    g = Gateway();
    int a = s.indexOf(','), b = s.indexOf(',', a + 1), c = s.indexOf(',', b + 1);
    if (a < 0 || b < 0) return;
    g.lport = s.substring(0, a).toInt();
    g.host  = s.substring(a + 1, b);
    g.rport = (c < 0 ? s.substring(b + 1) : s.substring(b + 1, c)).toInt();
    g.tls   = c < 0 ? true : s.substring(c + 1).toInt() != 0;
}

void settingsLoad() {
    defaults();
    if (!prefs.begin(NS, true)) return;          // no saved settings
    if (!prefs.isKey("ver")) { prefs.end(); return; }
    cfg.ssid        = prefs.getString("ssid", "");
    cfg.pass        = prefs.getString("pass", "");
    cfg.baud        = prefs.getUInt("baud", DEFAULT_BAUD);
    cfg.flow        = prefs.getBool("flow", false);
    cfg.tlsVerify   = prefs.getBool("tlsv", true);
    cfg.term        = prefs.getString("term", "vt100");
    cfg.proxyPort   = prefs.getUShort("pxp", DEFAULT_PROXY_PORT);
    cfg.proxyUpgrade= prefs.getBool("pxu", true);
    cfg.dnsFwd      = prefs.getBool("dns", true);
    cfg.autoSlip    = prefs.getBool("aslip", true);
    cfg.lineMode    = prefs.getBool("lmode", true);
    cfg.pageLines   = prefs.isKey("page") ? prefs.getUChar("page", 22) : 22;
    cfg.batCal      = prefs.isKey("bcal") ? prefs.getFloat("bcal", 1.0f) : 1.0f;
    cfg.mailUser    = (prefs.isKey("muser") ? prefs.getString("muser", "") : String(""));
    cfg.mailPass    = (prefs.isKey("mpass") ? prefs.getString("mpass", "") : String(""));
    cfg.mailHost    = (prefs.isKey("mhost") ? prefs.getString("mhost", "imap.gmail.com") : String("imap.gmail.com"));
    cfg.mailPort    = prefs.getUShort("mport", 993);
    cfg.webPass     = (prefs.isKey("wpass") ? prefs.getString("wpass", "") : String(""));
    cfg.slipLocal.fromString(prefs.getString("sloc", SLIP_DEFAULT_LOCAL));
    cfg.slipPeer.fromString(prefs.getString("speer", SLIP_DEFAULT_PEER));
    cfg.sshKey      = prefs.getString("skey", "");
    cfg.knownHosts  = prefs.getString("kh", "");
    char k[8];
    for (int i = 0; i < MAX_PHONEBOOK; i++) { snprintf(k, sizeof k, "pb%d", i); cfg.pb[i] = prefs.getString(k, ""); }
    for (int i = 0; i < MAX_GATEWAYS; i++) {
        snprintf(k, sizeof k, "gw%d", i);
        if (prefs.isKey(k)) gwFromStr(prefs.getString(k, ""), cfg.gw[i]);
    }
    prefs.end();
}

void settingsSave() {
    if (!prefs.begin(NS, false)) return;
    prefs.putUChar("ver", 1);
    prefs.putString("ssid", cfg.ssid);
    prefs.putString("pass", cfg.pass);
    prefs.putUInt("baud", cfg.baud);
    prefs.putBool("flow", cfg.flow);
    prefs.putBool("tlsv", cfg.tlsVerify);
    prefs.putString("term", cfg.term);
    prefs.putUShort("pxp", cfg.proxyPort);
    prefs.putBool("pxu", cfg.proxyUpgrade);
    prefs.putBool("dns", cfg.dnsFwd);
    prefs.putBool("aslip", cfg.autoSlip);
    prefs.putBool("lmode", cfg.lineMode);
    prefs.putUChar("page", cfg.pageLines);
    prefs.putFloat("bcal", cfg.batCal);
    prefs.putString("muser", cfg.mailUser);
    prefs.putString("mpass", cfg.mailPass);
    prefs.putString("mhost", cfg.mailHost);
    prefs.putUShort("mport", cfg.mailPort);
    prefs.putString("wpass", cfg.webPass);
    prefs.putString("sloc", cfg.slipLocal.toString());
    prefs.putString("speer", cfg.slipPeer.toString());
    prefs.putString("skey", cfg.sshKey);
    prefs.putString("kh", cfg.knownHosts);
    char k[8];
    for (int i = 0; i < MAX_PHONEBOOK; i++) { snprintf(k, sizeof k, "pb%d", i); prefs.putString(k, cfg.pb[i]); }
    for (int i = 0; i < MAX_GATEWAYS; i++) { snprintf(k, sizeof k, "gw%d", i); prefs.putString(k, gwToStr(cfg.gw[i])); }
    prefs.end();
}

void settingsFactory() {
    if (prefs.begin(NS, false)) { prefs.clear(); prefs.end(); }
    defaults();
}

// ---------------- known hosts ----------------
namespace KnownHosts {

static String key(const String& host, uint16_t port) {
    String h = host; h.toLowerCase();
    return h + ":" + String(port);
}

String get(const String& host, uint16_t port) {
    String k = key(host, port) + " ";
    int from = 0;
    while (from < (int)cfg.knownHosts.length()) {
        int nl = cfg.knownHosts.indexOf('\n', from);
        if (nl < 0) nl = cfg.knownHosts.length();
        String line = cfg.knownHosts.substring(from, nl);
        if (line.startsWith(k)) return line.substring(k.length());
        from = nl + 1;
    }
    return "";
}

static void removeKey(const String& k) {   // k = "host:port"
    String out;
    int from = 0;
    while (from < (int)cfg.knownHosts.length()) {
        int nl = cfg.knownHosts.indexOf('\n', from);
        if (nl < 0) nl = cfg.knownHosts.length();
        String line = cfg.knownHosts.substring(from, nl);
        bool match = line.startsWith(k + " ") || (k.indexOf(':') < 0 && line.startsWith(k + ":"));
        if (line.length() && !match) { out += line; out += '\n'; }
        from = nl + 1;
    }
    cfg.knownHosts = out;
}

void put(const String& host, uint16_t port, const String& fp) {
    String k = key(host, port);
    removeKey(k);
    if (cfg.knownHosts.length() + k.length() + fp.length() + 2 > 3900) {
        // too many entries - drop the oldest
        int nl = cfg.knownHosts.indexOf('\n');
        cfg.knownHosts = nl < 0 ? "" : cfg.knownHosts.substring(nl + 1);
    }
    cfg.knownHosts += k + " " + fp + "\n";
    settingsSave();
}

bool remove(const String& hostPort) {
    String hp = hostPort; hp.trim(); hp.toLowerCase();
    if (hp == "all") { cfg.knownHosts = ""; settingsSave(); return true; }
    size_t before = cfg.knownHosts.length();
    removeKey(hp);
    settingsSave();
    return cfg.knownHosts.length() != before;
}

void list(Print& p) {
    if (!cfg.knownHosts.length()) { p.print("(none)\r\n"); return; }
    String s = cfg.knownHosts; s.replace("\n", "\r\n");
    p.print(s);
}
}
