# Test der Sicherheitsschicht (lib/Vehicle)

Reine Logik ohne Arduino, läuft am PC. Prüft die Regeln aus `docs/schnittstelle.md` (Grundregeln, Abschnitt 5 und 9) und `CLAUDE.md`
(Sicherheitsregeln): nicht scharf nach dem Start, ohne Fahrgebiet kein Scharfschalten, NOT-AUS, Verfall der Befehle, Fernsteuerung nur in
MANUAL, Funkverlust, Verbindungsverlust zum Dashboard, Werkstattmodus.

```powershell
cd firmware/TESTS/vehicle_test
g++ -std=c++17 -Wall -Wextra -I ../../firmware/lib/Vehicle test_vehicle.cpp ../../firmware/lib/Vehicle/Vehicle.cpp -o test_vehicle.exe
./test_vehicle.exe
```

Ausgabe am Ende: «59 Prüfungen, 0 Fehler». Ein Fehler beendet das Programm mit Exit-Code 1.
Nach Änderungen an `Vehicle.cpp` immer laufen lassen. Neue Regel in der Schnittstelle: zuerst hier einen Test dazu schreiben.
