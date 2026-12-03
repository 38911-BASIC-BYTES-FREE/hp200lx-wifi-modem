#pragma once

// Status LED (IO21):
//  - no Wi-Fi:            blinking 1 Hz
//  - ready:              short flash every 3 s
//  - connection / SLIP:  on, briefly off while data is transferred
//  - low battery:        double flash every 2 s (replaces the above when idle)
namespace Led {
void begin();
void loop();
}
