// Licht auf den Händen passend zum Wetter und zur Tageszeit im Spiel.
#pragma once

#include "core/math.h"
#include "core/telemetry.h"

namespace vra {

// Farben linear. Ohne Angaben aus dem Spiel gilt ein heller Tag.
struct SceneLight {
    Vec3 toSun{-0.465f, 0.879f, -0.103f};  // Richtung zum Hauptlicht, im Bezugssystem des Spiels
    Vec3 sun{1.90f, 1.81f, 1.68f};
    Vec3 sky{0.70f, 0.76f, 0.87f};      // Umgebungslicht von oben
    Vec3 ground{0.24f, 0.22f, 0.21f};   // und von unten
    bool roof = true;                   // geschlossenes Auto
};

class SunLight {
public:
    SceneLight update(const CarState& car, bool steeringReversed, float dt);
private:
    SceneLight m_light;
    bool m_known = false;
    float m_heading = 0, m_clockwise = 0;  // ab welcher Seite iRacing die Fahrtrichtung zählt
};

// heading: Fahrtrichtung, wie azimuth im Uhrzeigersinn von Norden. roof: geschlossenes Auto.
SceneLight sceneLight(float altitude, float azimuth, float heading, int skies, float rain, bool roof);

}  // namespace vra
