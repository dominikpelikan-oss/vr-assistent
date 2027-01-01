// Gerechnetes Cockpit für die Lenkradsuche: Lenkrad aus Rohren und einer Platte, dahinter Armaturenbrett,
// Türen und Strecke. Jeder Bildpunkt ist ein Strahl.
#pragma once

#include <random>

#include "core/wheel_finder.h"

namespace vra::test {

struct Cockpit {
    WheelShape wheel;
    Pose column;             // ohne Lenkeinschlag
    bool flatDash = false;   // Armaturenbrett liegt genau parallel hinter dem Lenkrad
    bool showWheel = true;
};

// Rundes, geschüsseltes Lenkrad mit drei Speichen, wie es das Programm nicht kennt.
inline WheelShape roundWheel() {
    WheelShape s;
    s.name = s.carPath = "rund";
    WheelTube rim{{}, 0.016f, true};
    for (int i = 0; i <= 48; ++i) {
        const float a = 2 * kPi * i / 48 - kPi / 2;  // Anfang und Ende liegen unten, dort greift niemand
        rim.path.push_back({0.165f * std::cos(a), 0.165f * std::sin(a), 0});
    }
    s.tubes.push_back(rim);
    for (const float a : {0.0f, 180.0f, 270.0f}) {
        const Vec3 out{std::cos(radians(a)), std::sin(radians(a)), 0};
        for (const float side : {-0.012f, 0.0f, 0.012f}) {
            const Vec3 across{-out.y * side, out.x * side, 0};
            s.tubes.push_back({{out * 0.155f + across + Vec3{0, 0, -0.01f}, out * 0.05f + across + Vec3{0, 0, -0.05f}}, 0.008f, false});
        }
    }
    for (int i = 0; i < 12; ++i) s.plate.push_back({0.055f * std::cos(2 * kPi * i / 12), 0.055f * std::sin(2 * kPi * i / 12), 0});
    s.plateFront = -0.045f;
    s.plateBack = -0.07f;
    return s;
}

inline float hitTube(Vec3 o, Vec3 d, Vec3 a, Vec3 b, float r) {  // Strahl gegen Kapsel
    const Vec3 ba = b - a, oa = o - a;
    const float baba = dot(ba, ba), bard = dot(ba, d), baoa = dot(ba, oa), rdoa = dot(d, oa), oaoa = dot(oa, oa), dd = dot(d, d);
    const float ka = baba * dd - bard * bard, kb = baba * rdoa - baoa * bard, kc = baba * oaoa - baoa * baoa - r * r * baba;
    const float h = kb * kb - ka * kc;
    if (h >= 0 && ka > 1e-12f) {
        const float t = (-kb - std::sqrt(h)) / ka, y = baoa + t * bard;
        if (y > 0 && y < baba) return t;
        const Vec3 oc = y <= 0 ? oa : o - b;
        const float b2 = dot(d, oc), c2 = dot(oc, oc) - r * r, h2 = b2 * b2 - dd * c2;
        if (h2 > 0) return (-b2 - std::sqrt(h2)) / dd;
    }
    return 1e9f;
}

inline DepthImage look(const Cockpit& c, const Pose& eye, float steering, int size, std::mt19937& random) {
    DepthImage image;
    image.size = size;
    image.eye = eye;
    image.left = -1.2f, image.right = 1.0f, image.up = 1.0f, image.down = -1.25f;
    image.steering = steering;
    image.z.resize(static_cast<size_t>(size) * size);
    const Pose wheel = c.column * Pose{axisAngle({0, 0, 1}, steering), {}}, toWheel = inverse(wheel) * eye;
    std::normal_distribution<float> noise(0, 0.0004f);
    struct Plane { Pose at; float x, y; };
    std::vector<Plane> planes{
        {{{}, {0, -0.5f, -1.4f}}, 1.5f, 0.28f},                                        // Spritzwand unter der Scheibe
        {{axisAngle({0, 1, 0}, radians(90)), {-0.65f, -0.4f, -0.6f}}, 1.0f, 0.35f},    // Türen
        {{axisAngle({0, 1, 0}, radians(-90)), {0.75f, -0.4f, -0.6f}}, 1.0f, 0.35f},
        {{axisAngle({1, 0, 0}, radians(-90)), {0, -0.85f, -0.5f}}, 1.0f, 1.0f},        // Boden
        {{axisAngle({1, 0, 0}, radians(-60)), {0, -0.22f, -0.95f}}, 0.9f, 0.14f},      // Armaturenbrett
    };
    planes.push_back({c.column * Pose{c.flatDash ? Quat{} : axisAngle({1, 0, 0}, 0.2f), {0, 0.02f, -0.13f}}, 0.19f, 0.10f});  // Anzeigen
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const Vec3 d{image.left + (x + 0.5f) / size * (image.right - image.left), image.up - (y + 0.5f) / size * (image.up - image.down), -1};
            float best = 1e9f;
            for (const Plane& p : planes) {
                const Pose to = inverse(p.at) * eye;
                const Vec3 o = to.p, r = rotate(to.q, d);
                const float t = -o.z / r.z;
                const Vec3 h = o + r * t;
                if (t > 0.05f && t < best && std::fabs(h.x) < p.x && std::fabs(h.y) < p.y) best = t;
            }
            const Vec3 o = toWheel.p, r = rotate(toWheel.q, d);
            const float near = -o.z / r.z;
            const Vec3 middle = o + r * near;
            if (c.showWheel && std::hypot(middle.x, middle.y) < 0.3f) {
                for (const WheelTube& tube : c.wheel.tubes) {
                    for (size_t i = 1; i < tube.path.size(); ++i) best = std::min(best, hitTube(o, r, tube.path[i - 1], tube.path[i], tube.radius));
                }
                const float t = (c.wheel.plateFront - o.z) / r.z;
                const Vec3 h = o + r * t;
                bool inside = false;
                const auto& plate = c.wheel.plate;
                for (size_t i = 0, j = plate.size() - 1; i < plate.size(); j = i++) {
                    if ((plate[i].y > h.y) != (plate[j].y > h.y) && h.x < (plate[j].x - plate[i].x) * (h.y - plate[i].y) / (plate[j].y - plate[i].y) + plate[i].x) inside = !inside;
                }
                if (inside) best = std::min(best, t);
            }
            image.z[static_cast<size_t>(y) * size + x] = best < 50 ? best * (1 + noise(random)) : 0;
        }
    }
    return image;
}

}  // namespace vra::test
