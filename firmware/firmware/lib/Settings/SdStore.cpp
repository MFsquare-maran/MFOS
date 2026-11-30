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

bool SdStore::readText(const char* path, std::string& out, size_t maxBytes) {
    out.clear();
    if (!ready_) return false;
    if (!SD.exists(path)) return false;                  // fehlende Datei ist kein Fehler (und die SD-Bibliothek meldet sonst "does not exist")
    File f = SD.open(path, FILE_READ);
    if (!f) return false;
    if (f.size() > maxBytes) { f.close(); return false; }
    out.reserve(f.size());
    while (f.available()) out += (char)f.read();
    f.close();
    return true;
}

bool SdStore::writeText(const char* path, const std::string& text) {
    if (!ready_) return false;
    const char* TMP = "/.tmp";
    File f = SD.open(TMP, FILE_WRITE);
    if (!f) return false;
    size_t w = f.write((const uint8_t*)text.data(), text.size());
    f.close();
    if (w != text.size()) { SD.remove(TMP); return false; }
    if (SD.exists(path)) SD.remove(path);
    return SD.rename(TMP, path);
}

bool SdStore::removeFile(const char* path) { return ready_ && SD.exists(path) && SD.remove(path); }
bool SdStore::exists(const char* path) { return ready_ && SD.exists(path); }
bool SdStore::makeDir(const char* path) { return ready_ && (SD.exists(path) || SD.mkdir(path)); }

bool SdStore::listDir(const char* dir, std::vector<std::string>& names, size_t maxN) {
    names.clear();
    if (!ready_) return false;
    File d = SD.open(dir);
    if (!d || !d.isDirectory()) return false;
    for (File e = d.openNextFile(); e && names.size() < maxN; e = d.openNextFile()) {
        if (!e.isDirectory()) {
            std::string n = e.name();
            size_t s = n.find_last_of('/');
            names.push_back(s == std::string::npos ? n : n.substr(s + 1));
        }
        e.close();
    }
    d.close();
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
