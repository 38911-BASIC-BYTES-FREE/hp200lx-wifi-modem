#pragma once
#include <Arduino.h>

// Battery voltage measurement through a divider on an ADC input (PIN_BAT_ADC in config.h).
namespace Battery {
void begin();
void loop();            // call from the main loop; measures every 5 s
bool present();         // measurement configured and giving sensible values
int  millivolts();
int  percent();         // approximation from the Li-ion discharge curve
bool low();             // below BAT_LOW_PCT
int  rawMillivolts();   // without correction
void calibrate(int realMv);   // AT*BATCAL=<multimeter voltage in mV>
}
