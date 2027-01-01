#include "core/shadow.h"

#include <vector>

#include "core/hand_mesh.h"

namespace vra {
namespace {

// Punkte, die Hand und Arm umreißen, mit der Dicke darum herum.
template <class Fn>
void forEachPoint(const Hand& hand, bool forearms, Fn&& fn) {
    for (const auto& finger : hand.joints)
        for (const Vec3& p : finger) fn(p, 0.014f);
    fn(hand.wrist, 0.035f);
    const float end = sleeveRange(forearms).end;
    fn(sleevePoint(hand, end * 0.5f), 0.045f);
    fn(sleevePoint(hand, end), 0.045f);
}

}  // namespace

ShadowLight shadowLight(const SceneLight& light) {
    const float sun = light.sun.y, sky = light.sky.y * 0.9f;
    const float direct = sun / std::max(sun + sky, 1e-3f), day = clampf(light.sky.y / 0.76f, 0, 1);
    ShadowLight out;
    // Ohne Sonne kommt das Licht von oben und durch die Frontscheibe.
    out.direction = normalizeOr(lerp({0, 0.88f, -0.47f}, light.toSun, direct), {0, 1, 0});
    out.strength = clampf(0.9f * direct * std::min(sun / 0.3f, 1.0f) + 0.28f * (1 - direct) * day, 0, 1);
    out.spread = 0.5f + ((light.roof ? 0.14f : 0.04f) - 0.5f) * direct;
    out.reach = light.roof ? 0.62f : 0.8f;
    return out;
}

Mat44 LightView::projection() const {
    Mat44 m;
    const auto row = [&m](int i, Vec3 v, float w) { m.m[i][0] = v.x, m.m[i][1] = v.y, m.m[i][2] = v.z, m.m[i][3] = w; };
    row(0, x * (1 / half), -dot(x, center) / half);
    row(1, y * (1 / half), -dot(y, center) / half);
    row(2, toLight * (-1 / depth), 0.5f + dot(toLight, center) / depth);
    row(3, {}, 1);
    return m;
}

LightView lightView(std::span<const Hand> hands, Vec3 toLight, bool forearms) {
    LightView v;
    v.toLight = normalizeOr(toLight, {0, 1, 0});
    v.x = normalizeOr(cross({0, 0, 1}, v.toLight), {1, 0, 0});
    v.y = cross(v.toLight, v.x);
    Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (const Hand& hand : hands) {
        forEachPoint(hand, forearms, [&](Vec3 p, float margin) {
            const Vec3 q{dot(v.x, p), dot(v.y, p), dot(v.toLight, p)}, m{margin, margin, margin};
            lo = {std::min(lo.x, q.x - m.x), std::min(lo.y, q.y - m.y), std::min(lo.z, q.z - m.z)};
            hi = {std::max(hi.x, q.x + m.x), std::max(hi.y, q.y + m.y), std::max(hi.z, q.z + m.z)};
        });
    }
    if (lo.x > hi.x) lo = hi = {};
    const Vec3 mid = lerp(lo, hi, 0.5f), size = hi - lo;
    v.center = v.x * mid.x + v.y * mid.y + v.toLight * mid.z;
    v.half = std::max({size.x, size.y, 0.1f}) * 0.5f + 0.04f;  // mit Platz für den weichen Rand
    v.depth = std::max(size.z, 0.1f) * 1.03f;
    return v;
}

bool updateShadowWindow(HoloWindow& window, std::span<const Hand> hands, const ShadowLight& light, bool forearms, const Vec3 (&eyes)[2]) {
    std::vector<HoloPoint> points;
    points.reserve(128);
    Vec3 focus;
    for (const Hand& hand : hands) {
        focus = focus + hand.palm * (1 / static_cast<float>(hands.size()));
        const auto add = [&](Vec3 p, float margin) {
            for (const float t : {0.0f, 0.5f, 1.0f}) {
                points.push_back({p - light.direction * (light.reach * 0.7f * t), margin + light.spread * light.reach * 0.3f * t, 0.2f});
            }
        };
        for (const int f : {0, 1, 2, 4}) add(hand.joints[f][kFingerJoints - 1], 0.014f);
        add(hand.joints[1][1], 0.014f);
        add(hand.joints[4][1], 0.014f);
        add(hand.wrist, 0.035f);
        const float end = sleeveRange(forearms).end;
        add(sleevePoint(hand, end * 0.5f), 0.04f);
        add(sleevePoint(hand, end * 0.85f), 0.045f);
    }
    return window.cover(points, eyes, kShadowAspect, focus, std::nullopt);
}

}  // namespace vra
