# Hand-Stabilisator

Ein eigenes kleines Programm, das die Handerkennung des Ultraleap-Sensors gleichmäßiger macht. Es gehört zu
keinem anderen Programm und verändert keines. Es greift weder auf iRacing zu noch wird etwas installiert.

## Benutzen

1. `Hand-Stabilisator.exe` starten, bevor du iRacing startest.
2. Auswählen, wo der Sensor sitzt, und „Hände halten ein Lenkrad“ eingeschaltet lassen.
3. Das Fenster während der Fahrt offen lassen, minimiert genügt.

Das Fenster zeigt für jede Hand, wie oft der Sensor sie in den letzten 30 Sekunden gemessen hat, wie oft das
Programm eine Lücke gefüllt hat und wie oft sie ganz fehlte. Dasselbe steht in
`%LOCALAPPDATA%\Hand-Stabilisator\protokoll.txt`.

## Was es tut

**Ultraleap einstellen.** Es bittet den Ultraleap-Dienst um das Verfahren für Hände, die etwas festhalten, und
um hohe Genauigkeit. Der Dienst berücksichtigt die Wünsche aller verbundenen Programme. Deshalb kann das auch
Programmen helfen, die den Stabilisator gar nicht kennen. Das Verfahren für haltende Hände gibt es nur mit
Ultraleap Hyperion. Der Dienst verspricht nicht, jeden Wunsch zu erfüllen.

**Hände beruhigen.** Das gilt nur für Programme, die ihre Hände hier abholen (siehe unten):

- Zittern verschwindet, schnelle Bewegungen hängen trotzdem nicht nach.
- Fehlt eine Hand, während beide das Lenkrad halten, führt die andere sie bis zu 1,5 Sekunden lang mit, auch beim
  Lenken und wenn sich der Kopf dreht. Eine freie Hand läuft 0,2 Sekunden weiter.
- Sind Finger oder Handfläche falsch erkannt, folgt die Hand dem Unterarm und behält ihre Haltung.
- Kurze Verwechslungen von links und rechts und Sprünge werden übergangen.

Einen Unterarm ganz ohne Hand meldet Ultraleap nicht. Sieht der Sensor länger nichts, fehlt die Hand auch hier.

## Für Entwickler

Die Schnittstelle ist die Datei `hand_stream.h`. Sie braucht nichts außer Windows:

```cpp
#include "hand_stream.h"

hand_stream::Reader stabil;      // einmal anlegen und behalten

hand_stream::Data data;
if (stabil.read(10.0f, data)) {  // Hände in 10 ms
    // data.hands[0] links, data.hands[1] rechts; source == kMissing: fehlt
} else {
    // Der Stabilisator läuft nicht: wie bisher LeapC verwenden
}
```

- Meter statt Millimeter, sonst dieselben Achsen wie LeapC, also aus Sicht des Sensors.
- `read` rechnet die Hände auf den gewünschten Zeitpunkt vor und wartet auf nichts.
- Ein Programm, das auf dem VR-Assistenten ab 0.12.0 aufbaut, kann das schon: siehe `LeapSource::sample` in
  `src/win/leap_source.cpp`. In älteren Fassungen gehört der Aufruf an den Anfang dieser Funktion.
- `source` sagt, woher eine Hand stammt. Zum Kalibrieren nur `kMeasured` verwenden.
