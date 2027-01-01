// Einstellungen, gemeinsam genutzt von Programm und OpenXR-Layer.
// Ablage als einfache "schlüssel = wert"-Datei: %LOCALAPPDATA%\VR-Assistent\config.ini
#pragma once

#include <string>

namespace vra {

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
    float opacity = 1.0f;
    float brightness = 1.0f;
    float color[3] = {0.05f, 0.45f, 0.95f};  // Akzentfarbe der Handschuhe (sRGB)
    float predictionMs = 10;
};

// Autos, deren Lenkrad das Programm kennt. Reihenfolge wie in wheel.cpp.
constexpr int kCars = 2;  // 0 = BMW M4 GT3, 1 = Dallara P217 (LMP2)

// Lage des Lenkrads im Spiel, gemessen vom zentrierten Kopf (x = rechts, y = oben, z = nach hinten).
struct WheelPlacement {
    bool enabled = false;  // erst nach dem Ausrichten, sonst verschwände die Hand an der falschen Stelle
    float xMm = 0, yMm = -270, zMm = -520;
    float tiltDeg = 20;  // Oberkante vom Fahrer weg
    float sizePercent = 100;
};

struct WheelConfig {
    bool outline = false;  // Umriss zum Ausrichten in der Brille zeigen
    WheelPlacement cars[kCars];
};

struct PanelConfig {
    bool automatic = true;  // Menü zeigen, sobald iRacing läuft
    PanelSource source = PanelSource::IRacing;
    float distanceM = 1.6f;
    float widthM = 1.9f;
    float heightM = -0.05f;  // Bildmitte relativ zur Augenhöhe
    bool keepMouseInside = false;
};

struct Config {
    MountConfig mount;
    HandConfig hands;
    WheelConfig wheel;
    PanelConfig panel;

    // Unbekannte Schlüssel werden ignoriert, ungültige oder fehlende Werte bleiben auf dem
    // Vorgabewert, Zahlen werden auf sinnvolle Bereiche begrenzt.
    static Config parse(const std::string& text);
    std::string serialize() const;
};

}  // namespace vra
