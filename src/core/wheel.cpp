#include "core/wheel.h"

#include <array>
#include <memory>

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
    WheelShape s{"BMW M4 GT3", "bmwm4gt3", {}, {}, 8 * kMm, -28 * kMm, {}};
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
    // In derselben Ansicht zwischen Mittelteil und Kranz zu sehen: rechts "+", links "-".
    s.paddle = {path({{70, 56}, {100, 56}, {108, 49}, {111, 28}, {121, 3}, {118, -8}, {110, -13}, {70, -12}}),
                -31 * kMm, 8 * kMm, 106 * kMm, 46 * kMm, -4 * kMm};
    s.holdHeight = 5 * kMm;
    return s;
}

WheelShape dallaraP217() {
    // Aus den Cockpitbildern im Handbuch von iRacing geschätzt (Breite 285 mm angenommen).
    WheelShape s{"Dallara P217 (LMP2)", "dallarap217", {}, {}, 10 * kMm, -30 * kMm, {}};
    s.tubes = bothSides({
        {path({{-127, 46, 0}, {-120, 46, 0}, {-88, 46, 0}}), 14 * kMm},  // Horn mit Tasten
        {path({{-128, -24, 0}, {-78, -12, -4}}), 9 * kMm},               // Speiche
        {path({{-126, 44, 0}, {-128, 22, 0}, {-128, 0, 0}, {-127, -24, 0}, {-123, -46, 0}, {-116, -66, 0}}), 15 * kMm, true},
    });
    s.plate = path({{95, 52}, {62, 67}, {0, 71}, {-62, 67}, {-95, 52}, {-86, 5}, {-79, -20}, {-84, -45}, {-70, -68},
                    {0, -75}, {70, -68}, {84, -45}, {79, -20}, {86, 5}});
    // In den Cockpitbildern nur teilweise zu sehen: beginnt knapp über der Speiche und reicht weit darunter.
    s.paddle = {path({{70, 6}, {102, 6}, {112, -2}, {112, -40}, {104, -62}, {70, -66}}),
                -33 * kMm, 8 * kMm, 103 * kMm, 0, -52 * kMm};
    s.holdHeight = -14 * kMm;
    return s;
}

}  // namespace

namespace {

const std::shared_ptr<const WheelShape>& knownShape(int car) {
    static const std::array<std::shared_ptr<const WheelShape>, kKnownCars> shapes{std::make_shared<const WheelShape>(bmwM4Gt3()),
                                                                                 std::make_shared<const WheelShape>(dallaraP217())};
    return shapes[static_cast<size_t>(std::clamp(car, 0, kKnownCars - 1))];
}

// Wie weit außen der Griff in dieser Höhe verläuft.
float gripWidth(const std::vector<Vec3>& path, float y) {
    float best = 1e9f, x = 0;
    for (const Vec3& p : path) {
        if (std::fabs(p.y - y) < best) best = std::fabs(p.y - y), x = std::fabs(p.x);
    }
    return x;
}

}  // namespace

const WheelShape& wheelShape(int car) { return *knownShape(car); }

void completeShape(WheelPlacement& w) {
    const int car = carFromPath(w.car);
    if (w.grips[0].size() < 2 || w.grips[1].size() < 2) {
        w.shape = car >= 0 ? knownShape(car) : nullptr;
        w.enabled &= w.shape != nullptr;
        return;
    }
    WheelShape shape;
    if (car >= 0) {
        // Kranz wie im Spiel, das Übrige aus dem hinterlegten Lenkrad in passender Größe.
        shape = wheelShape(car);
        const auto rim = std::find_if(shape.tubes.begin(), shape.tubes.end(), [](const WheelTube& t) { return t.grip; });
        const float k = clampf(gripWidth(w.grips[0], shape.holdHeight * 1000) * kMm / std::max(gripWidth(rim->path, shape.holdHeight), 0.05f), 0.8f, 1.25f);
        std::erase_if(shape.tubes, [](const WheelTube& t) { return t.grip; });
        for (WheelTube& tube : shape.tubes) {
            for (Vec3& p : tube.path) p = p * k;
        }
        for (auto* outline : {&shape.plate, &shape.paddle.outline}) {
            for (Vec3& p : *outline) p = p * k;
        }
        shape.holdHeight *= k, shape.paddle.x *= k, shape.paddle.top *= k, shape.paddle.bottom *= k;
    } else {
        shape.name = shape.carPath = w.car;
        float low = 1e9f, high = -1e9f;
        for (const Vec3& p : w.grips[0]) low = std::min(low, p.y * kMm), high = std::max(high, p.y * kMm);
        shape.holdHeight = low < 0 && high > 0 ? 0 : 0.5f * (low + high);
        // Wippen hat fast jeder Rennwagen, und sie liegen dort, wo die Finger hinreichen.
        const float x = gripWidth(w.grips[0], shape.holdHeight * 1000) * kMm, y = shape.holdHeight;
        shape.paddle = {{}, -32 * kMm, 8 * kMm, x - 32 * kMm, y + 40 * kMm, y - 10 * kMm};
    }
    for (const auto& grip : w.grips) {
        WheelTube tube{{}, w.gripRadiusMm * kMm, true};
        for (const Vec3& p : grip) tube.path.push_back(p * kMm);
        shape.tubes.push_back(std::move(tube));
    }
    w.shape = std::make_shared<const WheelShape>(std::move(shape));
}

int carFromPath(std::string_view carPath) {
    for (int car = 0; car < kKnownCars; ++car) {
        // Teilvergleich: Ausführungen wie eine Evo-Version hängen nur etwas an.
        if (carPath.find(wheelShape(car).carPath) != std::string_view::npos) return car;
    }
    return -1;
}

Pose wheelPose(const WheelPlacement& w, float steering) {
    return {axisAngle({0, 1, 0}, radians(w.yawDeg)) * axisAngle({1, 0, 0}, radians(-w.tiltDeg)) * axisAngle({0, 0, 1}, steering),
            {w.xMm * kMm, w.yMm * kMm, w.zMm * kMm}};
}

Vec3 tubeDirection(const WheelTube& tube, size_t i, float t) {
    const Vec3 here = normalizeOr(tube.path[i] - tube.path[i - 1], {0, 1, 0});
    const Vec3 before = i > 1 ? normalizeOr(tube.path[i - 1] - tube.path[i - 2], here) : here;
    const Vec3 after = i + 1 < tube.path.size() ? normalizeOr(tube.path[i + 1] - tube.path[i], here) : here;
    return normalizeOr(lerp(normalizeOr(before + here, here), normalizeOr(after + here, here), t), here);
}

WheelContact nearestGrip(const WheelShape& shape, float scale, Vec3 p) {
    WheelContact best;
    forEachGrip(shape, scale, [&](const WheelTube& tube, size_t i, Vec3 a, Vec3 b, float from, float to) {
        const float t = clampf(dot(p - a, b - a) / dot(b - a, b - a), from, to);
        const Vec3 point = lerp(a, b, t);
        const float distance = length(p - point);
        if (distance < best.distance) best = {point, tubeDirection(tube, i, t), tube.radius * scale, distance};
    });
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
    // Flache Teile: Vorder- und Rückseite als Fächer um einen Punkt innen, dazwischen der Rand.
    const auto plate = [&](const std::vector<Vec3>& outline, Vec3 middlePoint, float front, float back) {
        const auto count = static_cast<uint32_t>(outline.size());
        for (const float z : {front, back}) {
            const Vec3 normal{0, 0, z == front ? 1.0f : -1.0f};
            const auto middle = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back({{middlePoint.x, middlePoint.y, z}, normal});
            for (const Vec3& p : outline) mesh.vertices.push_back({{p.x, p.y, z}, normal});
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t a = middle + 1 + i, b = middle + 1 + (i + 1) % count;
                for (const uint32_t v : {middle, z == front ? a : b, z == front ? b : a}) mesh.indices.push_back(v);
            }
        }
        for (uint32_t i = 0; i < count; ++i) {
            const Vec3 a = outline[i], b = outline[(i + 1) % count];
            const Vec3 normal = normalizeOr(cross(b - a, {0, 0, 1}), {1, 0, 0});
            const auto first = static_cast<uint32_t>(mesh.vertices.size());
            for (const Vec3& p : {a, b}) {
                mesh.vertices.push_back({{p.x, p.y, front}, normal});
                mesh.vertices.push_back({{p.x, p.y, back}, normal});
            }
            quad(first, first + 1, first + 3, first + 2);
        }
    };
    if (!shape.plate.empty()) plate(shape.plate, {}, shape.plateFront, shape.plateBack);
    if (shape.paddle.outline.empty()) return mesh;  // Form unbekannt
    // Die Wippen stehen hier gezogen: So verdecken sie den Finger dahinter in jeder Stellung.
    constexpr float kThick = 3 * kMm;
    const WheelPaddle& paddle = shape.paddle;
    const float back = paddle.back + paddle.travel;
    for (const float side : {1.0f, -1.0f}) {
        std::vector<Vec3> outline = paddle.outline;  // gegen den Uhrzeigersinn, wie das Mittelteil
        if (side > 0) std::reverse(outline.begin(), outline.end());
        for (Vec3& p : outline) p.x *= side;
        plate(outline, {0.5f * (outline.front().x + side * paddle.x), 0.5f * (paddle.top + paddle.bottom), 0}, back + kThick, back);
    }
    return mesh;
}

}  // namespace vra
