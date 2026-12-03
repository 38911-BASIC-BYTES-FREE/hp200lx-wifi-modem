#include "status.h"

namespace {
volatile Status::Mode curMode = Status::IDLE;
volatile uint32_t lastAct = 0;
}

namespace Status {
void setMode(Mode m) { curMode = m; }
Mode mode() { return curMode; }
void activity() { lastAct = millis(); }
uint32_t lastActivity() { return lastAct; }

const char* modeName(Mode m) {
    switch (m) {
    case TELNET: return "Telnet";
    case RAW:    return "TCP";
    case TLS:    return "TLS";
    case SSH:    return "SSH";
    case SLIP:   return "SLIP";
    default:     return "ready";
    }
}
}
