#include "core/pad.h"

#include <array>

namespace vra {
namespace {

constexpr float kMm = 0.001f;
constexpr float kFingerDepth = 9 * kMm;  // von der gemessenen Fingerspitze bis zur Außenseite des Handschuhs

constexpr PadKey key(const char* name, float column, float row, float columns = 1, float rows = 1) {
    return {name, (column + columns * 0.5f - 2) * kPadPitch, (2.5f - row - rows * 0.5f) * kPadPitch, columns * kPadPitch, rows * kPadPitch};
}
constexpr std::array<PadKey, kPadKeys> kKeys{
    key("0", 0, 4, 2), key("1", 0, 3), key("2", 1, 3), key("3", 2, 3), key("4", 0, 2), key("5", 1, 2),
    key("6", 2, 2), key("7", 0, 1), key("8", 1, 1), key("9", 2, 1), key(",", 2, 4), key("Enter", 3, 3, 1, 2),
    key("+", 3, 1, 1, 2), key("-", 3, 0), key("*", 2, 0), key("/", 1, 0), key("Num", 0, 0)};

Vec3 keyOffset(int index, float scale) {
    const PadKey& k = kKeys[static_cast<size_t>(std::clamp(index, 0, kPadKeys - 1))];
    return {k.x * kMm * scale, k.y * kMm * scale, 0};
}

// Kleine Drehung w, die die Summe |w x q - r|^2 am kleinsten macht; A ist symmetrisch.
struct Normal {
    float a[3][3] = {};
    Vec3 b;
    void add(Vec3 q, Vec3 r) {
        const float v[3] = {q.x, q.y, q.z}, square = dot(q, q);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) a[i][j] += (i == j ? square : 0) - v[i] * v[j];
        b = b + cross(q, r);
    }
    Vec3 solve() const {
        const Vec3 x{a[0][0], a[0][1], a[0][2]}, y{a[1][0], a[1][1], a[1][2]}, z{a[2][0], a[2][1], a[2][2]};
        const float det = dot(x, cross(y, z));
        if (!(std::fabs(det) > 1e-20f)) return {};
        return (cross(y, z) * b.x + cross(z, x) * b.y + cross(x, y) * b.z) * (1 / det);
    }
};

float degrees(float rad) { return rad * 180 / kPi; }

}  // namespace

std::span<const PadKey, kPadKeys> padKeys() { return kKeys; }

Pose padPose(const PadPlacement& p) {
    return {axisAngle({1, 0, 0}, radians(-p.tiltDeg)) * axisAngle({0, 1, 0}, radians(p.leanDeg)) * axisAngle({0, 0, 1}, radians(p.turnDeg)),
            {p.xMm * kMm, p.yMm * kMm, p.zMm * kMm}};
}

Vec3 padKeyPoint(const PadPlacement& p, int index) { return transform(padPose(p), keyOffset(index, p.sizePercent * 0.01f)); }

PadPlacement fitPad(const PadPlacement& current, std::span<const PadTap> taps) {
    if (taps.empty()) return current;
    const float scale = current.sizePercent * 0.01f, share = 1.0f / static_cast<float>(taps.size());
    Vec3 keys, tips;
    for (const PadTap& tap : taps) {
        keys = keys + keyOffset(tap.key, scale) * share;
        tips = tips + tap.tip * share;
    }
    // Die bisherige Ausrichtung zählt schwach mit. So bleibt sie erhalten, solange zu wenige Tasten
    // gedrückt wurden, um sie zu bestimmen.
    constexpr float kKeep = 8 * kMm;
    const Quat before = padPose(current).q;
    Quat q = before;
    for (int pass = 0; pass < 40; ++pass) {
        Normal normal;
        for (const PadTap& tap : taps) {
            const Vec3 turned = rotate(q, keyOffset(tap.key, scale) - keys);
            normal.add(turned, tap.tip - tips - turned);
        }
        for (const Vec3 axis : {Vec3{kKeep, 0, 0}, Vec3{0, kKeep, 0}, Vec3{0, 0, kKeep}}) {
            const Vec3 turned = rotate(q, axis);
            normal.add(turned, rotate(before, axis) - turned);
        }
        const Vec3 step = normal.solve();
        const float angle = length(step);
        if (!(angle > 1e-6f)) break;
        q = axisAngle(step, std::min(angle, 1.0f)) * q;
    }

    PadPlacement out = current;
    const Vec3 z = rotate(q, {0, 0, 1});
    const float lean = std::asin(clampf(z.x, -1, 1)), tilt = std::atan2(z.y, z.z);
    const Quat turn = conjugate(axisAngle({1, 0, 0}, -tilt) * axisAngle({0, 1, 0}, lean)) * q;
    out.leanDeg = degrees(lean);
    out.tiltDeg = degrees(tilt);
    out.turnDeg = degrees(std::remainder(2 * std::atan2(turn.z, turn.w), 2 * kPi));
    const Vec3 p = tips - rotate(q, keys) - z * kFingerDepth;
    out.xMm = p.x / kMm;
    out.yMm = p.y / kMm;
    out.zMm = p.z / kMm;
    return out;
}

}  // namespace vra
