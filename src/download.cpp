#include "download.h"
#include "settings.h"
#include "storage.h"
#include "link.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <SD.h>

namespace {
// File name from the URL: last path segment without parameters.
String nameFromUrl(const String& url) {
    String u = url;
    int q = u.indexOf('?'); if (q >= 0) u = u.substring(0, q);
    int h = u.indexOf('#'); if (h >= 0) u = u.substring(0, h);
    int s = u.lastIndexOf('/');
    String n = s >= 0 ? u.substring(s + 1) : String();
    if (u.indexOf("://") >= 0 && s <= u.indexOf("://") + 2) n = "";   // host only
    if (!n.length()) n = "index.htm";
    return n;
}

// Writes with a progress dot every 32 kB.
class ProgressFile : public Stream {
public:
    ProgressFile(File& f, Print& out) : f(f), out(out) {}
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t* b, size_t n) override {
        size_t w = f.write(b, n);
        total += w;
        if (total / 32768 != shown) { shown = total / 32768; out.print('.'); }
        return w;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
    size_t total = 0;
private:
    File& f;
    Print& out;
    size_t shown = 0;
};
}

namespace Download {

bool get(const String& urlIn, String path, Print& out) {
    String url = urlIn;
    url.trim();
    if (!url.startsWith("http://") && !url.startsWith("https://")) url = "https://" + url;
    if (!WiFi.isConnected()) { out.print("No Wi-Fi\r\n"); return false; }
    if (!Storage::ensure()) { out.print("No card\r\n"); return false; }
    path = Storage::norm(path.length() ? path : nameFromUrl(url));
    if (!path.length()) { out.print("Invalid path\r\n"); return false; }

    WiFiClientSecure sc;
    WiFiClient pc;
    HTTPClient http;
    bool tls = url.startsWith("https://");
    if (tls) {
        if (cfg.tlsVerify) sc.setCACertBundle(crt_bundle_start); else sc.setInsecure();
        sc.setHandshakeTimeout(30);
    }
    if (!(tls ? http.begin(sc, url) : http.begin(pc, url))) { out.print("Invalid URL\r\n"); return false; }
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setUserAgent("LXModem/" FW_VERSION " (HP 200LX)");
    http.setTimeout(20000);
    int code = http.GET();
    if (code != 200) {
        out.print("HTTP error " + String(code) + (code < 0 ? ": " + http.errorToString(code) : String()) + "\r\n");
        http.end();
        return false;
    }
    int len = http.getSize();
    out.print("Downloading " + path + (len > 0 ? " (" + String(len) + " B)" : String()) + " ");
    if (SD.exists(path)) SD.remove(path);
    File f = SD.open(path, FILE_WRITE);
    if (!f) { out.print("\r\nCannot create file\r\n"); http.end(); return false; }
    ProgressFile pf(f, out);
    int r = http.writeToStream(&pf);          // also handles Transfer-Encoding: chunked
    f.close();
    http.end();
    if (r < 0) { out.print("\r\nError: " + HTTPClient::errorToString(r) + "\r\n"); return false; }
    out.print("\r\nSaved " + path + ", " + String((unsigned long)pf.total) + " B\r\n");
    return true;
}
}
