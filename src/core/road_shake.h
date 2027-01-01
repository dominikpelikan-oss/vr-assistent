// Erschütterungen der Straße: Hände und Arme federn den Bewegungen des Autos nach und zittern auf Kerbs.
#pragma once

#include "core/math.h"
#include "core/telemetry.h"

namespace vra {

class RoadShake {
public:
    // Verschiebung der Hände im Cockpit (x = rechts, y = oben, z = nach hinten) in Metern, höchstens 4 mm.
    Vec3 update(const CarState& car, float dt);

private:
    Vec3 m_mean;  // langsamer Anteil: Erdanziehung, Bremsen und Kurven. Dagegen hält der Fahrer an.
    Vec3 m_at, m_speed;
    float m_phase = 0, m_rumble = 0;
    bool m_known = false;
};

}  // namespace vra
