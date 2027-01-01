// Liest Auto und Lenkwinkel aus der offiziellen Telemetrie-Schnittstelle von iRacing (irsdk).
// Arbeitet auf dem rohen Speicherabbild, damit es ohne iRacing prüfbar bleibt.
#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>

#include "core/math.h"

namespace vra {

constexpr wchar_t kTelemetryMapping[] = L"Local\\IRSDKMemMapFileName";

// Werte, die das Programm kennt. Reihenfolge wie in telemetry.cpp.
enum class Field {
    Steering, OnTrack, Gear, PitServices, PitFuel, Speed, SunAltitude, SunAzimuth, Heading, Skies, Rain,
    AccelUp, AccelSide, AccelForward, RumbleLeftFront, RumbleLeftRear, RumbleRightFront, RumbleRightRear,
    Traction, Traction2, Abs, BrakeBias, EngineMap, RollFront, RollRear, LimiterSwitch, EngineWarnings, FuelLevel, FuelShare, Count
};

// Die drei Farben des Rennanzugs in der Reihenfolge von iRacing, 0xRRGGBB. -1: unbekannt.
using SuitColors = std::array<int, 3>;
constexpr SuitColors kNoSuit{-1, -1, -1};

// Wo die gesuchten Werte stehen. Ändert sich selten und wird abseits des Bildtakts bestimmt.
struct TelemetryLayout {
    struct Place {
        int32_t offset = -1;  // innerhalb eines Datensatzes, -1: gibt es nicht
        int32_t type = 0;
    };
    std::string car;  // so nennt iRacing das Auto
    int suitColor = -1;  // auffälligste Farbe des Rennanzugs als 0xRRGGBB, -1: keine
    SuitColors suit = kNoSuit;
    Place fields[static_cast<size_t>(Field::Count)];
};
TelemetryLayout readTelemetryLayout(std::span<const uint8_t> memory);
// Aus der Beschreibung des Anzugs, etwa "3,111111,ffcc00,ffffff" (Muster und drei Farben).
int suitColor(std::string_view design);
SuitColors suitColors(std::string_view design);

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
    Vec3 accel;            // Beschleunigung des Autos samt Erdanziehung, m/s² (x = rechts, y = oben, z = nach hinten)
    float rumbleHz = 0;    // Ein Reifen fährt über einen Kerb: so oft je Sekunde trifft er eine Rippe
    int suitColor = -1;    // siehe TelemetryLayout
    SuitColors suit = kNoSuit;
};
CarState readCarState(std::span<const uint8_t> memory, const TelemetryLayout& layout);

// Was beim nächsten Boxenstopp gemacht wird.
struct PitState {
    int32_t services = 0;  // irsdk_PitSvFlags
    float fuelLiters = 0;
};
PitState readPitState(std::span<const uint8_t> memory, const TelemetryLayout& layout);

// Was der Fahrer im Auto verstellt. NaN: Das Auto meldet es nicht.
struct DashState {
    static constexpr float kUnknown = std::numeric_limits<float>::quiet_NaN();
    float traction = kUnknown, traction2 = kUnknown, abs = kUnknown, brakeBias = kUnknown, engineMap = kUnknown;
    float rollFront = kUnknown, rollRear = kUnknown;
    float limiter = kUnknown;  // 0 oder 1
    float fuelLiters = kUnknown;
    float fuelShare = kUnknown;  // so voll ist der Tank, 0 bis 1
    bool pitKnown = false;
    PitState pit;
};
DashState readDashState(std::span<const uint8_t> memory, const TelemetryLayout& layout);

// Für das Protokoll der Testfahrt: alle Werte, die iRacing anbietet, und die Angaben zum eigenen Auto.
// Namen und Nummern der Fahrer bleiben draußen.
std::string describeTelemetry(std::span<const uint8_t> memory);

}  // namespace vra
