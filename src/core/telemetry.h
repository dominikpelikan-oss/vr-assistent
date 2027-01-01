// Liest Auto und Lenkwinkel aus der offiziellen Telemetrie-Schnittstelle von iRacing (irsdk).
// Arbeitet auf dem rohen Speicherabbild, damit es ohne iRacing prüfbar bleibt.
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace vra {

constexpr wchar_t kTelemetryMapping[] = L"Local\\IRSDKMemMapFileName";

// Werte, die das Programm kennt. Reihenfolge wie in telemetry.cpp.
enum class Field {
    Steering, OnTrack, Gear, PitServices, PitFuel, Speed, SunAltitude, SunAzimuth, Heading, Skies, Rain, Count
};

// Wo die gesuchten Werte stehen. Ändert sich selten und wird abseits des Bildtakts bestimmt.
struct TelemetryLayout {
    struct Place {
        int32_t offset = -1;  // innerhalb eines Datensatzes, -1: gibt es nicht
        int32_t type = 0;
    };
    std::string car;  // so nennt iRacing das Auto
    Place fields[static_cast<size_t>(Field::Count)];
};
TelemetryLayout readTelemetryLayout(std::span<const uint8_t> memory);

// Sonne und Wetter im Spiel.
struct SceneState {
    bool known = false;
    float sunAltitude = 0, sunAzimuth = 0;  // über dem Horizont; im Uhrzeigersinn von Norden (Radiant)
    float heading = 0;                      // Fahrtrichtung gegenüber Norden
    int skies = 0;                          // 0 klar bis 3 bedeckt
    float rain = 0;                         // 0 bis 1
};

struct CarState {
    std::string car;       // Name wie "bmwm4gt3", leer: unbekannt
    bool driving = false;  // Spieler sitzt im Auto
    float steering = 0;    // Radiant, links positiv
    int gear = 0;          // -1 rückwärts, 0 Leerlauf
    float speed = 0;       // m/s
    SceneState scene;
};
CarState readCarState(std::span<const uint8_t> memory, const TelemetryLayout& layout);

// Was beim nächsten Boxenstopp gemacht wird.
struct PitState {
    int32_t services = 0;  // irsdk_PitSvFlags
    float fuelLiters = 0;
};
PitState readPitState(std::span<const uint8_t> memory, const TelemetryLayout& layout);

// Für das Protokoll der Testfahrt: alle Werte, die iRacing anbietet, und die Angaben zum eigenen Auto.
// Namen und Nummern der Fahrer bleiben draußen.
std::string describeTelemetry(std::span<const uint8_t> memory);

}  // namespace vra
