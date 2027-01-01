// Lenkräder der unterstützten Autos: Form, Lage im Raum und ein Modell zum Verdecken der Hände.
//
// Bezugssystem des Lenkrads: Drehachse im Ursprung, x = rechts, y = oben, z = zum Fahrer.
#pragma once

#include <cstdint>
#include <string>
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

// Schaltwippe der rechten Seite, die linke ist ihr Spiegelbild. Die Finger liegen an ihrer Rückseite.
struct WheelPaddle {
    std::vector<Vec3> outline;    // von vorne gesehen
    float back = 0, travel = 0;   // Rückseite in Ruhe (z) und Weg beim Ziehen
    float x = 0, top = 0, bottom = 0;  // Linie, an der die Finger ziehen
};

struct WheelShape {
    std::string name;
    std::string carPath;  // so nennt iRacing das Auto
    std::vector<WheelTube> tubes;
    std::vector<Vec3> plate;  // Umriss des Mittelteils, von der Mitte aus überall einsehbar
    float plateFront = 0, plateBack = 0;
    WheelPaddle paddle;
    float holdHeight = 0;     // hier greifen die Hände für gewöhnlich (y)
};

const WheelShape& wheelShape(int car);      // bekannte Autos
int carFromPath(std::string_view carPath);  // -1: keines davon
// Bestimmt w.shape aus dem bekannten Lenkrad des Autos und den gefundenen Griffen.
void completeShape(WheelPlacement& w);

// steering in Radiant, positiv = nach links eingeschlagen (wie SteeringWheelAngle von iRacing).
Pose wheelPose(const WheelPlacement& placement, float steering);

struct WheelContact {
    Vec3 point;    // nächster Punkt auf der Mittellinie
    Vec3 tangent;  // Richtung der Mittellinie dort
    float radius = 0;
    float distance = 1e9f;  // zur Mittellinie
};
// Richtung des Rohrs auf dem Stück von path[i - 1] nach path[i], über die Knicke hinweg geglättet.
// Sonst springt die Hand, wenn sie daran entlanggleitet.
Vec3 tubeDirection(const WheelTube& tube, size_t i, float t);

// Ruft für jedes Stück eines Griffs fn(Rohr, i, Anfang, Ende, von, bis) auf. Zwischen von und bis (0..1)
// bleibt zu den Enden des Griffs so viel Platz, dass eine Hand darauf passt.
template <class Fn>
void forEachGrip(const WheelShape& shape, float scale, Fn&& fn) {
    constexpr float kEndMargin = 0.042f;  // halbe Handbreite
    for (const WheelTube& tube : shape.tubes) {
        if (!tube.grip) continue;
        float total = 0;
        for (size_t i = 1; i < tube.path.size(); ++i) total += length(tube.path[i] - tube.path[i - 1]) * scale;
        const float margin = std::min(kEndMargin, total * 0.5f - 1e-4f);
        float along = 0;
        for (size_t i = 1; i < tube.path.size(); ++i) {
            const Vec3 a = tube.path[i - 1] * scale, b = tube.path[i] * scale;
            const float len = length(b - a), from = clampf((margin - along) / len, 0, 1),
                        to = clampf((total - margin - along) / len, 0, 1);
            along += len;
            if (from < to) fn(tube, i, a, b, from, to);
        }
    }
}

// Nächste Griffstelle, an die eine Hand passt.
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
