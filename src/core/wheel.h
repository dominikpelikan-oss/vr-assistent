// Lenkräder der unterstützten Autos: Form, Lage im Raum und ein Modell zum Verdecken der Hände.
//
// Bezugssystem des Lenkrads: Drehachse im Ursprung, x = rechts, y = oben, z = zum Fahrer.
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "core/config.h"
#include "core/math.h"

namespace vra {

struct WheelTube {
    std::vector<Vec3> path;  // Mittellinie in Metern
    float radius = 0;
    bool grip = false;       // hier fasst der Fahrer an
};

struct WheelShape {
    const char* name;
    const char* carPath;  // so nennt iRacing das Auto
    std::vector<WheelTube> tubes;
    std::vector<Vec3> plate;  // Umriss des Mittelteils, von der Mitte aus überall einsehbar
    float plateFront, plateBack;
};

const WheelShape& wheelShape(int car);
int carFromPath(std::string_view carPath);  // -1: Lenkrad unbekannt

// steering in Radiant, positiv = nach links eingeschlagen (wie SteeringWheelAngle von iRacing).
Pose wheelPose(const WheelPlacement& placement, float steering);

struct WheelContact {
    Vec3 point;    // nächster Punkt auf der Mittellinie
    Vec3 tangent;  // Richtung der Mittellinie dort
    float radius = 0;
    float distance = 1e9f;  // zur Mittellinie
};
// Nächste Griffstelle. Zu den Enden eines Griffs bleibt so viel Platz, dass eine Hand darauf passt.
WheelContact nearestGrip(const WheelShape& shape, float scale, Vec3 p);

struct WheelVertex {
    Vec3 position, normal;
};
struct WheelMesh {
    std::vector<WheelVertex> vertices;
    std::vector<uint32_t> indices;
};
WheelMesh buildWheelMesh(const WheelShape& shape);

}  // namespace vra
