// Kleine Mathe-Bibliothek. Konvention wie in OpenXR:
// rechtshändig, x = rechts, y = oben, -z = vorne, Einheiten in Metern.
#pragma once

#include <algorithm>
#include <cmath>

namespace vra {

constexpr float kPi = 3.14159265358979f;
inline float radians(float deg) { return deg * kPi / 180.0f; }
inline float clampf(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }

// Normiert a; ist a (fast) null, kommt stattdessen fallback zurück.
inline Vec3 normalizeOr(Vec3 a, Vec3 fallback) {
    const float l = length(a);
    return l > 1e-6f ? a * (1.0f / l) : fallback;
}

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};

inline Quat operator*(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Vec3 rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}
inline Quat axisAngle(Vec3 axis, float rad) {
    const Vec3 n = normalizeOr(axis, {0, 1, 0});
    const float s = std::sin(rad * 0.5f);
    return {n.x * s, n.y * s, n.z * s, std::cos(rad * 0.5f)};
}

// Kürzeste Drehung, die die Richtung a auf b bringt (beide normiert).
inline Quat rotationBetween(Vec3 a, Vec3 b) {
    const Vec3 axis = cross(a, b);
    return axisAngle(length(axis) > 1e-6f ? axis : Vec3{1, 0, 0}, std::atan2(length(axis), dot(a, b)));
}
// Überblendung zweier Drehungen auf dem kürzeren Weg.
inline Quat blend(Quat a, Quat b, float t) {
    const float s = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0 ? -t : t;
    const Quat q{a.x * (1 - t) + b.x * s, a.y * (1 - t) + b.y * s, a.z * (1 - t) + b.z * s, a.w * (1 - t) + b.w * s};
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-6f ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : a;
}

// Rotation aus drei orthonormalen, rechtshändigen Achsen (Spalten der Matrix).
inline Quat fromAxes(Vec3 ax, Vec3 ay, Vec3 az) {
    Quat q;
    const float trace = ax.x + ay.y + az.z;
    if (trace > 0) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(ay.z - az.y) / s, (az.x - ax.z) / s, (ax.y - ay.x) / s, 0.25f * s};
    } else if (ax.x > ay.y && ax.x > az.z) {
        const float s = std::sqrt(1.0f + ax.x - ay.y - az.z) * 2.0f;
        q = {0.25f * s, (ay.x + ax.y) / s, (az.x + ax.z) / s, (ay.z - az.y) / s};
    } else if (ay.y > az.z) {
        const float s = std::sqrt(1.0f + ay.y - ax.x - az.z) * 2.0f;
        q = {(ay.x + ax.y) / s, 0.25f * s, (az.y + ay.z) / s, (az.x - ax.z) / s};
    } else {
        const float s = std::sqrt(1.0f + az.z - ax.x - ay.y) * 2.0f;
        q = {(az.x + ax.z) / s, (az.y + ay.z) / s, 0.25f * s, (ax.y - ay.x) / s};
    }
    return q;
}

// Starre Transformation: p_ziel = rotate(q, p_quelle) + p
struct Pose {
    Quat q;
    Vec3 p;
};

inline Vec3 transform(const Pose& t, Vec3 v) { return rotate(t.q, v) + t.p; }
inline Pose operator*(const Pose& a, const Pose& b) { return {a.q * b.q, transform(a, b.p)}; }

inline Pose inverse(const Pose& t) { return {conjugate(t.q), rotate(conjugate(t.q), -t.p)}; }
// Dreht ein Bezugssystem in Vierteldrehungen um seine Blickachse, bis seine y-Achse nach oben zeigt.
// Ein Spiel darf sein Cockpit auch in gekippten Achsen abgeben.
inline Quat upright(Quat q) {
    Quat best = q;
    for (const float quarter : {kPi / 2, kPi, -kPi / 2}) {
        const Quat turned = q * axisAngle({0, 0, 1}, quarter);
        if (rotate(turned, {0, 1, 0}).y > rotate(best, {0, 1, 0}).y + 0.01f) best = turned;
    }
    return best;
}
inline Pose blend(const Pose& a, const Pose& b, float t) { return {blend(a.q, b.q, t), lerp(a.p, b.p, t)}; }

// Affine 3x4-Matrix, zeilenweise abgelegt (direkt als float4[3] im Shader nutzbar).
struct Mat34 {
    float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
};

inline Mat34 fromColumns(Vec3 x, Vec3 y, Vec3 z, Vec3 t) {
    return {{{x.x, y.x, z.x, t.x}, {x.y, y.y, z.y, t.y}, {x.z, y.z, z.z, t.z}}};
}
inline Mat34 operator*(const Mat34& a, const Mat34& b) {
    Mat34 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] +
                        (j == 3 ? a.m[i][3] : 0.0f);
        }
    }
    return r;
}
inline Vec3 transform(const Mat34& a, Vec3 v) {
    return {a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z + a.m[0][3],
            a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z + a.m[1][3],
            a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z + a.m[2][3]};
}

// 4x4-Matrix, zeilenweise, für Spaltenvektoren (clip = M * v), Tiefe 0..1 wie in Direct3D.
struct Mat44 {
    float m[4][4] = {};
};

}  // namespace vra
