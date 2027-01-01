#include "core/wheel.h"

#include <array>

namespace vra {
namespace {

constexpr float kMm = 0.001f;

std::vector<Vec3> path(std::initializer_list<Vec3> mm) {
    std::vector<Vec3> out;
    for (const Vec3& p : mm) out.push_back(p * kMm);
    return out;
}

// Ergänzt zu jedem Teil sein Spiegelbild auf der rechten Seite.
std::vector<WheelTube> bothSides(std::vector<WheelTube> left) {
    std::vector<WheelTube> out = left;
    for (WheelTube tube : left) {
        for (Vec3& p : tube.path) p.x = -p.x;
        out.push_back(std::move(tube));
    }
    return out;
}

WheelShape bmwM4Gt3() {
    // Abgemessen an der Frontansicht des Serienlenkrads (308 mm breit).
    WheelShape s{"BMW M4 GT3", "bmwm4gt3", {}, {}, 8 * kMm, -28 * kMm};
    s.tubes = bothSides({
        {path({{-119, 71, 0}, {-109, 86, 0}, {-86, 76, 0}, {-58, 60, 0}}), 12 * kMm},  // Horn mit Tasten
        {path({{-126, 60, 0}, {-119, 71, 0}}), 9 * kMm},                               // Daumenrad
        {path({{-136, 21, 0}, {-85, 21, -4}}), 11 * kMm},                              // Speiche
        {path({{-128, -52, 0}, {-95, -55, -4}}), 10 * kMm},
    });
    WheelTube rim{path({{-128, 58, 0}, {-134, 37, 0}, {-139, 17, 0}, {-140, -2, 0}, {-139, -21, 0}, {-135, -41, 0},
                        {-130, -58, 0}, {-121, -77, 0}, {-106, -91, 0}, {-78, -99, 0}, {-39, -101, 0}, {0, -102, 0}}),
                  14.5f * kMm, true};
    for (size_t i = rim.path.size() - 1; i-- > 0;) rim.path.push_back({-rim.path[i].x, rim.path[i].y, rim.path[i].z});
    s.tubes.push_back(rim);
    s.plate = path({{78, 82}, {39, 70}, {-39, 70}, {-78, 82}, {-80, 25}, {-95, -21}, {-103, -49}, {-78, -60},
                    {-16, -68}, {16, -68}, {78, -60}, {103, -49}, {95, -21}, {80, 25}});
    return s;
}

WheelShape dallaraP217() {
    // Aus den Cockpitbildern im Handbuch von iRacing geschätzt (Breite 285 mm angenommen).
    WheelShape s{"Dallara P217 (LMP2)", "dallarap217", {}, {}, 10 * kMm, -30 * kMm};
    s.tubes = bothSides({
        {path({{-127, 46, 0}, {-120, 46, 0}, {-88, 46, 0}}), 14 * kMm},  // Horn mit Tasten
        {path({{-128, -24, 0}, {-78, -12, -4}}), 9 * kMm},               // Speiche
        {path({{-126, 44, 0}, {-128, 22, 0}, {-128, 0, 0}, {-127, -24, 0}, {-123, -46, 0}, {-116, -66, 0}}), 15 * kMm, true},
    });
    s.plate = path({{95, 52}, {62, 67}, {0, 71}, {-62, 67}, {-95, 52}, {-86, 5}, {-79, -20}, {-84, -45}, {-70, -68},
                    {0, -75}, {70, -68}, {84, -45}, {79, -20}, {86, 5}});
    return s;
}

}  // namespace

const WheelShape& wheelShape(int car) {
    static const std::array<WheelShape, kCars> shapes{bmwM4Gt3(), dallaraP217()};
    return shapes[static_cast<size_t>(std::clamp(car, 0, kCars - 1))];
}

int carFromPath(std::string_view carPath) {
    for (int car = 0; car < kCars; ++car) {
        // Teilvergleich: Ausführungen wie eine Evo-Version hängen nur etwas an.
        if (carPath.find(wheelShape(car).carPath) != std::string_view::npos) return car;
    }
    return -1;
}

Pose wheelPose(const WheelPlacement& w, float steering) {
    return {axisAngle({1, 0, 0}, radians(-w.tiltDeg)) * axisAngle({0, 0, 1}, steering),
            {w.xMm * kMm, w.yMm * kMm, w.zMm * kMm}};
}

WheelContact nearestGrip(const WheelShape& shape, float scale, Vec3 p) {
    constexpr float kEndMargin = 42 * kMm;  // halbe Handbreite
    WheelContact best;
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
            if (from >= to) continue;
            const float t = clampf(dot(p - a, b - a) / (len * len), from, to);
            const Vec3 point = lerp(a, b, t);
            const float distance = length(p - point);
            if (distance >= best.distance) continue;
            // Richtung über die Knicke der Linie hinweg glätten, sonst springt die Hand beim Gleiten.
            const Vec3 before = i > 1 ? tube.path[i - 1] - tube.path[i - 2] : tube.path[i] - tube.path[i - 1];
            const Vec3 after = i + 1 < tube.path.size() ? tube.path[i + 1] - tube.path[i] : tube.path[i] - tube.path[i - 1];
            const Vec3 here = (b - a) * (1 / len);
            const Vec3 start = normalizeOr(normalizeOr(before, here) + here, here);
            const Vec3 end = normalizeOr(normalizeOr(after, here) + here, here);
            best = {point, normalizeOr(lerp(start, end, t), here), tube.radius * scale, distance};
        }
    }
    return best;
}

WheelMesh buildWheelMesh(const WheelShape& shape) {
    WheelMesh mesh;
    constexpr int kAround = 20, kCapRings = 4;
    const auto quad = [&mesh](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        for (const uint32_t i : {a, b, c, a, c, d}) mesh.indices.push_back(i);
    };
    for (const WheelTube& tube : shape.tubes) {
        // Ringe entlang der Mittellinie, an den Enden halbkugelig geschlossen.
        const size_t n = tube.path.size();
        const auto direction = [&](size_t i) {
            const Vec3 a = i > 0 ? normalizeOr(tube.path[i] - tube.path[i - 1], {}) : Vec3{};
            const Vec3 b = i + 1 < n ? normalizeOr(tube.path[i + 1] - tube.path[i], {}) : Vec3{};
            return normalizeOr(a + b, {0, 1, 0});
        };
        const auto base = static_cast<uint32_t>(mesh.vertices.size());
        uint32_t rings = 0;
        const auto ring = [&](Vec3 center, Vec3 dir, float lean) {  // lean: -90° .. 90° entlang der Kappe
            const Vec3 front = normalizeOr(Vec3{0, 0, 1} - dir * dir.z, {1, 0, 0}), side = cross(dir, front);
            for (int k = 0; k < kAround; ++k) {
                const float angle = 2 * kPi * k / kAround;
                const Vec3 normal = (front * std::cos(angle) + side * std::sin(angle)) * std::cos(lean) + dir * std::sin(lean);
                mesh.vertices.push_back({center + normal * tube.radius, normal});
            }
            ++rings;
        };
        for (int c = kCapRings; c > 0; --c) ring(tube.path[0], direction(0), -kPi / 2 * c / kCapRings);
        for (size_t i = 0; i < n; ++i) ring(tube.path[i], direction(i), 0);
        for (int c = 1; c <= kCapRings; ++c) ring(tube.path[n - 1], direction(n - 1), kPi / 2 * c / kCapRings);
        for (uint32_t r = 0; r + 1 < rings; ++r) {
            for (uint32_t k = 0; k < kAround; ++k) {
                const uint32_t a = base + r * kAround + k, b = base + r * kAround + (k + 1) % kAround;
                quad(a, b, b + kAround, a + kAround);
            }
        }
    }
    // Mittelteil: Vorder- und Rückseite als Fächer um die Mitte, dazwischen der Rand.
    const auto count = static_cast<uint32_t>(shape.plate.size());
    for (const float z : {shape.plateFront, shape.plateBack}) {
        const Vec3 normal{0, 0, z > 0 ? 1.0f : -1.0f};
        const auto middle = static_cast<uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back({{0, 0, z}, normal});
        for (const Vec3& p : shape.plate) mesh.vertices.push_back({{p.x, p.y, z}, normal});
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t a = middle + 1 + i, b = middle + 1 + (i + 1) % count;
            for (const uint32_t v : {middle, z > 0 ? a : b, z > 0 ? b : a}) mesh.indices.push_back(v);
        }
    }
    for (uint32_t i = 0; i < count; ++i) {
        const Vec3 a = shape.plate[i], b = shape.plate[(i + 1) % count];
        const Vec3 normal = normalizeOr(cross(b - a, {0, 0, 1}), {1, 0, 0});
        const auto first = static_cast<uint32_t>(mesh.vertices.size());
        for (const Vec3& p : {a, b}) {
            mesh.vertices.push_back({{p.x, p.y, shape.plateFront}, normal});
            mesh.vertices.push_back({{p.x, p.y, shape.plateBack}, normal});
        }
        quad(first, first + 1, first + 3, first + 2);
    }
    return mesh;
}

}  // namespace vra
