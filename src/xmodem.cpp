#include "xmodem.h"

namespace {
const uint8_t SOH = 0x01, STX = 0x02, EOT = 0x04, ACK = 0x06, NAK = 0x15, CAN = 0x18, SUB = 0x1A;

int readByte(Stream& io, uint32_t timeoutMs) {
    uint32_t t0 = millis();
    while (millis() - t0 < timeoutMs) {
        if (io.available()) return io.read();
        delay(1);
    }
    return -1;
}

void purge(Stream& io) {                 // discard leftovers until the line is quiet
    uint32_t t0 = millis();
    while (millis() - t0 < 300) { if (io.available()) { io.read(); t0 = millis(); } else delay(2); }
}

void cancel(Stream& io) {
    uint8_t c[] = {CAN, CAN, CAN, CAN, CAN};
    io.write(c, sizeof c);
}

uint16_t crc16(const uint8_t* d, size_t n) {
    uint16_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)d[i] << 8;
        for (int b = 0; b < 8; b++) crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    }
    return crc;
}
}

namespace Xmodem {

bool send(Stream& io, File& f, String& msg) {
    // wait for 'C' (CRC) or NAK (checksum) from the receiver - up to 60 s
    bool crc = false;
    uint32_t t0 = millis();
    for (;;) {
        int c = readByte(io, 1000);
        if (c == 'C') { crc = true; break; }
        if (c == NAK) { crc = false; break; }
        if (c == CAN) { msg = "cancelled by receiver"; return false; }
        if (millis() - t0 > 60000) { msg = "receiver not responding (60 s)"; return false; }
    }
    uint8_t blk = 1, data[128], pkt[3 + 128 + 2];
    uint32_t total = 0;
    for (;;) {
        int n = f.read(data, 128);
        if (n <= 0) break;
        if (n < 128) memset(data + n, SUB, 128 - n);
        pkt[0] = SOH; pkt[1] = blk; pkt[2] = 255 - blk;
        memcpy(pkt + 3, data, 128);
        size_t len = 131;
        if (crc) { uint16_t c = crc16(data, 128); pkt[len++] = c >> 8; pkt[len++] = c & 0xFF; }
        else { uint8_t s = 0; for (int i = 0; i < 128; i++) s += data[i]; pkt[len++] = s; }
        int tries = 0;
        for (;;) {
            io.write(pkt, len);
            int r = readByte(io, 10000);
            if (r == ACK) break;
            if (r == CAN) { r = readByte(io, 1000); if (r == CAN) { msg = "cancelled by receiver"; return false; } }
            if (++tries >= 10) { cancel(io); msg = "too many errors"; return false; }
        }
        blk++;
        total += n;
    }
    for (int tries = 0; tries < 10; tries++) {
        io.write(EOT);
        if (readByte(io, 5000) == ACK) { msg = String(total) + " bytes"; return true; }
    }
    msg = "no final acknowledgement";
    return false;
}

bool receive(Stream& io, File& f, String& msg) {
    bool crc = true;
    uint8_t expected = 1;
    static uint8_t buf[1024], last[1024];
    size_t lastLen = 0;
    uint32_t total = 0;
    int errors = 0, startTries = 0;
    bool started = false;

    for (;;) {
        if (!started) {                               // invitation: 'C' (CRC), after 4 attempts NAK (checksum)
            if (startTries >= 4) crc = false;
            io.write(crc ? (uint8_t)'C' : NAK);
            startTries++;
            if (startTries > 20) { cancel(io); msg = "sender did not start (60 s)"; return false; }
        }
        int h = readByte(io, started ? 10000 : 3000);
        if (h < 0) {
            if (!started) continue;
            if (++errors >= 10) { cancel(io); msg = "timeout"; return false; }
            io.write(NAK);
            continue;
        }
        if (h == EOT) {
            // last block: strip the SUB (0x1A) padding
            while (lastLen > 0 && last[lastLen - 1] == SUB) lastLen--;
            if (lastLen) { f.write(last, lastLen); total += lastLen; }
            io.write(ACK);
            msg = String(total) + " bytes";
            return true;
        }
        if (h == CAN) {
            if (readByte(io, 1000) == CAN) { msg = "cancelled by sender"; return false; }
            continue;
        }
        if (h != SOH && h != STX) continue;           // garbage before a block
        started = true;
        size_t size = h == STX ? 1024 : 128;
        int b1 = readByte(io, 2000), b2 = readByte(io, 2000);
        bool ok = b1 >= 0 && b2 >= 0 && (uint8_t)b1 == (uint8_t)(255 - b2);
        for (size_t i = 0; ok && i < size; i++) {
            int c = readByte(io, 2000);
            if (c < 0) ok = false; else buf[i] = c;
        }
        if (ok) {
            if (crc) {
                int c1 = readByte(io, 2000), c2 = readByte(io, 2000);
                ok = c1 >= 0 && c2 >= 0 && crc16(buf, size) == (uint16_t)((c1 << 8) | c2);
            } else {
                int s = readByte(io, 2000);
                uint8_t sum = 0; for (size_t i = 0; i < size; i++) sum += buf[i];
                ok = s >= 0 && (uint8_t)s == sum;
            }
        }
        if (!ok) {
            purge(io);
            if (++errors >= 10) { cancel(io); msg = "too many errors"; return false; }
            io.write(NAK);
            continue;
        }
        errors = 0;
        if ((uint8_t)b1 == expected) {
            if (lastLen) {                            // write the previous block (the last one waits for EOT)
                if (f.write(last, lastLen) != lastLen) { cancel(io); msg = "card write error"; return false; }
                total += lastLen;
            }
            memcpy(last, buf, size);
            lastLen = size;
            expected++;
            io.write(ACK);
        } else if ((uint8_t)b1 == (uint8_t)(expected - 1)) {
            io.write(ACK);                            // repeated block
        } else {
            cancel(io);
            msg = "block sequence error";
            return false;
        }
    }
}
}
