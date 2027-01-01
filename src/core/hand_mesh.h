// Rennhandschuh: wird einmalig aus einer Distanzfunktion erzeugt (keine Modelldateien nötig)
// und danach pro Bild über die gemessenen Knochen des Sensors verformt. Form und Aufbau
// (Knöchelpolster, Klettlasche, Stulpe) entstehen hier, Stoffe und Nähte im Shader.
#pragma once

#include <cstdint>
#include <vector>

#include "core/hand.h"

namespace vra {

constexpr int kArmBone = kFingers * kFingerBones;
constexpr int kBones = kArmBone + 1;

// Maße entlang des Unterarms in mm (z in Ruhehaltung), gemeinsam mit dem Shader genutzt.
constexpr float kStrapStart = 16, kStrapEnd = 38;  // Klettlasche
constexpr float kCuffEnd = 57;                     // Ende der Stulpe, danach Ärmel des Rennanzugs
constexpr float kSleeveFade = 95, kSleeveEnd = 150;  // ab hier blendet der Ärmel aus bzw. ist er weg

struct HandVertex {
    Vec3 position;       // rechte Hand in Ruhehaltung, Meter, Handgelenk im Ursprung
    Vec3 normal;
    float pad;           // Abstand zum Rand des Knöchelpolsters in mm, innen positiv
    float joint;         // Lage entlang des Fingers: 0 Knöchel, 1 Mittelgelenk, 2 Endgelenk, 3 Spitze
    float occlusion;     // Umgebungslicht: 1 frei, 0 verdeckt
    float side;          // Bogenlänge ab der Fingerseite in mm: + Handrücken, - Innenseite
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
