# nav_test

Test der Navigation (`firmware/firmware/lib/Nav`) am PC, ohne ESP: Fahrgebiet (Prüfung, Hysterese, Weg um Ecken), Mission (Schleife, Runden, Warten, Licht), Umweg, Return Home, Verlassen des Gebiets, Startbedingungen, Führung.

```bash
g++ -std=c++17 -Wall -Wextra -I ../../firmware/lib/Nav test_nav.cpp ../../firmware/lib/Nav/Fence.cpp ../../firmware/lib/Nav/Navigator.cpp -o test_nav.exe && ./test_nav.exe
```

Die Fahrt wird mit einem einfachen Bootsmodell simuliert (wie die Simulation im Dashboard). Das ist **keine** Aussage über das echte Boot.
