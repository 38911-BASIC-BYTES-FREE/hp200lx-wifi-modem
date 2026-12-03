#pragma once
#include <Arduino.h>
#include "link.h"

// Hayes modem emulation on one serial port.
// The "LX" instance serves the HP 200LX (including SLIP mode), the "USB" instance the PC console.
class Modem {
public:
    Modem(HardwareSerial& port, bool isLX) : io(port), lx(isLX) {}
    void begin();
    void loop();

private:
    enum Mode { CMD, ONLINE, SLIP } mode = CMD;
    enum Rc { RC_OK = 0, RC_CONNECT = 1, RC_RING = 2, RC_NOCARRIER = 3, RC_ERROR = 4,
              RC_NODIALTONE = 6, RC_BUSY = 7, RC_NOANSWER = 8, RC_NONE = 99 };

    HardwareSerial& io;
    bool lx;
    Link* link = nullptr;
    bool slipSuspended = false;        // SLIP interrupted by +++ (ATO resumes)
    bool echo = true, verbose = true, quiet = false;
    uint8_t sreg[13] = {0, 0, 43, 13, 10, 8, 2, 50, 2, 6, 14, 95, 50};

    String line, lastCmd;
    // +++ detection
    uint32_t lastRx = 0, plusTime = 0;
    uint8_t plusCount = 0;
    // SLIP
    uint8_t slipBuf[1600];
    size_t slipLen = 0;
    bool slipEsc = false;
    bool lineMode = false;             // current connection: CR->CR+LF and local echo
    bool lastCR = false;
    String lineBuf;                    // line being edited (line mode)
    bool sniff = false;                // possibly receiving a SLIP frame in command mode
    bool cmdByteOrSlip(uint8_t c);     // true = byte consumed by SLIP detection

    void cmdChar(uint8_t c);
    void exec(String s);
    Rc extended(const String& s);
    void dial(String arg);
    void hangup();
    void respond(Rc rc);
    void out(const String& s) { io.print(s); io.print("\r\n"); }
    void connectMsg();
    void setDCD(bool on);

    bool escapeFeed(uint8_t c, uint8_t* pending, size_t& np);
    bool escapeDue();
    void onlineLoop();
    void slipLoop();
    void slipByte(uint8_t c);
    void slipSend(const uint8_t* p, size_t n);
    void startSlip();

    void printHelp();
    void printConfig();
    void printStatus();
};

// Hardware functions (main.cpp)
void applyLxSerial();      // sets speed and flow control of the HP port
void wifiConnect();
