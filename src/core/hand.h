// Handdaten unabhängig vom Sensor-SDK, sowie die Lage des Sensors am Headset.
#pragma once

#include <cstdint>

#include "core/config.h"
#include "core/math.h"

namespace vra {

constexpr int kFingers = 5;       // Daumen, Zeige-, Mittel-, Ring-, kleiner Finger
constexpr int kFingerBones = 4;   // Mittelhand, Grund-, Mittel-, Endglied
constexpr int kFingerJoints = 5;  // Anfang der Mittelhand ... Fingerspitze

struct Hand {
    bool left = false;
    float confidence = 0;
    Vec3 palm;
    Vec3 palmNormal{0, -1, 0};  // zeigt aus der Handfläche heraus
    Vec3 joints[kFingers][kFingerJoints];
    float radius[kFingers][kFingerBones] = {};
    Vec3 wrist;
    Vec3 elbow;
    float armRadius = 0.03f;
};

struct HandFrame {
    int count = 0;
    Hand hands[2];
};

Hand transformHand(const Pose& t, const Hand& h);

// Sensorkoordinaten (Meter, Leap-Achsen) -> Bezugssystem:
//  - Sensor am Headset: Kopf (OpenXR VIEW)
//  - Sensor auf dem Tisch/Rig: Sitzposition (OpenXR LOCAL)
Pose sensorPose(const MountConfig& mount);

}  // namespace vra
