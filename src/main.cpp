// LXModem - Wi-Fi modem for the HP 200LX on an ESP32 (Waveshare ESP32 One)
//
// HP 200LX  <-RS-232->  MAX3232  <-UART2->  ESP32  <-Wi-Fi->  internet
//
// Operating modes:
//  1. AT modem (Hayes): Telnet, TLS, SSH - encryption is done by the ESP32.
//  2. SLIP: the HP running mTCP gets TCP/IP; the ESP32 does NAT and provides
//     TLS gateways, an HTTP->HTTPS proxy and a DNS forwarder.
// Configuration: AT commands from the HP or from the USB console (115200 bps).

#include <Arduino.h>
#include <WiFi.h>
#include "driver/uart.h"
#include "libssh_esp32.h"
#include "config.h"
#include "settings.h"
#include "modem.h"
#include "slipnet.h"
#include "services.h"
#include "display.h"
#include "battery.h"
#include "led.h"
#include "storage.h"
#include "webfiles.h"

static Modem modemLX(Serial2, true);
static Modem modemUSB(Serial, false);

void applyLxSerial() {
    Serial2.updateBaudRate(cfg.baud);
    if (cfg.flow && PIN_LX_RTS >= 0 && PIN_LX_CTS >= 0) {
        uart_set_pin(UART_NUM_2, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, PIN_LX_RTS, PIN_LX_CTS);
        uart_set_hw_flow_ctrl(UART_NUM_2, UART_HW_FLOWCTRL_CTS_RTS, 100);
    } else {
        uart_set_hw_flow_ctrl(UART_NUM_2, UART_HW_FLOWCTRL_DISABLE, 0);
    }
}

void wifiConnect() {
    WiFi.disconnect();
    if (cfg.ssid.length()) WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
}

void setup() {
    Serial.begin(USB_BAUD);
    settingsLoad();

    Serial2.setRxBufferSize(4096);
    Serial2.begin(cfg.baud, SERIAL_8N1, PIN_LX_RX, PIN_LX_TX);
    applyLxSerial();

    libssh_begin();

    WiFi.setHostname("lxmodem");
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(false);                // lower latency (at the cost of power)
    wifiConnect();
    // clock (certificate dates) + Polish time zone for the display and AT*STATUS
    configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");

    if (!SlipNet::begin()) Serial.println("Error: cannot create SLIP interface");
    Services::begin();

    Led::begin();
    Battery::begin();
    Display::begin();
    Storage::begin();
    WebFiles::begin();

    modemLX.begin();
    modemUSB.begin();
}

void loop() {
    SlipNet::poll();
    Led::loop();
    Battery::loop();
    modemLX.loop();
    modemUSB.loop();
    delay(1);
}
