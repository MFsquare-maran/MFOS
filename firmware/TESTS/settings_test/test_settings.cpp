// Test der Einstellungen (INI, Parameter, Pumpenregel) am PC. Aufruf siehe README.md.
#include "IniFile.h"
#include "Params.h"
#include <cstdio>
#include <cmath>
static int fails = 0, total = 0;
#define CHECK(c) do { total++; if (!(c)) { fails++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
int main() {
    IniFile a;
    int bad = a.parse("; Kommentar\r\n[Params]\r\npumpOn = 45\r\nPumpOff=38 \r\nmuell\r\n[wifi]\r\nssid = \"Mein Netz\"\r\nname=x\r\n[offsets]\r\nntc=-0.495\r\n");
    CHECK(bad == 1);
    CHECK(a.getNum("params.pumpon", 0) == 45);
    CHECK(a.get("wifi.ssid") == "Mein Netz");
    CHECK(fabs(a.getNum("offsets.ntc", 0) + 0.495) < 1e-9);
    CHECK(a.getNum("offsets.fehlt", 7) == 7);
    a.set("wifi.name", "y");
    IniFile b; b.parse(a.serialize());
    CHECK(b.get("wifi.name") == "y" && b.size() == a.size());
    CHECK(IniFile().parse("a=1\n") == 1);                 // Eintrag ohne Abschnitt
    IniFile c; c.parse("[params]\npumpOn=abc\n");
    CHECK(c.getNum("params.pumpon", 9) == 9);

    Params p;
    CHECK(p.get("pumpOn") == 40 && p.get("pumpOff") == 33);
    CHECK(p.set("pumpOn", 50));
    CHECK(!p.set("pumpOn", 95));                          // ausserhalb
    CHECK(!p.set("pumpOff", 49));                         // Hysterese zu klein
    CHECK(p.set("pumpOff", 45));
    CHECK(!p.set("pumpOn", 46));                          // Abstand unter 2 °C
    CHECK(!p.set("gibtsnicht", 1));
    CHECK(!p.set("maxThrottle", NAN));
    CHECK(p.get("pumpOn") == 50 && p.get("pumpOff") == 45);
    IniFile out; p.saveTo(out);
    Params q; q.loadFrom(out);
    CHECK(q.get("pumpOn") == 50 && q.get("pumpOff") == 45 && q.get("maxThrottle") == 70);
    IniFile evil; evil.parse("[params]\npumpOn=30\npumpOff=40\nmaxThrottle=500\ncruiseSpeed=8\n");
    Params r; r.loadFrom(evil);
    CHECK(r.get("pumpOn") == 40 && r.get("pumpOff") == 33);   // ungültiges Paar abgelehnt
    CHECK(r.get("maxThrottle") == 70 && r.get("cruiseSpeed") == 8);

    CHECK(pumpAutoWanted(41, false, false, 40, 33));
    CHECK(!pumpAutoWanted(36, false, false, 40, 33));
    CHECK(pumpAutoWanted(36, true, false, 40, 33));       // Hysterese hält
    CHECK(!pumpAutoWanted(32, true, false, 40, 33));
    CHECK(pumpAutoWanted(NAN, false, true, 40, 33));      // Fühler ungültig, Motor läuft: Pumpe an
    CHECK(!pumpAutoWanted(NAN, true, false, 40, 33));
    CHECK(pumpAutoWanted(-127, false, true, 40, 33));
    printf("%d Pruefungen, %d Fehler\n", total, fails);
    return fails ? 1 : 0;
}
