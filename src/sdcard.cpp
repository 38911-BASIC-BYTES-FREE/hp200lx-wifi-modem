#include "sdcard.h"
#include "config.h"
#include "display.h"
#include <SPI.h>
#include <SD.h>
#include <SD_MMC.h>

namespace {
const char* typeName(uint8_t t) {
    switch (t) {
    case CARD_MMC:  return "MMC";
    case CARD_SD:   return "SD";
    case CARD_SDHC: return "SDHC/SDXC";
    default:        return "unknown";
    }
}

template <typename FS_T>
void listRoot(FS_T& fs, Print& p) {
    File root = fs.open("/");
    if (!root) { p.print("  (cannot open directory)\r\n"); return; }
    int n = 0;
    File f = root.openNextFile();
    while (f && n < 8) {
        p.printf("  %-24s %s%lu\r\n", f.name(), f.isDirectory() ? "<DIR> " : "", (unsigned long)f.size());
        f = root.openNextFile();
        n++;
    }
    if (!n) p.print("  (empty)\r\n");
}
}

namespace SdCard {

void test(Print& p) {
    SemaphoreHandle_t m = Display::spiMutex();
    if (m) xSemaphoreTake(m, portMAX_DELAY);       // the display must not use SPI now

    p.printf("SPI mode (SCK %d, MOSI %d, MISO %d, CS %d): ", PIN_SPI_SCK, PIN_SPI_MOSI, PIN_SPI_MISO, PIN_SD_CS);
    bool spiOk = SD.begin(PIN_SD_CS, SPI, 4000000, "/sd", 5, false);
    if (spiOk && SD.cardType() != CARD_NONE) {
        p.printf("OK, %s, %llu MB\r\n", typeName(SD.cardType()), SD.cardSize() / (1024ULL * 1024ULL));
        listRoot(SD, p);
        SD.end();
    } else {
        if (spiOk) SD.end();
        spiOk = false;
        p.print("no response\r\n");
        p.print("SDMMC 1-bit (CLK 14, CMD 15, D0 2): ");
        SPI.end();
        bool mmcOk = SD_MMC.begin("/sdcard", true);
        if (mmcOk && SD_MMC.cardType() != CARD_NONE) {
            p.printf("OK, %s, %llu MB\r\n", typeName(SD_MMC.cardType()), SD_MMC.cardSize() / (1024ULL * 1024ULL));
            listRoot(SD_MMC, p);
        } else {
            p.print("no response\r\n");
            p.print("Check that a card is inserted (FAT32).\r\n");
        }
        if (mmcOk) SD_MMC.end();
        SPI.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI, -1);   // restore the bus for the display
    }

    if (m) xSemaphoreGive(m);
}
}
