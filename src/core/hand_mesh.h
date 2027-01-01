// Rennhandschuh samt Ärmel: wird einmalig berechnet (keine Modelldateien nötig) und danach pro Bild
// über die gemessenen Knochen des Sensors verformt. Form und Aufbau (Knöchelpolster, Klettlasche,
// Stulpe, Falten im Ärmel) entstehen hier, Stoffe und Nähte im Shader.
#pragma once

#include <cstdint>
#include <vector>

#include "core/hand.h"

namespace vra {

constexpr int kArmBone = kFingers * kFingerBones;
constexpr int kElbowBone = kArmBone + 1;  // wie der Arm, aber um die wirkliche Länge des Unterarms verschoben
constexpr int kBones = kElbowBone + 1;

// Maße entlang des Unterarms in mm (z in Ruhehaltung), gemeinsam mit dem Shader genutzt.
constexpr float kStrapStart = 16, kStrapEnd = 38;  // Klettlasche
constexpr float kCuffEnd = 57;                     // Ende der Stulpe, danach Ärmel des Rennanzugs
constexpr float kElbow = 260;
constexpr float kSleeveEnd = 312;                  // bis hierher reicht das Modell, mit gerundetem Ellbogen
// Ab wo der Ärmel ausblendet und wo er ganz weg ist: am Ellbogen oder, auf Wunsch, kurz hinter der Hand.
struct SleeveRange {
    float fade, end;
};
constexpr SleeveRange sleeveRange(bool forearms) { return forearms ? SleeveRange{238, 300} : SleeveRange{95, 150}; }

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

// Wo diese Stelle des Ärmels (mm wie oben) bei der gemessenen Hand liegt, auf der Achse des Unterarms.
Vec3 sleevePoint(const Hand& hand, float z);

// Knochenmatrizen Ruhehaltung -> gemessene Hand. Linke Hände werden dabei gespiegelt.
void computeSkin(const Hand& hand, Mat34 (&skin)[kBones]);

}  // namespace vra
