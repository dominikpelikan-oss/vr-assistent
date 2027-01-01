// Hände und Telemetrie zum Testen, gemeinsam genutzt von Kern-Tests, Vorschau und Attrappen.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "core/calibration.h"
#include "core/driver_hand.h"
#include "core/hand_mesh.h"
#include "core/wheel.h"

namespace vra::test {

inline Hand curled(float fingers, float thumb) { return curledHand(fingers, thumb); }
inline Hand mirrored(const Hand& h) { return mirroredHand(h); }
// error: so ungenau misst der Sensor.
inline Hand handAtWheel(const Hand& right, bool left, int car, Vec3 error) {
    return vra::handAtWheel(right, left, wheelShape(car), 1, error);
}

// Speicherabbild, wie iRacing es bereitstellt: zwei Datensätze, der zweite ist der neuere.
inline std::vector<uint8_t> telemetry(const std::string& carPath, float steering, bool onTrack, int32_t services = 0, float fuel = 0, int32_t gear = 0,
                                      const std::vector<std::pair<std::string, float>>& more = {}, const std::string& driver = {}) {
    const std::string info =
        "---\nWeekendInfo:\n TrackName: test\nDriverInfo:\n DriverCarIdx: 12\n DriverHeadPosX: 0.0\n Drivers:\n"
        " - CarIdx: 1\n   UserName: A\n   CarPath: mx5 mx52016\n"
        " - CarIdx: 12\n   UserName: B\n   CarPath: " + carPath + "\n" + driver + "   CarClassID: 1\n"
        " - CarIdx: 120\n   UserName: C\n   CarPath: formulavee\n...\n";
    const int count = 6 + static_cast<int>(more.size()), kVariables = 144 * count, kBuffer = 24 + 4 * static_cast<int>(more.size());
    constexpr int kHeader = 112;
    const int infoAt = kHeader + kVariables, buffers = infoAt + 4096;
    std::vector<uint8_t> memory(static_cast<size_t>(buffers) + 2 * kBuffer);
    const auto put = [&memory](int at, auto value) { std::memcpy(memory.data() + at, &value, sizeof(value)); };
    const int32_t header[] = {2, 1, 60, 1, 4096, infoAt, count, kHeader, 2, kBuffer, 0, 0, 700, buffers, 0, 0, 701, buffers + kBuffer};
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
    variable(5, 2, 20, "Gear");
    for (size_t i = 0; i < more.size(); ++i) {
        const int at = 24 + 4 * static_cast<int>(i);
        variable(6 + static_cast<int>(i), 4, at, more[i].first.c_str());
        put(buffers + kBuffer + at, more[i].second);
    }
    put(buffers + 8, 99.0f);  // veralteter Datensatz
    put(buffers + kBuffer, static_cast<uint8_t>(onTrack));
    put(buffers + kBuffer + 8, steering);
    put(buffers + kBuffer + 12, services);
    put(buffers + kBuffer + 16, fuel);
    put(buffers + kBuffer + 20, gear);
    return memory;
}

// Fahrt zum Kalibrieren. Alles ergibt sich aus der Uhrzeit, damit Attrappe, Sensor und Brille
// zusammenpassen, obwohl sie nichts voneinander wissen. Lenkrad und Sensor stehen woanders als in den
// Grundeinstellungen.
inline float steeringAt(double seconds) {
    return static_cast<float>(0.8 * std::sin(std::fmod(seconds * 1.1, 2 * 3.14159265358979)) + 0.1 * std::sin(std::fmod(seconds * 3.1, 2 * 3.14159265358979)));
}
inline Pose lookingHead(double seconds) {
    const auto wave = [seconds](double speed) { return static_cast<float>(std::sin(std::fmod(seconds * speed, 2 * 3.14159265358979))); };
    return {axisAngle({0, 1, 0}, 0.35f * wave(0.7)) * axisAngle({1, 0, 0}, -0.1f + 0.22f * wave(1.3)), {0.03f * wave(0.5), 0.01f, -0.02f * wave(1.0)}};
}
inline RealWheel rigWheel() {
    RealWheel w;
    w.xMm = 25, w.yMm = -310, w.zMm = -470, w.tiltDeg = 28, w.yawDeg = -4;
    return w;
}
// Und dort steht das Lenkrad im Spiel, wenn die Attrappe ein Cockpit zeichnet.
inline WheelPlacement gameWheel() {
    WheelPlacement w;
    w.xMm = -15, w.yMm = -285, w.zMm = -500, w.tiltDeg = 22;
    return w;
}
inline MountConfig rigMount() {
    MountConfig m;
    m.xMm = 12, m.yMm = -25, m.zMm = -80, m.tiltDownDeg = 9, m.yawDeg = -4, m.rollDeg = 3;
    return m;
}

}  // namespace vra::test
