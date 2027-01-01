// Liest Auto und Lenkwinkel aus der offiziellen Telemetrie-Schnittstelle von iRacing (irsdk).
// Arbeitet auf dem rohen Speicherabbild, damit es ohne iRacing prüfbar bleibt.
#pragma once

#include <cstdint>
#include <span>

namespace vra {

constexpr wchar_t kTelemetryMapping[] = L"Local\\IRSDKMemMapFileName";

// Wo die gesuchten Werte stehen. Ändert sich selten und wird abseits des Bildtakts bestimmt.
struct TelemetryLayout {
    int car = -1;  // siehe wheel.h, -1: unbekannt
    int32_t steering = -1, onTrack = -1, gear = -1, pitServices = -1, pitFuel = -1;  // Lage innerhalb eines Datensatzes
};
TelemetryLayout readTelemetryLayout(std::span<const uint8_t> memory);

struct CarState {
    int car = -1;
    bool driving = false;  // Spieler sitzt im Auto
    float steering = 0;    // Radiant, links positiv
    int gear = 0;          // -1 rückwärts, 0 Leerlauf
};
CarState readCarState(std::span<const uint8_t> memory, const TelemetryLayout& layout);

// Was beim nächsten Boxenstopp gemacht wird.
struct PitState {
    int32_t services = 0;  // irsdk_PitSvFlags
    float fuelLiters = 0;
};
PitState readPitState(std::span<const uint8_t> memory, const TelemetryLayout& layout);

}  // namespace vra
