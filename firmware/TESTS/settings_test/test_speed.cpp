// Test des Tempo-Filters am PC. Aufruf siehe README.md.
#include "SpeedFilter.h"
#include <cstdio>
#include <cmath>
static int fails = 0, total = 0;
#define CHECK(c) do { total++; if (!(c)) { fails++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)

// laesst den Filter n Sekunden mit 5 Hz laufen, gibt das letzte Tempo zurueck
static float run(SpeedFilter& f, uint32_t& t, float secs, bool fix, float gps, int sats, float hdop, float gas, float gyro, float acc) {
    int n = (int)(secs * 5);
    for (int i = 0; i < n; i++) { t += 200; f.update(t, fix, gps, sats, hdop, gas, gyro, acc); }
    return f.kmh();
}

int main() {
    uint32_t t = 0;
    {   // Boot steht, GPS rauscht mit 0,5 bis 0,9 km/h, IMU ruhig, kein Gas -> 0
        SpeedFilter f;
        float v = 0;
        for (int i = 0; i < 40; i++) { t += 200; f.update(t, true, 0.5f + 0.4f * (i % 2), 9, 1.0f, 0, 0.8f, 1.005f); v = f.kmh(); }
        CHECK(f.valid() && f.quiet() && f.still());
        CHECK(v == 0.0f);
    }
    {   // Boot faehrt 8 km/h, Gas 40 %: kein Stillstand, Tempo folgt dem GPS
        SpeedFilter f; t = 0;
        float v = run(f, t, 6, true, 8.0f, 10, 0.9f, 40, 2.0f, 1.01f);
        CHECK(!f.still());
        CHECK(std::fabs(v - 8.0f) < 0.2f);
    }
    {   // Anfahren: Sprung von 0 auf 6 km/h, nach 0,6 s etwa 63 % (Tiefpass), nach 3 s fast voll
        SpeedFilter f; t = 0;
        run(f, t, 4, true, 0.4f, 9, 1.0f, 0, 0.5f, 1.0f);
        float v1 = run(f, t, 1, true, 6.0f, 9, 1.0f, 30, 0.5f, 1.0f);
        float v2 = run(f, t, 3, true, 6.0f, 9, 1.0f, 30, 0.5f, 1.0f);
        CHECK(v1 > 2.0f && v1 < 5.5f);
        CHECK(v2 > 5.5f);
    }
    {   // IMU unruhig (Wellen, Schuetteln): kein Stillstand, auch ohne Gas
        SpeedFilter f; t = 0;
        float v = run(f, t, 6, true, 0.8f, 9, 1.0f, 0, 12.0f, 1.0f);
        CHECK(!f.quiet() && !f.still());
        CHECK(v > 0.5f);
    }
    {   // Beschleunigungs-Schwankung hoch (Vibration), Gyro ruhig: nicht ruhig
        SpeedFilter f; t = 0;
        run(f, t, 6, true, 0.8f, 9, 1.0f, 0, 0.5f, 1.15f);
        CHECK(!f.quiet() && !f.still());
    }
    {   // Gas anliegt (Motor laeuft, Boot noch ruhig): kein Stillstand
        SpeedFilter f; t = 0;
        run(f, t, 6, true, 0.8f, 9, 1.0f, 10, 0.5f, 1.0f);
        CHECK(!f.still());
    }
    {   // Treiben mit 3 km/h ohne Gas, IMU ruhig: nicht auf 0 (ueber der Stillstandsgrenze)
        SpeedFilter f; t = 0;
        float v = run(f, t, 6, true, 3.0f, 9, 1.0f, 0, 0.5f, 1.0f);
        CHECK(!f.still() && v > 2.5f);
    }
    {   // Schlechter Empfang, 0,8 km/h, IMU unruhig: Totzone greift
        SpeedFilter f; t = 0;
        float v = run(f, t, 4, true, 0.8f, 4, 3.0f, 0, 10.0f, 1.0f);
        CHECK(v < 0.05f);
    }
    {   // Schlechter Empfang, aber echtes Tempo 5 km/h: bleibt
        SpeedFilter f; t = 0;
        float v = run(f, t, 4, true, 5.0f, 4, 3.0f, 30, 3.0f, 1.0f);
        CHECK(v > 4.5f);
    }
    {   // Kein Fix: nicht gueltig
        SpeedFilter f; t = 0;
        run(f, t, 2, false, 0.0f, 0, 99.0f, 0, 0.5f, 1.0f);
        CHECK(!f.valid());
        run(f, t, 2, true, 0.5f, 9, 1.0f, 0, 0.5f, 1.0f);
        CHECK(f.valid());
    }
    {   // Stillstand nur nach der Wartezeit (1,5 s), nicht sofort
        SpeedFilter f; t = 0;
        run(f, t, 0.6f, true, 0.6f, 9, 1.0f, 0, 0.5f, 1.0f);
        CHECK(!f.still());
        run(f, t, 2.0f, true, 0.6f, 9, 1.0f, 0, 0.5f, 1.0f);
        CHECK(f.still());
    }
    {   // Hysterese: Rauschspitze 1,6 km/h im Stillstand beendet ihn nicht; echtes Tempo 4 km/h schon
        SpeedFilter f; t = 0;
        run(f, t, 3, true, 0.4f, 9, 1.0f, 0, 0.5f, 1.0f);
        CHECK(f.still());
        run(f, t, 0.4f, true, 1.6f, 9, 1.0f, 0, 0.5f, 1.0f);
        CHECK(f.still());
        run(f, t, 1.0f, true, 4.0f, 9, 1.0f, 0, 0.5f, 1.0f);
        CHECK(!f.still());
    }
    printf("%d Pruefungen, %d Fehler\n", total, fails);
    return fails ? 1 : 0;
}
