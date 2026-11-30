#include "SdStore.h"
#include <SPI.h>
#include <SD.h>

static SPIClass sdSpi(HSPI);
static const char* INI_PATH = "/mfos.ini";
static const char* TMP_PATH = "/mfos.tmp";

bool SdStore::begin(int sclk, int miso, int mosi, int cs) {
    sdSpi.begin(sclk, miso, mosi, cs);
    ready_ = SD.begin(cs, sdSpi, 4000000);
    if (ready_ && SD.cardType() == CARD_NONE) ready_ = false;
    return ready_;
}

uint64_t SdStore::sizeMB() const { return ready_ ? SD.cardSize() / (1024ULL * 1024ULL) : 0; }

bool SdStore::load(IniFile& ini) {
    if (!ready_) return false;
    File f = SD.open(INI_PATH, FILE_READ);
    if (!f) return false;
    std::string text;
    if (f.size() > 16384) { f.close(); return false; }     // eine Einstellungsdatei ist klein; alles andere ist falsch
    while (f.available()) text += (char)f.read();
    f.close();
    ini.parse(text);
    return true;
}

bool SdStore::save(const IniFile& ini) {
    if (!ready_) return false;
    std::string text = ini.serialize();
    File f = SD.open(TMP_PATH, FILE_WRITE);
    if (!f) return false;
    size_t w = f.write((const uint8_t*)text.data(), text.size());
    f.close();
    if (w != text.size()) { SD.remove(TMP_PATH); return false; }
    SD.remove(INI_PATH);
    if (!SD.rename(TMP_PATH, INI_PATH)) return false;       // Die Zwischendatei bleibt, falls das hier scheitert
    return true;
}
