# settings_test

Test von INI-Leser, Parametern (Grenzen, Pumpen-Hysterese) und Pumpenregel am PC, ohne ESP.

```bash
g++ -std=c++17 -Wall -Wextra -I ../../firmware/lib/Settings test_settings.cpp ../../firmware/lib/Settings/IniFile.cpp ../../firmware/lib/Settings/Params.cpp -o test_settings.exe && ./test_settings.exe
```

Tempo-Filter (`lib/Speed`):

```bash
g++ -std=c++17 -Wall -Wextra -I ../../firmware/lib/Speed test_speed.cpp ../../firmware/lib/Speed/SpeedFilter.cpp -o test_speed.exe && ./test_speed.exe
```

Nicht geprüft: `SdStore` (braucht die Karte am Boot).
