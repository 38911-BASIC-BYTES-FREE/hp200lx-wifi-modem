#include "storage.h"
#include "config.h"
#include <SPI.h>
#include <SD.h>

namespace {
bool isMounted = false;
uint32_t lastTry = 0;
}

namespace Storage {

bool begin() {
    lastTry = millis();
    // SPI is already started by the display (Display::begin). SPI transactions share the bus safely.
    isMounted = SD.begin(PIN_SD_CS, SPI, 20000000, "/sd", 5, false) && SD.cardType() != CARD_NONE;
    if (!isMounted) SD.end();
    return isMounted;
}

bool ensure() {
    if (isMounted && SD.cardType() != CARD_NONE) return true;
    if (millis() - lastTry < 2000) return false;
    SD.end();
    return begin();
}

bool mounted() { return isMounted; }

fs::FS& fs() { return SD; }

String norm(const String& in) {
    String p = in;
    p.trim();
    p.replace("\\", "/");
    if (p.indexOf("..") >= 0) return "";
    if (!p.startsWith("/")) p = "/" + p;
    while (p.length() > 1 && p.endsWith("/")) p.remove(p.length() - 1);
    return p;
}

void list(Print& p, const String& dirIn) {
    String dir = norm(dirIn.length() ? dirIn : String("/"));
    File d = SD.open(dir);
    if (!d || !d.isDirectory()) { p.print("No such directory " + dir + "\r\n"); return; }
    p.print("Directory " + dir + "\r\n");
    int n = 0;
    File f = d.openNextFile();
    while (f) {
        String name = f.name();
        int slash = name.lastIndexOf('/');
        if (slash >= 0) name = name.substring(slash + 1);
        char line[96];
        if (f.isDirectory()) snprintf(line, sizeof line, "  %-40.40s %10s\r\n", name.c_str(), "<DIR>");
        else snprintf(line, sizeof line, "  %-40.40s %10lu\r\n", name.c_str(), (unsigned long)f.size());
        p.print(line);
        n++;
        f = d.openNextFile();
    }
    if (!n) p.print("  (empty)\r\n");
}

void info(Print& p) {
    if (!mounted()) { p.print("Card: none\r\n"); return; }
    p.printf("Card: %llu MB, used %llu MB, free %llu MB\r\n", SD.totalBytes() / 1048576ULL,
             SD.usedBytes() / 1048576ULL, (SD.totalBytes() - SD.usedBytes()) / 1048576ULL);
}
}
