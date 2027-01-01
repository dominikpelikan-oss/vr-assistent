#include "core/hand.h"

namespace vra {

Hand transformHand(const Pose& t, const Hand& h) {
    Hand r = h;
    r.palm = transform(t, h.palm);
    r.palmNormal = rotate(t.q, h.palmNormal);
    r.wrist = transform(t, h.wrist);
    r.elbow = transform(t, h.elbow);
    for (int f = 0; f < kFingers; ++f) {
        for (int j = 0; j < kFingerJoints; ++j) {
            r.joints[f][j] = transform(t, h.joints[f][j]);
        }
    }
    return r;
}

Pose sensorPose(const MountConfig& m) {
    Pose pose;
    pose.p = {m.xMm * 0.001f, m.yMm * 0.001f, m.zMm * 0.001f};
    // Positive Neigung = Sensor schaut weiter nach unten.
    const Quat user = axisAngle({0, 1, 0}, radians(m.yawDeg)) *
                      axisAngle({1, 0, 0}, radians(-m.tiltDownDeg)) *
                      axisAngle({0, 0, 1}, radians(m.rollDeg));
    if (m.type == MountType::Headset) {
        // Der Leap-Sensor misst entlang +y von seiner Oberfläche weg. Am Headset ist das
        // die Blickrichtung (-z). Die Kamera-Oberkante zeigt nach oben, daher:
        //   Leap (x, y, z) -> Kopf (-x, -z, -y)
        const Quat base = fromAxes({-1, 0, 0}, {0, 0, -1}, {0, -1, 0});
        const Quat flip = m.flipped ? axisAngle({0, 0, 1}, kPi) : Quat{};
        pose.q = user * flip * base;
    } else {
        // Auf dem Tisch stimmen die Achsen schon überein (y = oben, z = zum Fahrer).
        const Quat flip = m.flipped ? axisAngle({0, 1, 0}, kPi) : Quat{};
        pose.q = user * flip;
    }
    return pose;
}

}  // namespace vra
