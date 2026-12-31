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
    int resolution = 1024;  // Pixel je Hand und Auge
    float opacity = 1.0f;
    float brightness = 1.0f;
    float color[3] = {0.05f, 0.45f, 0.95f};  // Akzentfarbe der Handschuhe (sRGB)
    float predictionMs = 10;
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
    PanelConfig panel;

    // Unbekannte Schlüssel werden ignoriert, ungültige oder fehlende Werte bleiben auf dem
    // Vorgabewert, Zahlen werden auf sinnvolle Bereiche begrenzt.
    static Config parse(const std::string& text);
    std::string serialize() const;
};

}  // namespace vra
