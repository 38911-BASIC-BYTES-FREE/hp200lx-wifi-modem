#include "battery.h"
#include "config.h"
#include "display.h"
#include "settings.h"
#include "esp_sleep.h"

namespace {
int mv = 0;
int rawMv = 0;          // voltage before AT*BATCAL correction
int pct = -1;
uint32_t lastSample = 0;
uint8_t critCount = 0;

// Li-ion cell resting voltage -> percent (approximation).
const int16_t CURVE[][2] = {
    {4200, 100}, {4150, 95}, {4110, 90}, {4080, 85}, {4020, 80}, {3980, 70},
    {3950, 60},  {3910, 50}, {3870, 40}, {3850, 30}, {3840, 20}, {3820, 15},
    {3800, 10},  {3750, 5},  {3600, 0},
};

int toPercent(int v) {
    const int n = sizeof(CURVE) / sizeof(CURVE[0]);
    if (v >= CURVE[0][0]) return 100;
    for (int i = 1; i < n; i++) {
        if (v >= CURVE[i][0]) {
            int v0 = CURVE[i][0], v1 = CURVE[i - 1][0], p0 = CURVE[i][1], p1 = CURVE[i - 1][1];
            return p0 + (v - v0) * (p1 - p0) / (v1 - v0);
        }
    }
    return 0;
}

int sample() {
#if PIN_BAT_ADC >= 0
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(PIN_BAT_ADC);
    rawMv = (int)(sum / 16 * BAT_DIVIDER);
    return (int)(rawMv * cfg.batCal);
#else
    return 0;
#endif
}
}

namespace Battery {

void begin() {
#if PIN_BAT_ADC >= 0
    analogSetPinAttenuation(PIN_BAT_ADC, ADC_11db);
    mv = sample();
    pct = toPercent(mv);
#endif
}

void loop() {
#if PIN_BAT_ADC >= 0
    if (millis() - lastSample < 5000) return;
    lastSample = millis();
    int v = sample();
    mv = mv ? (mv * 3 + v) / 4 : v;          // smoothing
    pct = toPercent(mv);
    if (present() && mv < BAT_CRIT_MV) {
        if (++critCount >= 12) {              // 60 s below the threshold
            Display::drawMessageNow("BATTERY LOW", "Please recharge");
            esp_deep_sleep_start();            // no wake-up source - restarts on reset/power cycle
        }
    } else critCount = 0;
#endif
}

// Below ~2.5 V the reading means no divider or no battery.
int rawMillivolts() { return rawMv; }

void calibrate(int realMv) {
    if (rawMv > 0 && realMv > 2500 && realMv < 4500) {
        cfg.batCal = (float)realMv / rawMv;
        settingsSave();
        mv = realMv;
        pct = toPercent(mv);
    }
}

bool present() { return PIN_BAT_ADC >= 0 && mv > 2500; }
int  millivolts() { return mv; }
int  percent() { return present() ? pct : -1; }
bool low() { return present() && pct < BAT_LOW_PCT; }
}
