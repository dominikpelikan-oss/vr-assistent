#include "core/holo_window.h"

#include "core/hand_mesh.h"

namespace vra {
namespace {

constexpr float kNear = 0.03f;
constexpr float kFar = 3.0f;
constexpr float kLargest = 0.6f;
constexpr float kPointMargin = 0.014f;  // Fingerdicke rund um die Gelenkpunkte
constexpr float kWristMargin = 0.035f, kElbowMargin = 0.052f;
constexpr float kArmNear = 0.16f;  // was vom Arm den Augen näher kommt, darf abgeschnitten werden

}  // namespace

// Schnitt des Sehstrahls mit der Fensterebene in Metern entlang der Fensterachsen.
bool HoloWindow::project(Vec3 eye, Vec3 point, float& u, float& v, float& scale, float nearest) const {
    const Quat inv = conjugate(pose.q);
    const Vec3 e = rotate(inv, eye - pose.p);
    const Vec3 p = rotate(inv, point - pose.p);
    const float depth = e.z - p.z;
    if (e.z < 0.05f || depth < nearest) return false;
    scale = e.z / depth;
    u = e.x + (p.x - e.x) * scale;
    v = e.y + (p.y - e.y) * scale;
    return true;
}

bool HoloWindow::fits(std::span<const HoloPoint> points, const Vec3 (&eyes)[2], float wanted, Vec3 focus) const {
    if (halfSize <= 0 || aspect != wanted) return false;
    const Vec3 normal = rotate(pose.q, {0, 0, 1});
    float largest = 0;
    for (const Vec3& eye : eyes) {
        // Nicht zu schräg auf das Fenster schauen, sonst sinkt die Auflösung.
        if (dot(normalizeOr(eye - pose.p, normal), normal) < 0.88f) return false;
        for (const HoloPoint& point : points) {
            float u, v, s;
            if (project(eye, point.p, u, v, s, std::max(point.mayCut, kNear))) {
                largest = std::max({largest, (std::fabs(u) + point.margin * s) / aspect, std::fabs(v) + point.margin * s});
            } else if (point.mayCut <= 0) {
                return false;
            }
        }
    }
    // An der Obergrenze lässt sich nichts mehr verbessern.
    if ((largest > halfSize * 0.98f && halfSize < kLargest) || largest < halfSize * 0.45f) return false;
    // Fenster soll in der Tiefe bei der Hand bleiben.
    return std::fabs(dot(focus - pose.p, normal)) < 0.12f;
}

bool HoloWindow::update(const Hand& hand, const Vec3 (&eyes)[2], bool forearm) {
    HoloPoint points[kFingers * kFingerJoints + 5];
    size_t count = 0;
    for (const auto& finger : hand.joints)
        for (const Vec3& p : finger) points[count++] = {p, kPointMargin};
    points[count++] = {hand.wrist, kWristMargin};
    const float margin = forearm ? kElbowMargin : kWristMargin, end = sleeveRange(forearm).end - margin * 1000;
    if (forearm) {
        for (const float t : {0.25f, 0.5f, 0.75f}) points[count++] = {sleevePoint(hand, end * t), kWristMargin + (margin - kWristMargin) * t, kArmNear};
    }
    points[count++] = {sleevePoint(hand, end), margin, forearm ? kArmNear : 0};
    std::optional<Vec3> along;
    if (forearm) along = hand.elbow - lerp(hand.joints[2][1], hand.joints[2][4], 0.5f);
    return cover({points, count}, eyes, forearm ? 2.0f : 1.0f, hand.palm, along);
}

bool HoloWindow::cover(std::span<const HoloPoint> points, const Vec3 (&eyes)[2], float wanted, Vec3 focus, std::optional<Vec3> along) {
    if (fits(points, eyes, wanted, focus)) return false;
    aspect = wanted;
    Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (const HoloPoint& point : points) {
        const Vec3 p = point.p;
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    const Vec3 mid = lerp(eyes[0], eyes[1], 0.5f);
    pose.p = lerp(lo, hi, 0.5f);
    // In der Tiefe zählt die Hand: Dort schaut man hin, und dort soll das Bild am ruhigsten stehen.
    const Vec3 view = normalizeOr(pose.p - mid, {0, 0, -1});
    const float center = dot(pose.p - mid, view), depth = dot(focus - mid, view);
    if (center > 0.05f && depth > 0.05f) pose.p = mid + (pose.p - mid) * (depth / center);
    // Erst grob ausrichten, dann auf das verschieben, was die Augen wirklich sehen. So füllt die
    // Hand das Bild gut aus, und jeder Bildpunkt zeigt mehr Einzelheiten.
    for (int pass = 0; pass < 3; ++pass) {
        const Vec3 z = normalizeOr(mid - pose.p, {0, 0, 1});
        Vec3 x = normalizeOr(cross({0, 1, 0}, z), {1, 0, 0});
        if (along) {
            const Vec3 across = *along - z * dot(*along, z);
            if (length(across) > 0.06f) x = normalizeOr(across, x);
        }
        const Vec3 y = cross(z, x);
        pose.q = fromAxes(x, y, z);

        float left = 1e9f, right = -1e9f, bottom = 1e9f, top = -1e9f;
        for (const Vec3& eye : eyes) {
            for (const HoloPoint& point : points) {
                float u, v, s;
                if (!project(eye, point.p, u, v, s, std::max(point.mayCut, kNear))) continue;
                left = std::min(left, u - point.margin * s);
                right = std::max(right, u + point.margin * s);
                bottom = std::min(bottom, v - point.margin * s);
                top = std::max(top, v + point.margin * s);
            }
        }
        if (left > right) {  // Hand liegt hinter den Augen
            halfSize = 0.05f;
            return true;
        }
        // Reserve für Bewegung; die Obergrenze greift, wenn die Hand fast das Gesicht berührt.
        const float largest = std::max({right / aspect, -left / aspect, top, -bottom, 0.05f});
        halfSize = std::min(largest * 1.15f, kLargest);
        if (pass < 2) pose.p = pose.p + x * ((left + right) * 0.5f) + y * ((bottom + top) * 0.5f);
    }
    return true;
}

bool HoloWindow::projection(Vec3 eye, Mat44& out) const {
    const Vec3 x = rotate(pose.q, {1, 0, 0}), y = rotate(pose.q, {0, 1, 0}), z = rotate(pose.q, {0, 0, 1});
    const Vec3 e = rotate(conjugate(pose.q), eye - pose.p);
    if (e.z < 0.05f) return false;
    // Blickrichtung ist -z des Fensters; Rand des Fensters bestimmt das (schiefe) Sichtfeld.
    const float sx = e.z / halfWidth(), sy = e.z / halfSize;
    const float ox = e.x / halfWidth(), oy = e.y / halfSize;
    const float a = kFar / (kNear - kFar), b = kNear * kFar / (kNear - kFar);
    const Vec3 axis[3] = {x, y, z};
    float view[3][4];
    for (int i = 0; i < 3; ++i) {
        view[i][0] = axis[i].x;
        view[i][1] = axis[i].y;
        view[i][2] = axis[i].z;
        view[i][3] = -dot(axis[i], eye);
    }
    for (int j = 0; j < 4; ++j) {
        const float w = j == 3 ? 1.0f : 0.0f;
        // Nach der Division durch w = -vz liegen die Fensterränder genau bei ±1.
        out.m[0][j] = sx * view[0][j] - ox * view[2][j];
        out.m[1][j] = sy * view[1][j] - oy * view[2][j];
        out.m[2][j] = a * view[2][j] + b * w;
        out.m[3][j] = -view[2][j];
    }
    return true;
}

}  // namespace vra
