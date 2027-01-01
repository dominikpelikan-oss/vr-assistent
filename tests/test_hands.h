// Hände und Telemetrie zum Testen, gemeinsam genutzt von Kern-Tests, Vorschau und Attrappen.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "core/hand_mesh.h"
#include "core/wheel.h"

namespace vra::test {

// Ruhehand mit gebeugten Fingern (Winkel je Gelenk, Radiant, negativ = zur Handfläche).
inline Hand curled(float fingers, float thumb) {
    Hand h = bindHand();
    for (int f = 0; f < kFingers; ++f) {
        const Vec3 axis = f == 0 ? Vec3{0.2f, 0.9f, -0.3f} : Vec3{1, 0, 0};
        float angle = 0;
        Vec3 old = h.joints[f][1], fresh = old;
        for (int j = 2; j < kFingerJoints; ++j) {
            angle += f == 0 ? thumb : fingers;
            const Vec3 bone = h.joints[f][j] - old;
            old = h.joints[f][j];
            fresh = fresh + rotate(axisAngle(axis, angle), bone);
            h.joints[f][j] = fresh;
        }
    }
    return h;
}

inline Hand mirrored(Hand h) {
    h.left = !h.left;
    for (auto& finger : h.joints)
        for (Vec3& j : finger) j.x = -j.x;
    for (Vec3* v : {&h.palm, &h.palmNormal, &h.wrist, &h.elbow}) v->x = -v->x;
    return h;
}

// Hand auf Viertel-vor- bzw. Viertel-nach-Position am Lenkrad, im Bezugssystem des Lenkrads und
// um error neben dem Griff, so ungenau wie ein Sensor misst.
inline Hand handAtWheel(const Hand& right, bool left, int car, Vec3 error) {
    const Vec3 grip = nearestGrip(wheelShape(car), 1, {0.2f, 0.005f, 0}).point;
    // Handrücken nach außen und etwas zum Fahrer, Finger nach vorne um den Griff.
    const Quat q = axisAngle({1, 0, 0}, 0.3f) * axisAngle({0, 1, 0}, -0.5f) * fromAxes({0, -1, 0}, {1, 0, 0}, {0, 0, 1});
    const Vec3 knuckles = lerp(right.joints[2][1], right.joints[3][1], 0.5f);
    Hand h = transformHand({q, grip + Vec3{0.027f, 0, 0} + error - rotate(q, knuckles)}, right);
    h.elbow = h.wrist + normalizeOr({0.15f, -0.75f, 0.65f}, {}) * length(h.elbow - h.wrist);  // Ellbogen tiefer
    return left ? mirrored(h) : h;
}

// Speicherabbild, wie iRacing es bereitstellt: zwei Datensätze, der zweite ist der neuere.
inline std::vector<uint8_t> telemetry(const std::string& carPath, float steering, bool onTrack, int32_t services = 0, float fuel = 0) {
    const std::string info =
        "---\nWeekendInfo:\n TrackName: test\nDriverInfo:\n DriverCarIdx: 12\n DriverHeadPosX: 0.0\n Drivers:\n"
        " - CarIdx: 1\n   UserName: A\n   CarPath: mx5 mx52016\n"
        " - CarIdx: 12\n   UserName: B\n   CarPath: " + carPath + "\n   CarClassID: 1\n"
        " - CarIdx: 120\n   UserName: C\n   CarPath: formulavee\n...\n";
    constexpr int kVariables = 144 * 5;
    constexpr int kHeader = 112, kBuffer = 24;
    const int infoAt = kHeader + kVariables, buffers = infoAt + 4096;
    std::vector<uint8_t> memory(static_cast<size_t>(buffers) + 2 * kBuffer);
    const auto put = [&memory](int at, auto value) { std::memcpy(memory.data() + at, &value, sizeof(value)); };
    const int32_t header[] = {2, 1, 60, 1, 4096, infoAt, 5, kHeader, 2, kBuffer, 0, 0, 700, buffers, 0, 0, 701, buffers + kBuffer};
    std::memcpy(memory.data(), header, sizeof(header));
    std::memcpy(memory.data() + infoAt, info.data(), info.size());
    const auto variable = [&](int index, int32_t type, int32_t offset, const char* name) {
        const int at = kHeader + index * 144;
        put(at, type);
        put(at + 4, offset);
        put(at + 8, int32_t{1});
        std::memcpy(memory.data() + at + 16, name, std::strlen(name));
    };
    variable(0, 1, 0, "IsOnTrack");
    variable(1, 1, 1, "IsOnTrackCar");
    variable(2, 4, 8, "SteeringWheelAngle");
    variable(3, 3, 12, "PitSvFlags");
    variable(4, 4, 16, "PitSvFuel");
    put(buffers + 8, 99.0f);  // veralteter Datensatz
    put(buffers + kBuffer, static_cast<uint8_t>(onTrack));
    put(buffers + kBuffer + 8, steering);
    put(buffers + kBuffer + 12, services);
    put(buffers + kBuffer + 16, fuel);
    return memory;
}

}  // namespace vra::test
