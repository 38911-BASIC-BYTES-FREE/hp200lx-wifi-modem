#include "display.h"
#include "config.h"
#include "settings.h"
#include "status.h"
#include "battery.h"
#include <WiFi.h>
#include <SPI.h>
#include <GxEPD2_3C.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <Fonts/FreeSans9pt7b.h>
#include <time.h>

namespace {
GxEPD2_3C<GxEPD2_213c, GxEPD2_213c::HEIGHT> epd(GxEPD2_213c(PIN_EPD_CS, PIN_EPD_DC, PIN_EPD_RST, PIN_EPD_BUSY));
SemaphoreHandle_t mtx = nullptr;
volatile bool forceReq = false;
bool started = false;
uint32_t lastRefresh = 0;      // millis() of the last refresh (0 = none yet)
uint32_t refreshCount = 0;
String drawnSig;               // state currently shown on the display
volatile bool pending = false; // a change is waiting for refresh (rate limit)

// State description - a change of this text means the display needs a refresh.
String signature() {
    String s = WiFi.isConnected() ? WiFi.localIP().toString() + "|" + cfg.ssid : String("-");
    s += "|"; s += Status::modeName(Status::mode());
    if (Battery::present()) { s += "|"; s += String(Battery::percent() / 10); s += Battery::low() ? "L" : ""; }
    return s;
}

int wifiBars() {
    if (!WiFi.isConnected()) return 0;
    int r = WiFi.RSSI();
    return r > -60 ? 4 : r > -70 ? 3 : r > -80 ? 2 : 1;
}

void drawBars(int x, int y, int bars) {        // (x,y) = bottom-left corner
    for (int i = 0; i < 4; i++) {
        int h = 4 + i * 4;
        if (i < bars) epd.fillRect(x + i * 6, y - h, 4, h, GxEPD_BLACK);
        else epd.drawRect(x + i * 6, y - h, 4, h, GxEPD_BLACK);
    }
}

// 24x12 battery icon filled proportionally to the level; red when low.
void drawBattery(int x, int y, int pct, bool low) {
    uint16_t c = low ? GxEPD_RED : GxEPD_BLACK;
    epd.drawRect(x, y, 22, 12, c);
    epd.fillRect(x + 22, y + 3, 2, 6, c);
    int w = (pct < 0 ? 0 : pct > 100 ? 100 : pct) * 18 / 100;
    if (w > 0) epd.fillRect(x + 2, y + 2, w, 8, c);
}

void line(int y, const String& text, uint16_t color = GxEPD_BLACK) {
    epd.setTextColor(color);
    epd.setCursor(4, y);
    epd.print(text);
}

void render() {
    String ip = WiFi.isConnected() ? WiFi.localIP().toString() : String();
    String ssid = cfg.ssid.length() > 20 ? cfg.ssid.substring(0, 20) : cfg.ssid;
    Status::Mode m = Status::mode();
    int bars = wifiBars();
    char tbuf[8] = "";
    time_t now = time(nullptr);
    if (now > 1700000000) { struct tm lt; localtime_r(&now, &lt); strftime(tbuf, sizeof tbuf, "%H:%M", &lt); }

    epd.setRotation(1);                          // landscape, 212x104
    epd.setFullWindow();
    epd.firstPage();
    do {
        epd.fillScreen(GxEPD_WHITE);
        epd.setFont(&FreeSansBold12pt7b);
        line(19, "LXModem");
        drawBars(184, 18, bars);
        if (Battery::present()) drawBattery(154, 5, Battery::percent(), Battery::low());
        epd.drawFastHLine(0, 24, 212, GxEPD_BLACK);

        epd.setFont(&FreeSans9pt7b);
        if (ip.length()) { line(42, ip); line(60, ssid); }
        else { line(42, "No Wi-Fi", GxEPD_RED); line(60, ssid.length() ? ssid : String("AT*WIFI=...")); }

        line(78, String("Mode: ") + Status::modeName(m), m == Status::IDLE ? GxEPD_BLACK : GxEPD_RED);

        if (Battery::present()) {
            int v = Battery::millivolts();
            char bb[32];
            snprintf(bb, sizeof bb, "Bat. %d%%  %d.%02d V", Battery::percent(), v / 1000, (v % 1000) / 10);
            line(98, bb, Battery::low() ? GxEPD_RED : GxEPD_BLACK);
        }
        if (tbuf[0]) { epd.setTextColor(GxEPD_BLACK); epd.setCursor(164, 98); epd.print(tbuf); }
    } while (epd.nextPage());
    epd.hibernate();                             // panel powered off - the image stays
}

void task(void*) {
    vTaskDelay(pdMS_TO_TICKS(3000));
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        // first refresh: after Wi-Fi connects or 20 s after boot
        if (!lastRefresh && !WiFi.isConnected() && millis() < 20000) continue;
        String sig = signature();
        bool changed = sig != drawnSig;
        bool allowed = !lastRefresh || millis() - lastRefresh >= EPD_MIN_INTERVAL_S * 1000UL;
        pending = changed;
        if (!forceReq && !(changed && allowed)) continue;
        forceReq = false;
        xSemaphoreTake(mtx, portMAX_DELAY);
        render();
        xSemaphoreGive(mtx);
        drawnSig = sig;
        pending = false;
        lastRefresh = millis();
        refreshCount++;
    }
}
}

namespace Display {

void begin() {
    mtx = xSemaphoreCreateMutex();
    SPI.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI, -1);
    epd.init(0);                                 // 0 = no diagnostic messages on Serial
    started = true;
    xTaskCreatePinnedToCore(task, "epd", 6144, nullptr, 1, nullptr, 0);
}

void requestRefresh() { forceReq = true; }

void drawMessageNow(const char* title, const char* msg) {
    if (!started) return;
    xSemaphoreTake(mtx, portMAX_DELAY);
    epd.setRotation(1);
    epd.setFullWindow();
    epd.firstPage();
    do {
        epd.fillScreen(GxEPD_WHITE);
        epd.setFont(&FreeSansBold9pt7b);
        epd.setTextColor(GxEPD_RED);
        epd.setCursor(4, 40);
        epd.print(title);
        epd.setFont(&FreeSans9pt7b);
        epd.setTextColor(GxEPD_BLACK);
        epd.setCursor(4, 70);
        epd.print(msg);
    } while (epd.nextPage());
    epd.hibernate();
    xSemaphoreGive(mtx);
}

void printStatus(Print& p) {
    if (!lastRefresh) { p.print("Display: not refreshed yet\r\n"); return; }
    uint32_t ago = (millis() - lastRefresh) / 1000;
    p.printf("Display: %lu refreshes, last %lus ago%s\r\n", (unsigned long)refreshCount,
             (unsigned long)ago, pending ? ", change pending" : "");
}

SemaphoreHandle_t spiMutex() { return mtx; }
}
