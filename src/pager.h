#pragma once
#include <Arduino.h>

// Paged output: after 'lines' lines waits for a key (Space/Enter = more, q/Esc/Ctrl+C = quit).
// Used by AT*TYPE, AT*READ, AT*DIR and AT*MAIL. lines = 0 disables pausing.
class Pager : public Print {
public:
    Pager(Stream& io, int lines) : io(io), lines(lines) {}
    bool aborted = false;

    size_t write(uint8_t c) override {
        if (aborted) return 1;
        io.write(c);
        if (c == '\n' && lines > 0 && ++count >= lines) prompt();
        else if (io.available()) {                   // a key pressed during output aborts it
            int k = io.peek();
            if (k == 'q' || k == 'Q' || k == 27 || k == 3) { io.read(); aborted = true; io.print("\r\n[aborted]\r\n"); }
        }
        return 1;
    }
    size_t write(const uint8_t* b, size_t n) override {
        for (size_t i = 0; i < n && !aborted; i++) write(b[i]);
        return n;
    }

private:
    Stream& io;
    int lines;
    int count = 0;

    void prompt() {
        count = 0;
        io.print("-- more: Space/Enter, q = quit --");
        uint32_t t0 = millis();
        int c = -1;
        while (millis() - t0 < 300000) {
            if (io.available()) { c = io.read(); break; }
            delay(5);
        }
        io.print("\r                                   \r");
        if (c < 0 || c == 'q' || c == 'Q' || c == 27 || c == 3) { aborted = true; io.print("[quit]\r\n"); }
    }
};
