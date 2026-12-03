# LXModem – Wi-Fi modem for the HP 200LX

Firmware for the **Waveshare ESP32 One**. The board emulates a Hayes modem on the HP 200LX serial port and gives the palmtop internet access over Wi-Fi. All encryption (TLS, SSH) is done by the ESP32, so the HP only sees plain text on the local cable.

```
HP 200LX ──RS-232── MAX3232 ──UART2── ESP32 One ──Wi-Fi── internet
```

## Features

| Mode | What it gives you |
|---|---|
| **AT modem** | `ATDT host` (Telnet), `ATDT ssh://user@host` (SSH), `ATDT tls://…`, `ATDT telnets://…`, `ATDT raw://…`. Works with Datacomm or any DOS terminal. |
| **SLIP + NAT** | The HP running mTCP (FTP, IRC, HTGET, Telnet…) gets real TCP/IP. The ESP32 does address translation (NAT for TCP, UDP and ping). |
| **TLS gateways** | On the ESP32 SLIP address, plain POP3, SMTP and IRC are relayed to servers over TLS (e.g. POP3 :110 → pop.gmail.com:995). |
| **HTTP proxy** | `10.77.0.1:8080` – a DOS browser asks over HTTP, the ESP32 fetches the page over HTTPS and rewrites `https://` links to `http://`. |
| **DNS** | `10.77.0.1:53` forwards queries to the DNS server of the Wi-Fi network. |
| **microSD card** | File transfer to/from the HP via XMODEM, downloads from the internet, file manager in a web browser. |
| **E-mail** | IMAP (e.g. Gmail): the ESP32 fetches and decodes messages and sends plain ASCII text to the HP. |
| **Status** | 2.13" e-Paper display, status LED, battery measurement. |

## Hardware

| Part | Notes |
|---|---|
| [HP 200LX](https://en.wikipedia.org/wiki/HP_200LX) palmtop | DOS 5.0 palmtop with a 10-pin serial port (RS-232 levels). |
| [Waveshare ESP32 One](https://www.waveshare.com/esp32-one.htm) ([wiki](https://www.waveshare.com/wiki/ESP32_One)) | ESP32-D0WDQ6-V3, 4 MB flash, 8 MB PSRAM, microSD slot, Li-ion charger, Raspberry Pi style 40-pin header. |
| [Waveshare 2.13inch e-Paper HAT (B)](https://www.waveshare.com/2.13inch-e-paper-hat-b.htm) | Red/black/white. This build uses the older 212×104 version (panel WFT0213CZ16 / GDEW0213Z16, driver `GxEPD2_213c`). The current 250×122 version needs a different GxEPD2 driver class in `src/display.cpp`. |
| MAX3232 RS-232 ↔ TTL module ([MAX3232 datasheet](https://www.ti.com/product/MAX3232)) | Any small MAX3232 board that works at 3.3 V. Converts the ±6 V RS-232 levels of the HP to 3.3 V logic. |
| 2 × 100 kΩ resistors | Battery voltage divider (see below). |
| Li-ion cell + power switch | Plugged into the battery connector of the ESP32 One. |
| microSD card | FAT32, up to 32 GB (optional). |

**HP 200LX connector.** The HP 200LX uses an unusual 10-pin connector with 2 mm pitch. Original HP cables (e.g. F1015A) are hard to find, so the plug for this build was made DIY from a piece of a **2.5" hard disk (IDE 44-pin, 2 mm pitch) connector**: a 2×5 section was cut out of the female header and wired to the MAX3232 module. The header fits the HP socket well enough to work; trim the plastic carefully and check the orientation (pin 1) before connecting. A similar home-made plug is described on [Hermocom](https://hermocom.com/8-cat-hplx/63-serplug).

**Enclosure.** There is no enclosure yet. It has not been designed so far and will be added to the repository later.

### HP 200LX serial port

![HP 200LX serial port pinout](docs/hp200lx-serial-port.svg)

| Pin | Signal | Direction (HP) | Used |
|---|---|---|---|
| 1 | DCD | in | – |
| 2 | RxD | in | **yes** |
| 3 | TxD | out | **yes** |
| 4 | DTR | out | optional (AT hang-up on DTR drop) |
| 5 | GND (signal ground) | – | **yes** |
| 6 | DSR | in | – |
| 7 | RTS | out | optional (flow control) |
| 8 | CTS | in | optional (flow control) |
| 9 | RI | in | – |
| 10 | shield / protective ground | – | do not connect to pin 5 |

The pin numbers match a PC DB-9 connector, so the HP is a DTE just like a PC. Pinout source: [Hermocom – HP 200LX serial cable](https://hermocom.com/60-hplx-rs232). The port is powered off by default to save the batteries; Datacomm turns it on, other programs may need `SERCTL /W`.

### HP 200LX ↔ MAX3232 ↔ ESP32 One

![MAX3232 wiring](docs/wiring-max3232.svg)

| HP 200LX | MAX3232 (RS-232 side) | MAX3232 (TTL side) | ESP32 One |
|---|---|---|---|
| pin 3 TxD | R1IN | R1OUT | IO27 (header pin 7) |
| pin 2 RxD | T1OUT | T1IN | IO22 (header pin 26) |
| pin 5 GND | GND | GND | GND (pin 6 or 9) |
| – | – | VCC | **3V3** (pin 1 or 17) |

Optional hardware flow control (`AT*FLOW=1`): HP pin 7 RTS → R2IN, R2OUT → IO23 (pin 5); IO18 (pin 3) → T2IN, T2OUT → HP pin 8 CTS.

**Important:** power the MAX3232 from **3.3 V**, not 5 V. The ESP32 inputs are not 5 V tolerant.

### Battery measurement

![Battery divider](docs/battery-divider.svg)

The ESP32 One has no battery voltage input of its own, so a divider of two 100 kΩ resistors is added: battery plus (on the board side of the power switch) → 100 kΩ → **header pin 31 (IO35)** → 100 kΩ → GND. The divider halves the voltage (4.2 V → 2.1 V), which is safely inside the ADC range, and draws only about 21 µA. IO35 is an input-only pin on ADC1, so it works together with Wi-Fi.

The firmware reads the pin with `analogReadMilliVolts()`, averages the readings, multiplies by 2 and converts the voltage to a percentage using a Li-ion discharge curve. Below 15 % the display shows a warning and the LED double-flashes; below 3.3 V for 60 s the ESP32 shows a message and goes to deep sleep to protect the cell. ADC readings can be off by a few percent, so calibrate once with a multimeter (USB disconnected):

```
AT*BAT?              battery voltage and level
AT*BATCAL=4012       voltage measured with a multimeter, in mV
AT*BATCAL=0          clear the calibration
```

On USB power without a battery the reading shows the charger voltage (about 4.2 V). Set `PIN_BAT_ADC` to `-1` in `src/config.h` if no divider is fitted.

### All pins

The Waveshare ESP32 One has a Raspberry Pi compatible 40-pin header. The e-Paper HAT plugs onto it; the MAX3232 module is soldered to the pins on the underside of the board.

| Function | GPIO | Header pin |
|---|---|---|
| TX to HP (MAX3232 T1IN) | IO22 | 26 |
| RX from HP (MAX3232 R1OUT) | IO27 | 7 |
| RTS / CTS (optional) | IO18 / IO23 | 3 / 5 |
| MAX3232 power | 3V3 / GND | 1 or 17 / 6 or 9 |
| e-Paper: DIN, CLK, CS, DC, RST, BUSY | IO13, IO14, IO5, IO0, IO19, IO4 | 19, 23, 24, 22, 11, 18 |
| microSD card (CS) | IO15 | 13 |
| Battery measurement (100k/100k divider) | IO35 | 31 |
| Status LED (on board) | IO21 | 33 |

### Display and LED

- The e-Paper display shows IP, network, operating mode, battery and time. A refresh takes about 15 s, so the display only changes when the state changes and no more often than every 3 minutes (manufacturer recommendation). The image stays when power is removed. `AT*EPD` forces a refresh.
- LED: blinking 1 Hz = no Wi-Fi, short flash every 3 s = ready, steady = connection or SLIP (briefly off on data), double flash = low battery.

## Building

1. Open the `LXModem` folder in VS Code with PlatformIO.
2. Build and upload the `esp32one` environment. On the first build PlatformIO downloads platform 6.12.0 and the LibSSH-ESP32 and GxEPD2 libraries.
3. Open the serial monitor (115200 bps). The USB console accepts the same AT commands as the HP port.

## First setup (from the USB console or the HP)

```
AT*WIFI="NetworkName","password"
AT*WIFI?
AT*BAUD=38400            (HP port speed; use the same in Datacomm)
AT*SSHKEYGEN             (optional: key for password-less login)
AT*PB=1,ssh://user@my-server.com
```

Settings are saved to flash immediately.

## AT modem on the HP

In Datacomm set port COM1 to the same speed, 8N1, terminal type VT100. Then:

```
ATDT bbs.example.com          Telnet (port 23)
ATDT ssh://user@server.com    SSH
ATDS1  or  ATDT1              phonebook entry 1 (AT*PB)
+++                           (with a 1 s pause before and after) back to command mode
ATO                           back online
ATH                           hang up
```

For SSH the ESP32 asks you to accept the server key and then asks for a password, or logs in with the key. The key fingerprint is remembered. If the server key changes, the connection is refused (protection against eavesdropping). `AT*SSHPUB` prints the public key for `~/.ssh/authorized_keys`; it is easiest to copy it from the USB console on a PC.

For `tls://` and `raw://` connections (POP3, SMTP, HTTP by hand) LXModem edits the line locally, echoes it and sends it with CR+LF when you press Enter. `AT*LINEMODE=0` makes these connections fully transparent.

## SLIP and mTCP

1. The HP needs a SLIP packet driver (e.g. **SLIPPER**) and **mTCP**.
2. Example `MTCP.CFG`:
   ```
   PACKETINT 0x60
   IPADDR 10.77.0.2
   NETMASK 255.255.255.0
   GATEWAY 10.77.0.1
   NAMESERVER 10.77.0.1
   MTU 1006
   HOSTNAME HP200LX
   ```
3. Load the driver, e.g. `SLIPPER COM1 BAUD=38400 VEC=60` (check the exact syntax in the SLIPPER documentation). You may also need to power the serial port with HP's `SERCTL /W` utility.
4. Start an mTCP program. LXModem **switches to SLIP mode by itself** when it receives the first packet (`AT*AUTOSLIP=1`, on by default). You can also do it manually: `ATDT SLIP` in a terminal.
5. Leaving SLIP: `+++` with pauses (e.g. from Datacomm) or restart the ESP32.

Do not use CSLIPPER: header compression (CSLIP) is not supported.

### Gateways and proxy

```
AT*GW?                                   list gateways, proxy and DNS
AT*GW=0,110,pop.gmail.com,995,1          POP3 on 10.77.0.1:110 -> POP3S
AT*GW=3,119,news.eternal-september.org,563,1
AT*GW=3                                  delete gateway 3
AT*PROXY=8080,1                          HTTP proxy fetching over HTTPS
AT*PROXY=0                               proxy off
```

In a mail program on the HP use server `10.77.0.1` and the gateway port. In a browser set the proxy to `10.77.0.1:8080`.

## microSD card

The card (FAT32, up to 32 GB) shares the SPI bus with the display (CS = IO15).

| Command | Action |
|---|---|
| `AT*SD?` | capacity and free space |
| `AT*DIR` / `AT*DIR=/MAIL` | list files |
| `AT*TYPE=/file.txt` | show a text file |
| `AT*DEL=/file`, `AT*MKDIR=/dir` | delete, create directory |
| `AT*SEND=/file` | card → HP: after the message, start an **XMODEM receive** in Datacomm |
| `AT*RECV=/file` | HP → card: after the message, start an **XMODEM send** in Datacomm |
| `AT*GET=https://url[,/file]` | download a file from the internet to the card (HTTPS with certificate verification) |

Long output (`AT*TYPE`, `AT*READ`, `AT*DIR`, `AT*MAIL`) stops after 22 lines: Space/Enter continues, `q`, Esc or Ctrl+C quits. `AT*PAGE=n` sets the page length, `AT*PAGE=0` disables paging.

XMODEM pads the last block with 0x1A characters; they are stripped when receiving to the card. Use 8.3 file names on the HP.

### Access from a PC (web)

`AT*WEBPASS="password"` enables a file manager in a web browser: `http://<IP from AT*STATUS>/`, user `lx`. You can browse, download, upload and delete files. `AT*WEBPASS=""` disables the server. The connection on the local network is not encrypted (plain HTTP).

## E-mail (IMAP, e.g. Gmail)

The ESP32 connects to the IMAP server over TLS by itself, decodes messages (MIME, base64, quoted-printable, HTML) and converts accented characters to ASCII.

```
AT*MAILUSER="address@gmail.com"
AT*MAILPASS="app password"      (Gmail: myaccount.google.com/apppasswords)
AT*MAIL          list the 15 latest messages (* = unread)
AT*MAIL=30       list the 30 latest
AT*READ=3        show message 3 from the list; marks it as read
```

Every message read is also saved to the card as `/MAIL/<number>.TXT`, from where it can be transferred to the HP with `AT*SEND`. Another IMAP server: `AT*MAILSRV=imap.server.com:993`. `AT*MAILDEBUG=1` shows the IMAP conversation (password masked). The password is stored in ESP32 memory unencrypted.

The built-in cc:Mail client of the HP 200LX cannot be used: it speaks the proprietary Lotus cc:Mail post-office protocol, not POP3/IMAP.

## Security

- TLS certificates are verified against a built-in list of trusted authorities (Mozilla + older root certificates still used by servers). Disable with `AT*TLSVERIFY=0` (not recommended).
- SSH host keys are remembered on first connection; a changed key blocks the connection.
- The services (gateways, proxy, DNS) listen only on the SLIP address. Traffic from the Wi-Fi network to the SLIP subnet is dropped, and NAT only lets in replies to connections opened by the HP.
- The Wi-Fi password, SSH key, mail password and web password are stored in NVS **unencrypted**. Anyone with physical access to the board can read them. Full protection would require enabling ESP32 flash encryption, which is irreversible, so it is not enabled here.

## All commands

`AT*HELP` prints a short list. The most important: `ATI`, `AT&V` (configuration), `AT*STATUS` (Wi-Fi, memory, battery, SLIP statistics, card, web), `AT*NAT?`, `AT*SCAN`, `AT*FLOW=0|1`, `AT*TERM=vt100`, `AT*SLIPIP=10.77.0.1,10.77.0.2`, `AT*DNS=0|1`, `AT*LINEMODE=0|1`, `AT*SSHKH?`, `AT*SSHKHDEL=host[:port]|ALL`, `AT*BAT?`, `AT*BATCAL=mV`, `AT*EPD` / `AT*EPD?`, `AT*SDTEST`, `AT*PAGE=n`, `AT*REBOOT`, `AT*FACTORY`.

## Refreshing the certificate list

```
python tools/gen_crt_bundle.py cacert.pem tools/legacy_roots.pem
```

`cacert.pem` (the Mozilla list) can be downloaded from https://curl.se/docs/caextract.html. `legacy_roots.pem` contains 13 older root certificates (e.g. DigiCert Global Root CA) that Mozilla removed in 2026 but which many servers still rely on.

## Project status

Version 0.3.1: English user interface and source comments. Version 0.3.0: microSD card (XMODEM, downloads, web) and IMAP mail. Version 0.2.0: e-Paper display, LED, battery measurement, new UART pins. Tested on hardware: Telnet, TLS and SSH from the HP 200LX, display, battery, card, downloads, web file manager, Gmail and XMODEM transfer to the HP. NAT logic (address and checksum rewriting) is tested on a PC. Not yet tested on hardware: XMODEM from the HP to the card, SLIP with mTCP, gateways, proxy.
