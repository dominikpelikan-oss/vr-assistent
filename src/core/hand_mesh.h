// Handschuh-Modell: wird einmalig aus einer Distanzfunktion erzeugt (keine Modelldateien nötig)
// und danach pro Bild über die gemessenen Knochen des Sensors verformt.
#pragma once

#include <cstdint>
#include <vector>

#include "core/hand.h"

namespace vra {

constexpr int kArmBone = kFingers * kFingerBones;
constexpr int kBones = kArmBone + 1;

struct HandVertex {
    Vec3 position;       // rechte Hand in Ruhehaltung, Meter, Handgelenk im Ursprung
    Vec3 normal;
    float color[4];      // r: Akzentmuster (Kante bei 0.5), g: Helligkeit, b: Glanz, a: Deckkraft
    uint8_t bones[4];
    uint8_t weights[4];  // Summe 255
};

struct HandMesh {
    std::vector<HandVertex> vertices;
    std::vector<uint32_t> indices;
};

// Rechte Hand in Ruhehaltung (Handfläche nach unten, Finger nach -z).
Hand bindHand();

HandMesh buildHandMesh();

// Knochenmatrizen Ruhehaltung -> gemessene Hand. Linke Hände werden dabei gespiegelt.
void computeSkin(const Hand& hand, Mat34 (&skin)[kBones]);

}  // namespace vra
