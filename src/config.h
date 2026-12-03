#pragma once
// LXModem - hardware configuration and build-time constants.
// Waveshare ESP32 One (ESP32-D0WDQ6-V3, 4 MB flash, 8 MB PSRAM), Raspberry Pi style 40-pin header.
// Used by the board: IO12-15 (SPI bus / SD card), IO25/26/32/33 (microphone),
// IO21 (LED). Strapping pins: IO0, IO2, IO5, IO12, IO15.

#define FW_NAME     "LXModem"
#define FW_VERSION  "0.3.1"

// --- UART to the HP 200LX (through a MAX3232 adapter) ---
#define PIN_LX_TX   22      // header pin 26 -> MAX3232 T1IN  -> RxD on the HP
#define PIN_LX_RX   27      // header pin 7  <- MAX3232 R1OUT <- TxD from the HP
#define PIN_LX_RTS  18      // pin 3 (optional; AT*FLOW=1 needs both RTS and CTS)
#define PIN_LX_CTS  23      // pin 5 (optional)
#define PIN_LX_DCD  -1      // optional: DCD output (active = low level on the TTL side)
#define PIN_LX_DTR  -1      // optional: DTR input (DTR drop = hang up)

// --- SPI bus (e-Paper, SD card) ---
#define PIN_SPI_SCK   14    // pin 23
#define PIN_SPI_MOSI  13    // pin 19
#define PIN_SPI_MISO  12    // pin 21
#define PIN_SD_CS     15    // pin 13 (CS2), confirmed with AT*SDTEST

// --- 2.13" e-Paper HAT (B), panel WFT0213CZ16 / GDEW0213Z16, 212x104, black/red ---
#define PIN_EPD_CS    5     // pin 24
#define PIN_EPD_DC    0     // pin 22
#define PIN_EPD_RST   19    // pin 11
#define PIN_EPD_BUSY  4     // pin 18
#define EPD_MIN_INTERVAL_S  180     // manufacturer: refresh no more often than every 150-180 s

// --- Status LED ---
#define PIN_LED       21    // on-board LED (pin 33)
#define LED_ON_LEVEL  HIGH

// --- Battery measurement: 100k/100k divider from VBAT to IO35 (pin 31) ---
#define PIN_BAT_ADC   35    // -1 = no divider fitted
#define BAT_DIVIDER   2.0f  // (R1+R2)/R2
#define BAT_LOW_PCT   15    // warning
#define BAT_CRIT_MV   3300  // below: message on the display and deep sleep

#define DEFAULT_BAUD    38400   // AT*BAUD=n changes and saves it
#define USB_BAUD        115200  // USB console (same AT commands)

// --- SLIP / NAT ---
#define SLIP_DEFAULT_LOCAL  "10.77.0.1"   // ESP32 address on the SLIP side
#define SLIP_DEFAULT_PEER   "10.77.0.2"   // HP 200LX address
#define SLIP_MTU            1006          // classic SLIP MTU (set the same in mTCP)
#define SLIP_PKT_MAX        1500          // largest accepted packet
#define NAT_PORT_MIN        30000         // NAT ports (outside the lwIP range 49152-65535)
#define NAT_PORT_MAX        39999
#define NAT_TABLE_SIZE      64

// --- Services on the SLIP side ---
#define MAX_GATEWAYS        8
#define MAX_PHONEBOOK       10
#define MAX_RELAYS          4             // concurrent gateway/proxy connections
#define DEFAULT_PROXY_PORT  8080
