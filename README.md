# VR-Assistent

Zeigt das iRacing-Hauptmenü in der Pimax Crystal und blendet im Rennen deine Hände in Rennhandschuhen ein, gemessen vom Ultraleap-Sensor. iRacing läuft dabei wie gewohnt im OpenXR-Modus über die Pimax-Laufzeit, ohne SteamVR.

- **Hauptmenü:** Sobald iRacing offen ist, erscheint sein Fenster als Leinwand in der Brille. Bedient wird es mit der normalen Maus, der Mauszeiger ist im Bild zu sehen.
- **Rennen:** Startet die Simulation, gibt das Programm die Brille frei. iRacing lädt dann eine kleine OpenXR-Layer, die den Sensor selbst ausliest und die Hände zeichnet. Garage, Optionen und Replay zeigt iRacing ohnehin selbst in der Brille.
- **Danach:** Nach dem Rennen kommt das Hauptmenü von allein zurück in die Brille. Dafür bleibt das Programm im Infobereich, greift im Rennen aber weder auf Brille noch Sensor zu.

## Stand der Erprobung

Der gesamte Ablauf ist mit nachgebauten Gegenstellen automatisch getestet. **An einer echten Crystal, einem echten Ultraleap-Sensor und dem echten iRacing wurde er noch nicht geprüft.**

## Wichtig: Anti-Cheat

Im Rennen wird `VrAssistentLayer.dll` in den iRacing-Prozess geladen. Das ist der offizielle OpenXR-Weg für Zusatzbilder. Die Datei hat aber keine Codesignatur, und viele Anti-Cheat-Systeme verlangen eine. Ob iRacing die DLL zulässt, ist ungeklärt.

- Beim ersten Mal **offline mit einer Testfahrt (Test Drive)** ausprobieren, nicht mit einem offiziellen Rennen.
- Startet iRacing nicht mehr in VR oder meldet sich der Anti-Cheat: im Programm unter „Hände“ auf **Layer entfernen** klicken. Danach ist alles wie vorher.
- Das Hauptmenü in der Brille braucht die Layer nicht und funktioniert unabhängig davon.
- Dauerhaft löst das nur eine Signatur mit einem gekauften Code-Signing-Zertifikat.

## Einrichten

Voraussetzungen: Windows 10 (ab Version 2004) oder 11, Pimax Play, die Ultraleap-Software „Hand Tracking“ (Gemini oder Hyperion).

1. In Pimax Play als OpenXR-Laufzeit **Pimax OpenXR** wählen, in iRacing als Anzeigemodus **OpenXR**.
2. Den Ordner `VR-Assistent` an einen festen Platz entpacken und `VR-Assistent.exe` starten. Windows warnt eventuell vor einem unbekannten Herausgeber: „Weitere Informationen“, dann „Trotzdem ausführen“.
3. iRacing öffnen und die Brille aufsetzen. Das Menü steht vor dir. Strg+Alt+C holt Leinwand und Maus nach vorne.
4. Unter **Sensor** angeben, wo der Sensor sitzt. Dann die Hände ans Lenkrad legen und die Regler verschieben, bis die virtuellen Hände passen. Tipp: Mit Strg+Alt+D den ganzen Bildschirm zeigen, dann lassen sich die Regler mit Brille bedienen.
5. Unter **Hände** auf **Layer einrichten** klicken und die Windows-Rückfrage bestätigen. Ab dann erscheinen die Hände im Rennen.

## Tasten

| Taste | Wirkung |
|---|---|
| Strg+Alt+C | Leinwand vor mir zentrieren und Maus dorthin holen |
| Strg+Alt+D | zwischen iRacing-Fenster und ganzem Bildschirm wechseln |
| Strg+Alt+H | Hände ein- und ausblenden, auch im Rennen |
| Strg+Alt+V | Bild in der Brille zeigen oder Brille für andere Programme freigeben |

## Wenn etwas nicht klappt

Der Kopf des Programmfensters zeigt den Zustand von iRacing, Brille, Sensor und Layer.

| Problem | Abhilfe |
|---|---|
| „Brille nicht erreichbar“ | Pimax Play starten und Brille einschalten |
| Andere Laufzeit wird genannt (z. B. SteamVR) | in Pimax Play „Pimax OpenXR“ als Laufzeit wählen |
| Hände erscheinen doppelt | unter „Hände“ auf „Flach“ umstellen |
| Hände sind seitenverkehrt oder stehen auf dem Kopf | unter „Sensor“ „um 180° gedreht montiert“ umschalten |
| Hände liegen immer vor dem Lenkrad | normal, die Layer kennt die Tiefe des Cockpits nicht; „Deckkraft“ senken hilft |
| Hände flackern oder verschwinden im Rennen, obwohl der Status „aktiv“ meldet | in `Dokumente\iRacing\rendererDX11OpenXR.ini` den Wert `DepthLayerExtensionEnabled=0` setzen (Empfehlung von OpenKneeboard für Zusatzbilder) |
| Keine Hände im Rennen | Status „Hände in iRacing“ lesen, Einzelheiten in `layer.log` (Reiter „Tasten und Hilfe“) |

## Handschuhe

Handrücken aus Strickstoff, Innenhand aus Wildleder mit Griffnoppen, Knöchelpolster und Klettlasche aus Leder. Die **Akzentfarbe** unter „Hände“ färbt Streifen, Fingerseiten, Noppen und Einfassung. Reicht die Leistung der Grafikkarte nicht, dort die „Auflösung“ senken.

Die Stoffe stammen aus Materialscans von [Poly Haven](https://polyhaven.com) (Lizenz CC0): [Knitted Fleece](https://polyhaven.com/a/knitted_fleece), [Scuba Suede](https://polyhaven.com/a/scuba_suede) und [Leather Red 02](https://polyhaven.com/a/leather_red_02).

## Für Entwickler

Bauen mit Visual Studio 2022 und CMake:

```
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
```

| Ordner | Inhalt |
|---|---|
| `src/core` | Mathematik, Handmodell, Sensorlage, Einstellungen (plattformunabhängig, unter Linux testbar) |
| `src/win` | Ultraleap-Anbindung, Direct3D-Renderer, OpenXR-Bausteine, genutzt von Programm und Layer |
| `src/layer` | OpenXR-Layer für iRacing |
| `src/app` | Programm: Menü-Sitzung, Fensteraufnahme, Oberfläche |
| `tools` | erzeugt die Handschuh-Texturen (`res/glove_textures.bin`) aus den Materialscans |
| `tests` | Kern-Tests sowie nachgebaute Laufzeit, Sensor und iRacing-Attrappe |

`hand_preview <Ordner>` zeichnet die Handschuhe aus mehreren Blickwinkeln, ganz ohne Brille und Sensor.

`tests/e2e.py` spielt den ganzen Ablauf durch. Das Skript verändert Registry und Programmordner und gehört deshalb nur auf Wegwerf-Systeme. GitHub Actions führt es bei jedem Push aus und legt das fertige Programm als Artefakt `VR-Assistent` ab.
