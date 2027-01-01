// Einstellungen, gemeinsam genutzt von Programm und OpenXR-Layer.
// Ablage als einfache "schlüssel = wert"-Datei: %LOCALAPPDATA%\VR-Assistent\config.ini
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/math.h"

namespace vra {

struct WheelShape;  // siehe wheel.h

enum class MountType { Headset = 0, Desk = 1 };
enum class HandMode { Stereo = 0, Flat = 1 };
enum class PanelSource { IRacing = 0, Desktop = 1 };

struct MountConfig {
    MountType type = MountType::Headset;
    // Versatz des Sensors: am Headset relativ zur Augenmitte, auf dem Tisch relativ zur
    // zentrierten Kopfposition. x = rechts, y = oben, z = nach hinten (negativ = vorne).
    float xMm = 0, yMm = 0, zMm = -100;
    float tiltDownDeg = 0, yawDeg = 0, rollDeg = 0;
    bool flipped = false;  // Sensor um 180° gedreht montiert
};

struct HandConfig {
    bool enabled = true;
    HandMode mode = HandMode::Stereo;
    int resolution = 1536;  // Pixel je Hand und Auge
    bool autoResolution = true;  // stattdessen nach der Leistung der Grafikkarte
    float opacity = 1.0f;
    float brightness = 1.0f;
    float color[3] = {0.05f, 0.45f, 0.95f};  // Akzentfarbe der Handschuhe (sRGB)
    bool suitColor = true;  // stattdessen die Farbe des Rennanzugs, wenn iRacing eine nennt
    float shake = 1;        // Erschütterungen der Straße, 0 = aus
    bool forearms = true;   // Ärmel bis zum Ellbogen, sonst nur ein kurzes Stück
    float shadows = 1;      // Schatten auf Cockpit und Händen, 0 = aus
    bool keepOnWheel = true;   // verliert der Sensor eine Hand, hält sie das Lenkrad
    bool shiftPaddles = true;  // beim Schalten die Wippe ziehen
    float predictionMs = 10;
    bool gameLight = true;     // Licht nach Sonnenstand und Wetter im Spiel
    bool gameDepth = true;     // vom Cockpit verdecken lassen, wenn das Spiel sein Tiefenbild abgibt
};

// Autos, deren Lenkrad das Programm von Haus aus kennt. Reihenfolge wie in wheel.cpp.
constexpr int kKnownCars = 2;  // 0 = BMW M4 GT3, 1 = Dallara P217 (LMP2)
constexpr int kMaxCars = 40;   // samt denen, deren Lenkrad es im Spiel gefunden hat

// Lage im Spiel, gemessen vom zentrierten Kopf (x = rechts, y = oben, z = nach hinten).
struct Placement {
    float xMm, yMm, zMm;
    float tiltDeg;  // Oberkante vom Fahrer weg, 0 = senkrecht
    float sizePercent = 100;
};

// Das Lenkrad eines Autos im Spiel.
struct WheelPlacement : Placement {
    WheelPlacement() : Placement{0, -270, -520, 20} {}
    bool enabled = false;  // erst nach dem Ausrichten, sonst verschwände die Hand an der falschen Stelle
    float yawDeg = 0;      // zur Seite gedreht, positiv = zeigt nach rechts
    std::string car;       // so nennt iRacing das Auto

    // Selbst gefunden (siehe wheel_finder.h): Mittellinien der Griffe links und rechts, von unten nach oben,
    // in mm im Bezugssystem des Lenkrads. Leer: Form wie im Programm hinterlegt.
    bool found = false;
    std::vector<Vec3> grips[2];
    float gripRadiusMm = 0;

    std::shared_ptr<const WheelShape> shape;  // ergibt sich aus dem Übrigen, siehe completeShape()
};

// Das echte Lenkrad, gemessen vom selben Punkt aus wie das virtuelle (siehe calibration.h).
struct RealWheel : Placement {
    RealWheel() : Placement{0, -270, -520, 20} {}
    float yawDeg = 0;    // zur Seite gedreht, positiv = zeigt nach rechts
    bool known = false;  // gemessen
};

struct WheelConfig {
    WheelConfig();
    int indexOf(std::string_view carPath) const;  // -1: Lenkrad unbekannt
    bool outline = false;  // Umriss zum Ausrichten in der Brille zeigen
    // Die ersten kKnownCars stehen fest, dahinter kommen die selbst gefundenen.
    std::vector<WheelPlacement> cars;
    bool find = true;  // Lenkrad im Spiel selbst suchen
    RealWheel real;
    bool follow = true;            // Lage des echten Lenkrads beim Fahren nachführen
    bool steeringReversed = false; // iRacing zählt den Lenkwinkel andersherum als erwartet
};

constexpr int kPadKeys = 17;
constexpr int kPadShelf = 10;  // Ablage für Funktionen ohne Taste
constexpr int kPadSlots = kPadKeys + kPadShelf;
constexpr int kPadColors = 7;  // siehe pad_image.cpp
constexpr int kPadLabelBytes = 40;

struct PadPlacement : Placement {
    PadPlacement() : Placement{280, -330, -430, 55} {}
    float leanDeg = 0;  // zur Seite geneigt, positiv = zeigt nach rechts
    float turnDeg = 0;  // in der eigenen Fläche gedreht, positiv = gegen den Uhrzeigersinn
};

// Eine Funktion der Buttonbox. Beim Umlegen auf eine andere Taste nimmt sie ihr Signal mit, deshalb
// muss in iRacing nichts neu belegt werden.
struct PadButton {
    std::string label;  // UTF-8, leer = Name der Taste
    int color = 0;
    int signal = 0;   // Windows-Tastencode, den iRacing bekommt; 0 = keiner
    int command = 0;  // oder ein Befehl an iRacing, siehe pad.h; 0 = keiner
    int value = 0;    // Wert aus dem Auto, der auf der Taste steht, siehe PadValue in pad.h; 0 = keiner
};

// Externes Nummernpad als Buttonbox. Reihenfolge der Tasten: 0 bis 9, Komma, Enter, +, -, *, /, Num,
// danach die Ablage.
struct PadConfig {
    PadConfig();
    bool enabled = false;
    bool align = false;  // Ausrichten: Jeder Druck auf eine Taste rückt das Pad unter den Finger
    PadPlacement place;
    float brightness = 1;
    bool values = true;  // Werte aus dem Auto auf den Tasten zeigen
    bool reach = true;   // Sieht der Sensor die Hand nicht, greift sie zur gedrückten Taste
    PadButton buttons[kPadSlots];
};

struct PanelConfig {
    bool automatic = true;  // Menü zeigen, sobald iRacing läuft
    PanelSource source = PanelSource::IRacing;
    float distanceM = 1.6f;
    float widthM = 1.9f;
    float heightM = -0.05f;  // Bildmitte relativ zur Augenhöhe
    bool keepMouseInside = false;
};

// Sprachbefehle, siehe voice.h.
struct VoiceConfig {
    bool enabled = true;
    bool speak = true;       // Antworten vorlesen
    int volume = 80;         // Prozent
    std::string microphone;  // Name des Geräts, leer = Standardgerät von Windows
    // Knopf am Lenkrad oder an einem anderen Spielgerät, der gehalten wird, solange man spricht
    std::string device;      // Kennung des Geräts, leer = keiner
    std::string deviceName;
    int button = 0;
};

struct Config {
    MountConfig mount;
    bool offerCalibration = true;  // im stehenden Auto von selbst anbieten, solange nicht kalibriert
    bool report = true;            // Protokoll der letzten Fahrt schreiben
    bool armsHidden = false;       // Häkchen des Nutzers: Arme des Fahrers sind in iRacing aus
    HandConfig hands;
    WheelConfig wheel;
    PadConfig pad;
    PanelConfig panel;
    VoiceConfig voice;

    // Unbekannte Schlüssel werden ignoriert, ungültige oder fehlende Werte bleiben auf dem
    // Vorgabewert, Zahlen werden auf sinnvolle Bereiche begrenzt.
    static Config parse(const std::string& text);
    std::string serialize() const;
};

}  // namespace vra
