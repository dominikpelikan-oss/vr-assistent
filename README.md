# VR-Assistent

Zeigt das iRacing-Hauptmenü in der Pimax Crystal und blendet im Rennen deine Hände und Unterarme im Rennanzug ein, gemessen vom Ultraleap-Sensor. iRacing läuft dabei wie gewohnt im OpenXR-Modus über die Pimax-Laufzeit, ohne SteamVR.

- **Hauptmenü:** Sobald iRacing offen ist, erscheint sein Fenster als Leinwand in der Brille. Bedient wird es mit der normalen Maus, der Mauszeiger ist im Bild zu sehen.
- **Rennen:** Startet die Simulation, gibt das Programm die Brille frei. iRacing lädt dann eine kleine OpenXR-Layer, die den Sensor selbst ausliest und die Hände zeichnet. Garage, Optionen und Replay zeigt iRacing ohnehin selbst in der Brille.
- **Kalibrierung:** Du lenkst nach links und rechts und siehst dich um. Daraus errechnet das Programm, wo dein Lenkrad steht und wie der Sensor sitzt, und stellt beim Fahren laufend nach.
- **Am Lenkrad:** Die Hände greifen das Lenkrad und ziehen beim Schalten die Wippen, auch wenn der Sensor sie gerade nicht sieht. Wo das Lenkrad im Spiel steht, findet das Programm in jedem Auto selbst.
- **Im Cockpit:** Lenkrad, Armaturen und alles andere im Auto verdecken die Hände so, wie sie dort liegen.
- **Handschuhe:** Sie tragen die Farbe deines Rennanzugs, folgen Sonnenstand, Wolken und Regen im Spiel und zittern auf Kerbs.
- **Buttonbox:** Auf Wunsch erscheint dein externes Nummernpad im Cockpit. Funktionen lassen sich per Maus tauschen, neue kommen aus einer Liste oder von dir. Auf den Tasten stehen Werte aus dem Auto, etwa Traktionskontrolle und Bremsbalance.
- **Arme und Schatten:** Die Ärmel reichen bis zum Ellbogen. Hände und Arme werfen Schatten auf sich selbst, die Buttonbox und das Cockpit.
- **Sprachbefehle:** Sprechtaste halten und „45 Liter tanken“ oder „linke Reifen“ sagen. Die Antwort steht in der Brille und wird vorgelesen.
- **Danach:** Nach dem Rennen kommt das Hauptmenü von allein zurück in die Brille. Dafür bleibt das Programm im Infobereich, greift im Rennen aber weder auf Brille noch Sensor zu.

## Stand der Erprobung

Der gesamte Ablauf ist mit nachgebauten Gegenstellen automatisch getestet. **An einer echten Crystal, einem echten Ultraleap-Sensor und dem echten iRacing wurde er noch nicht geprüft.**

## Wichtig: Anti-Cheat

Im Rennen wird `VrAssistentLayer.dll` in den iRacing-Prozess geladen. Das ist der offizielle OpenXR-Weg für Zusatzbilder. Die Datei hat aber keine Codesignatur, und viele Anti-Cheat-Systeme verlangen eine. Ob iRacing die DLL zulässt, ist ungeklärt.

- Beim ersten Mal **offline mit einer Testfahrt (Test Drive)** ausprobieren, nicht mit einem offiziellen Rennen.
- Startet iRacing nicht mehr in VR oder meldet sich der Anti-Cheat: im Programm im Reiter **Hände** auf **Layer entfernen** klicken. Danach ist alles wie vorher.
- Das Hauptmenü in der Brille braucht die Layer nicht und funktioniert unabhängig davon.
- Dauerhaft löst das nur eine Signatur mit einem gekauften Code-Signing-Zertifikat.

## Einrichten

Voraussetzungen: Windows 10 (ab Version 2004) oder 11, Pimax Play, die Ultraleap-Software „Hand Tracking“ (Gemini oder Hyperion).

1. Den Ordner `VR-Assistent` an einen festen Platz entpacken und `VR-Assistent.exe` starten. Windows warnt eventuell vor einem unbekannten Herausgeber: „Weitere Informationen“, dann „Trotzdem ausführen“.
2. Der Reiter **Einrichten** prüft alles, was nötig ist: Laufzeit, Sensor, Layer, iRacing. Was nicht grün ist, lässt sich dort mit einem Klick beheben, oder es steht dabei, was zu tun ist.
3. In iRacing als Anzeigemodus **OpenXR** wählen und unter **Options → Graphics** die Arme des Fahrers abschalten, sonst sind zwei Paar Hände zu sehen.
4. iRacing öffnen und die Brille aufsetzen. Das Menü steht vor dir. Strg+Alt+C holt Leinwand und Maus nach vorne.
5. Eine Testfahrt starten, ins Auto setzen und die Sicht zentrieren. Die Kalibrierung beginnt dort von selbst.

## Kalibrieren durch Lenken

Steht das Auto und sieht der Sensor deine Hände, erscheint in der Brille eine Tafel mit der Anleitung. Erneut starten oder abbrechen: **Strg+Alt+K**.

1. Mit beiden Händen fest zugreifen, etwa auf Viertel vor drei.
2. Ohne umzugreifen langsam nach links und rechts lenken, je etwa eine Achteldrehung.
3. Weiter lenken und dabei nach links, rechts, oben und unten schauen. Nur so zeigt sich, wie der Sensor an der Brille sitzt.

Nach etwa 15 Sekunden ist alles bestimmt: Ort und Neigung deines Lenkrads, Lage und Drehung des Sensors und ob er an der Brille oder am Rig befestigt ist. Die Hände erscheinen dann so verschoben, dass deine echte Hand am echten Lenkrad im Spiel genau am virtuellen liegt. Die Buttonbox wandert mit.

Beim Fahren stellt das Programm laufend nach, etwa wenn du neu zentrierst oder die Brille verrutscht. Beides lässt sich im Reiter **Lenkrad** abschalten. Von Hand geht es weiterhin im Reiter **Sensor**.

## Lenkrad im Spiel

iRacing gibt zu jedem Bild ein Tiefenbild an die Brille weiter: wie weit jeder Bildpunkt entfernt ist. Das nutzt das Programm in jedem Auto:

- **Verdecken:** Was im Cockpit vor der Hand liegt, verdeckt sie, was dahinter liegt, nicht.
- **Lenkrad finden:** Steht das Auto und lenkst du mindestens eine Achteldrehung hin und her, sucht das Programm, was sich dabei mitdreht. Daraus bestimmt es Ort, Neigung und Griffe des Lenkrads und merkt sie sich für dieses Auto. Beim ersten Mal erledigt sich das beim Kalibrieren nebenbei.

Greifst du zu, legen sich die Finger um den Griff und drehen sich mit dem Lenkrad mit. Welches Auto du fährst und wie weit das Lenkrad eingeschlagen ist, liest die Layer aus der offiziellen iRacing-Telemetrie. Der Reiter **Einrichten** zeigt, ob das Tiefenbild ankommt und in welchen Autos das Lenkrad schon gefunden ist. Gut zu wissen:

- Steht dein echtes Lenkrad woanders als das virtuelle, gleicht die Kalibrierung bis zu 45 cm aus. Ohne sie greift die Hand nur bis etwa 9 cm Abstand zu.
- Offene Hände und gestreckte Finger bleiben so, wie der Sensor sie misst.
- Nach einer geänderten Sitzposition in iRacing steht das Lenkrad woanders: im Reiter **Lenkrad** auf **Gefundenes verwerfen** klicken und im Stand noch einmal lenken.
- Für den **BMW M4 GT3** und den **Dallara P217 (LMP2)** ist die genaue Form hinterlegt, auch die der Schaltwippen. In anderen Autos ist die Lage der Wippen angenommen.

### Von Hand ausrichten

Nur nötig, wenn iRacing kein Tiefenbild abgibt oder die Suche danebenliegt. Ohne Tiefenbild verdecken nur die Lenkräder von BMW M4 GT3 und Dallara P217 die Hände, in anderen Autos liegen sie immer davor.

1. Ins Auto setzen und die Sicht wie gewohnt zentrieren.
2. **Strg+Alt+L** drücken. Ein grüner Umriss des Lenkrads erscheint.
3. Umriss verschieben, bis er auf dem Lenkrad im Spiel liegt. Strg+Alt gedrückt halten und dazu:

   | Taste | Wirkung |
   |---|---|
   | Pfeiltasten | seitlich, hoch, tief |
   | Bild auf / Bild ab | weiter weg / näher |
   | Pos1 / Ende | Neigung |
   | Plus / Minus | Größe |

4. Lenkrad drehen: Der Umriss muss mitdrehen. Dann Strg+Alt+L drücken, fertig.

Alle Werte stehen auch im Reiter **Lenkrad**, samt Vorschau.

### Wenn der Sensor eine Hand verliert

- War sie am Lenkrad, hält sie dort weiter fest und lenkt mit.
- War sie woanders, etwa an der Buttonbox, wartet sie kurz und geht dann ans Lenkrad zurück.
- Sieht der Sensor sie wieder, gleitet sie an die gemessene Stelle.

Abschalten lässt sich das im Reiter **Lenkrad**, dann blendet die Hand aus. Ist gar kein Sensor da, erscheinen auch keine Hände.

### Schalten

Beim Hochschalten ziehen Zeige- und Mittelfinger der rechten Hand die Wippe, beim Herunterschalten die der linken. Greift die Hand weit oben, sind es die beiden Finger darunter. Das geschieht auch, wenn der Sensor Finger oder Arm gerade nicht sieht, aber nur, solange die Hand am Lenkrad ist. Auslöser ist der Gangwechsel in der iRacing-Telemetrie, die Bewegung kommt deshalb einen Moment nach deinem echten Zug.

Mit **Herunterschalten** und **Hochschalten** unter der Vorschau im Reiter **Lenkrad** siehst du die Bewegung ohne iRacing. Beim P217 ist die Lage der Wippen geschätzt.

## Nummernpad als Buttonbox

Das Bild des Nummernpads steht im Cockpit genau dort, wo das echte Pad liegt. Gedrückte Tasten leuchten auf, und deine Hände sind davor zu sehen.

### Funktionen tauschen und hinzufügen

Alles im Reiter **Buttonbox**:

- **Tauschen:** Funktion mit der Maus auf eine andere Taste ziehen. Sie nimmt ihre Wirkung mit, in iRacing musst du nichts ändern.
- **Neu:** Taste anklicken oder auf dem Pad drücken, dann **Funktion wählen**. Lag dort schon eine, kommt sie in die Ablage. Name und Farbe kannst du jederzeit ändern.
- **Ablage:** Platz für 10 Funktionen, die gerade keine Taste haben. Von dort ziehst du sie zurück auf das Pad.

| Art | Was in iRacing zu tun ist |
|---|---|
| **Boxenstopp:** Tanken, 5 Liter mehr oder weniger, Reifen, Scheibe, Fast Repair | nichts, wirkt sofort, sobald du im Auto sitzt |
| **Anzeigen und Auto:** schwarze Kästen F1 bis F10, Auswahl darin, Starter, Zündung | nichts, solange du die Werkstasten von iRacing nicht geändert hast |
| **Chat-Makros 1 bis 15** | nur den Text der Makros eingeben |
| **Pit Limiter, TC, ABS, Bremsbalance und Ähnliches, eigene Funktionen** | einmal festlegen: im Auto **Options → Controls** öffnen, Funktion anklicken, Taste auf dem Pad drücken |

Ist eine Funktion in iRacing schon mit einer Taste der Tastatur belegt, klicke auf **Vorhandene iRacing-Taste** und drücke diese Taste.

So funktioniert es: Jede Funktion hat eine eigene Taste, die iRacing dafür bekommt. Liegt sie woanders, ersetzt der VR-Assistent im Rennen die gedrückte Taste durch diese. Deshalb muss er laufen (Symbol im Infobereich). Er greift nur ein, wenn iRacing im Vordergrund ist und die Taste ersetzt werden muss. Aus einem Druck wird immer genau ein Druck, und nichts wird aufgezeichnet.

### Werte aus dem Auto

Liegt eine passende Funktion auf einer Taste, steht darunter der aktuelle Wert: Traktionskontrolle, ABS, Bremsbalance, Motorkennfeld, Stabilisatoren, Pit Limiter, Sprit im Tank und was beim nächsten Boxenstopp gemacht wird. Welcher Wert erscheint, lässt sich je Taste unter **Wert** ändern, auch bei eigenen Funktionen. Was ein Auto nicht meldet, bleibt leer, zum Beispiel ABS im P217.

### Hand an der Taste

Sieht der Sensor deine Hand nicht, wenn du eine Taste drückst, greift sie im Spiel trotzdem hin und danach zurück ans Lenkrad. Sieht er sie, gilt wie immer die Messung. Das setzt voraus, dass das Lenkrad im Spiel gefunden oder ausgerichtet ist.

### Ausrichten

Am besten im stehenden Auto in der Box, denn die Tasten wirken dabei auch in iRacing.

1. **Strg+Alt+B** drücken. Die Buttonbox bekommt einen grünen Rand.
2. Auf dem echten Pad mit dem Zeigefinger **7, 9, 3, 1 und 5** drücken und dabei hinsehen, damit der Sensor die Hand sieht. Der erste Druck holt das Bild unter den Finger, jeder weitere richtet es genauer aus. Liegt eine Taste daneben, einfach noch einmal drücken.
3. **Strg+Alt+B** drücken, fertig.

Ohne Sensor geht es mit denselben Tasten wie beim Lenkrad oder mit den Reglern im Reiter. Gut zu wissen:

- Unterstützt wird das übliche Nummernpad mit 17 Tasten. Weicht der Tastenabstand ab, hilft „Größe“.
- Die Num-Lampe sollte an sein. Ist sie aus, hält Windows die Ziffern für Pfeiltasten.
- Zahlen in iRacing besser mit der oberen Ziffernreihe tippen: Auf dem Pad kommt sonst die Taste der Funktion an.
- Hat deine Tastatur selbst einen Nummernblock, leuchten die Tasten auch bei ihm auf. Ebenso meldet sich Enter bei beiden Enter-Tasten.

## Sprachbefehle

Alles im Reiter **Sprache**. Du hältst eine Sprechtaste, sagst den Befehl und lässt los. Oben in der Scheibe steht erst „Ich höre ...“, dann das Ergebnis, auf Wunsch wird es vorgelesen.

1. **Sprechtaste festlegen:** auf **Knopf wählen** klicken und den Knopf am Lenkrad drücken. Nimm einen, der in iRacing noch nichts auslöst, denn iRacing bekommt ihn ebenfalls. Oder im Reiter **Buttonbox** die Funktion **Sprachbefehl** auf eine Taste des Nummernpads legen.
2. **Ausprobieren:** den Knopf **Hier halten und sprechen** gedrückt halten. Ohne iRacing wird nichts ausgeführt, du siehst nur, was verstanden wurde.

| Wofür | Was du sagen kannst |
|---|---|
| Tanken | „45 Liter“, „45 Liter tanken“, „5 Liter mehr“, „10 Liter weniger“, „volltanken“, „nicht tanken“ |
| Reifen | „alle Reifen“, „keine Reifen“, „linke Reifen“, „rechte Reifen“, „vordere Reifen“, „hintere Reifen“, „nur vorne links“ |
| Sonst an der Box | „Scheibe reinigen“, „keine Scheibe“, „Schnellreparatur“, „keine Schnellreparatur“, „kein Service“ |
| Fragen | „Was ist gewählt?“, „Wie viel Sprit?“ |
| Anzeigen in iRacing | „zeige Zeiten“, „Platz“, „Abstand“, „Sprit“, „Reifen“, „Box“, „Auto“, „Spiegel“ oder „Funk“, immer mit „zeige“ davor |
| Buttonbox | der Name jeder Funktion, die dort liegt, auch in der Ablage: „TC plus“, „Bremse vorne“, „Pit Limiter“ oder kurz „Limiter“ |
| VR-Assistent | „Hände aus“, „Hände an“, „Buttonbox aus“, „Buttonbox an“ |

Gut zu wissen:

- Die Reifen gelten immer genau so, wie du sie nennst: „linke Reifen“ wählt die rechten ab.
- Nach einem Boxenbefehl liest das Programm in iRacing nach, was dort wirklich gewählt ist, und nennt das.
- Versteht es etwas nur ungefähr, tut es nichts und sagt „Nicht verstanden“.
- Ganze Sätze versteht es besser als einzelne kurze Wörter: lieber „Scheibe reinigen“ als „Scheibe“.
- Laute Umgebung führt zu Hörfehlern. Am besten geht es mit dem Mikrofon eines Headsets. Achte auf die Antwort, besonders bei Litern.
- **Starter** und **Zündung** gehen mit Absicht nicht per Sprache.
- Das Mikrofon ist nur offen, solange du die Sprechtaste hältst. Erkannt wird auf deinem Rechner, nichts geht ins Internet.
- Nötig ist die deutsche Spracherkennung von Windows. Fehlt sie, steht das im Reiter: Windows-Einstellungen → Zeit und Sprache → Sprache und Region → Deutsch → Sprachoptionen → „Spracherkennung“ laden.

## Tasten

| Taste | Wirkung |
|---|---|
| Strg+Alt+C | Leinwand vor mir zentrieren und Maus dorthin holen |
| Strg+Alt+D | zwischen iRacing-Fenster und ganzem Bildschirm wechseln |
| Strg+Alt+H | Hände ein- und ausblenden, auch im Rennen |
| Strg+Alt+K | im Rennen: Kalibrieren durch Lenken beginnen oder abbrechen |
| Strg+Alt+L | im Auto: Lenkrad von Hand ausrichten, Umriss ein- und ausblenden |
| Strg+Alt+N | Buttonbox ein- und ausblenden |
| Strg+Alt+B | im Rennen: Buttonbox ausrichten |
| Strg+Alt+V | Bild in der Brille zeigen oder Brille für andere Programme freigeben |

## Wenn etwas nicht klappt

Der Kopf des Programmfensters zeigt den Zustand von iRacing, Brille, Sensor und Layer, der Reiter **Einrichten** prüft die Voraussetzungen.

**Bericht speichern** im selben Reiter fasst alle Protokolle in `Bericht.txt` zusammen. Darin steht, was iRacing und die Pimax-Laufzeit wirklich liefern, wie die Kalibrierung lief und eine Zeile je Sekunde der letzten Fahrt. Namen von Fahrern, Benutzer und Rechner stehen nicht darin.

| Problem | Abhilfe |
|---|---|
| „Brille nicht erreichbar“ | Pimax Play starten und Brille einschalten |
| Andere Laufzeit wird genannt (z. B. SteamVR) | unter „Einrichten“ auf Pimax umstellen oder in Pimax Play als OpenXR-Laufzeit wählen |
| Kalibrierung gelingt nicht | Der Sensor muss beide Hände sehen: beim Lenken zum Lenkrad schauen, nicht umgreifen |
| Hände erscheinen doppelt | unter „Hände“ auf „Flach“ umstellen |
| Hände sind seitenverkehrt oder stehen auf dem Kopf | kalibrieren (Strg+Alt+K) oder unter „Sensor“ „um 180° gedreht montiert“ umschalten |
| Hände liegen immer vor dem Lenkrad | Im Reiter „Einrichten“ steht bei „iRacing in OpenXR“, ob das Tiefenbild ankommt. Ohne Tiefenbild das Lenkrad von Hand ausrichten, in anderen Autos hilft nur weniger „Deckkraft“. |
| Teile der Hand fehlen ohne Grund | im Reiter „Hände“ „Vom Cockpit verdecken lassen“ abschalten und bitte den Bericht schicken |
| Lenkrad wird nicht gefunden | Das Auto muss stehen, und das Lenkrad im Spiel muss sich mitdrehen. Langsam und weit genug lenken, etwa eine Achteldrehung je Seite |
| Hand greift neben das Lenkrad | kalibrieren (Strg+Alt+K), danach im Reiter „Lenkrad“ „Gefundenes verwerfen“ und im Stand noch einmal lenken |
| Hände bewegen sich am Lenkrad nicht mehr | Der Sensor sieht sie nicht. Im Programm steht unter „Hände in iRacing“, wie viele er gerade erkennt. |
| Getauschte oder neue Funktionen wirken nicht | Läuft der VR-Assistent? iRacing und er müssen mit denselben Rechten laufen, also beide nicht „als Administrator“. |
| Buttonbox ist nicht zu sehen | im Reiter „Buttonbox“ einschalten, dann rechts unten neben dem Lenkrad suchen oder neu ausrichten |
| „Nicht verstanden“ kommt oft | im Reiter „Sprache“ das richtige Mikrofon wählen und beim Ausprobieren auf den Balken achten. Erst sprechen, wenn „Ich höre ...“ erscheint |
| Mikrofon liefert keinen Ton | Windows-Einstellungen → Datenschutz und Sicherheit → Mikrofon: „Desktop-Apps den Zugriff erlauben“ einschalten |
| „iRacing hat das nicht übernommen“ | Du musst im Auto sitzen. Manche Serien erlauben zum Beispiel keinen Reifenwechsel |
| Schatten stören oder kosten zu viel Leistung | im Reiter „Hände“ „Schatten“ senken, 0 schaltet sie ab |
| Zwei Paar Hände am Lenkrad | in iRacing unter Options → Graphics die Arme des Fahrers abschalten |
| Hände flackern oder verschwinden im Rennen, obwohl der Status „aktiv“ meldet | in `Dokumente\iRacing\rendererDX11OpenXR.ini` bei geschlossener Simulation den Wert `DepthLayerExtensionEnabled=0` setzen (Empfehlung von OpenKneeboard für Zusatzbilder). Dann gibt es kein Tiefenbild mehr, das Lenkrad muss von Hand ausgerichtet werden. |
| Keine Hände im Rennen | Status „Hände in iRacing“ lesen, Einzelheiten stehen im Bericht (Reiter „Einrichten“) |

## Handschuhe, Ärmel und Schatten

Handrücken aus Strickstoff, Innenhand aus Wildleder mit Griffnoppen, Knöchelpolster und Klettlasche aus Leder. Streifen, Fingerseiten, Noppen und Einfassung tragen die auffälligste Farbe deines Rennanzugs in iRacing. Wählst du unter „Hände“ selbst eine **Akzentfarbe**, gilt diese.

- **Unterarme:** Die Ärmel tragen die Farben deines Rennanzugs in iRacing (das Muster selbst gibt iRacing nicht heraus). Wo dein Ellbogen ist, misst der Sensor. Abschalten: unter „Hände“ **Ganze Unterarme zeigen**.
- **Schatten:** Sie folgen dem Sonnenstand im Spiel, sind bei klarem Himmel kräftig, bei Wolken weich und nachts nicht zu sehen. Auf das Cockpit fallen sie nur, wenn iRacing sein Tiefenbild abgibt. Ob das Dach die Sonne gerade verdeckt, weiß das Programm nicht, deshalb sind sie in geschlossenen Autos weicher.
- **Erschütterungen:** Auf Kerbs zittern die Hände, Bodenwellen federn sie nach. Die Stärke lässt sich unter „Hände“ einstellen, 0 schaltet es ab.
- **Auflösung:** Steht sie auf „automatisch“, misst das Programm, wie lange die Grafikkarte an den Händen zeichnet, und wählt die höchste Auflösung, die höchstens etwa ein Zwölftel der Zeit je Bild kostet.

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
| `src/core` | Mathematik, Handmodell, Lenkräder, Greifen und Schalten, Lenkradsuche, Selbstkalibrierung, Licht, Erschütterungen, Schatten, Nummernpad, Sprachbefehle, Telemetrie, Einstellungen (plattformunabhängig, unter Linux testbar) |
| `src/win` | Ultraleap-Anbindung, Direct3D-Renderer, OpenXR-Bausteine, genutzt von Programm und Layer |
| `src/layer` | OpenXR-Layer für iRacing |
| `src/app` | Programm: Menü-Sitzung, Fensteraufnahme, Sprachsteuerung, Oberfläche |
| `tools` | erzeugt die Handschuh-Texturen (`res/glove_textures.bin`) aus den Materialscans |
| `tests` | Kern-Tests sowie nachgebaute Laufzeit, Sensor und iRacing-Attrappe |

`hand_preview <Ordner>` zeichnet die Handschuhe aus mehreren Blickwinkeln, bei verschiedenem Licht und an beiden hinterlegten Lenkrädern sowie Buttonbox und Anleitungstafel, ganz ohne Brille und Sensor.

`voice_check <Ordner> deutsch` liest alle Sprachbefehle mit der Stimme von Windows vor und prüft, ob die Spracherkennung sie versteht. Das braucht das deutsche Sprachpaket.

`tests/e2e.py <Build> <Ausgabe> [Abschnitt ...]` spielt den ganzen Ablauf durch oder nur einzelne Abschnitte. Das Skript verändert Registry und Programmordner und gehört deshalb nur auf Wegwerf-Systeme. GitHub Actions führt es bei jedem Push aus und legt das fertige Programm als Artefakt `VR-Assistent` ab.
