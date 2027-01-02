#include "core/hand_steady.h"

#include <algorithm>
#include <utility>

#include "core/driver_hand.h"

namespace vra {
namespace {

constexpr float kFree = 0.2f;      // so lange läuft eine freie Hand ohne Messung weiter
constexpr float kCoupled = 1.5f;   // und so lange eine, die die andere Hand mitführt
constexpr float kAgain = 0.05f;    // so lange muss eine verschwundene Hand wieder zu sehen sein
constexpr float kBelieve = 0.08f;  // so lange muss ein Sprung bestehen bleiben, bis er gilt
constexpr float kBelieveShape = 0.25f;  // ebenso eine Haltung, die nicht zur vorigen passt

float ramp(float lo, float hi, float v) {
    const float t = clampf((v - lo) / (hi - lo), 0, 1);
    return t * t * (3 - 2 * t);
}
float angleBetween(Vec3 a, Vec3 b) { return std::atan2(length(cross(a, b)), dot(a, b)); }
Vec3 turnOf(Quat q) {  // Achse mal Winkel
    if (q.w < 0) q = {-q.x, -q.y, -q.z, -q.w};
    const Vec3 v{q.x, q.y, q.z};
    const float s = length(v);
    return s > 1e-6f ? v * (2 * std::atan2(s, q.w) / s) : v * 2.0f;
}
Quat quatOf(Vec3 turn) { return axisAngle(turn, length(turn)); }

// Um wie viel sich die Fingerspitzen zweier Haltungen im Mittel unterscheiden.
float fingersApart(const Hand& a, const Hand& b) {
    float sum = 0;
    for (int f = 1; f < kFingers; ++f) sum += length(a.joints[f][kFingerJoints - 1] - b.joints[f][kFingerJoints - 1]);
    return sum / (kFingers - 1);
}
// Knick zwischen Hand und Unterarm
float wristBend(const Hand& inFrame) { return angleBetween({0, 0, 1}, normalizeOr(inFrame.elbow - inFrame.wrist, {0, 0, 1})); }

bool sane(const Hand& h) {
    const auto fine = [](Vec3 v) { return dot(v, v) < 9; };  // höchstens 3 m, und kein NaN
    bool ok = fine(h.palm) && fine(h.wrist) && fine(h.elbow);
    for (const auto& finger : h.joints) {
        for (const Vec3& joint : finger) ok = ok && fine(joint);
    }
    return ok;
}

}  // namespace

// Hier müsste die Hand jetzt sein, wenn sie sich bewegt wie bisher.
Pose HandSteady::expected(const Track& t, float dt) const { return {quatOf(t.spin * dt) * t.frame.q, t.frame.p + t.velocity * dt}; }

void HandSteady::begin(Track& t, const Hand& measured) {
    const Hand before = t.out.hand;
    const bool shown = t.out.source != HandSource::None;
    t.frame = handFrame(measured);
    t.shape = transformHand(inverse(t.frame), measured);
    t.velocity = t.spin = {};
    t.lag = shown ? inverse(t.frame) * handFrame(before) : Pose{};
    t.known = true;
    t.gap = t.odd = 0;
}

// Folgt einer Messung: dem Zittern kaum, einer echten Bewegung sofort.
void HandSteady::follow(Track& t, const Pose& place, const Hand* shape, float dt) {
    if (t.gap > 0) {
        // Nach einer Lücke gilt die neue Messung ganz, der Unterschied verschwindet unmerklich.
        t.lag = inverse(place) * (t.frame * t.lag);
        t.frame = place;
        t.gap = 0;
    } else {
        const float rate = std::min(dt * 90, 2.0f);  // die Werte gelten für 90 Messungen je Sekunde
        const Pose next = expected(t, dt);
        const Vec3 off = place.p - next.p, turned = turnOf(place.q * conjugate(next.q));
        const auto gain = [rate](float trust) { return 1 - std::pow(1 - (0.2f + 0.7f * trust), rate); };
        const float a = gain(ramp(0.004f, 0.025f, length(off))), b = gain(ramp(radians(2.5f), radians(14), length(turned)));
        t.frame = {quatOf(turned * b) * next.q, next.p + off * a};
        t.velocity = t.velocity + off * (a * a / (2 - a) / std::max(dt, 1e-3f));
        t.spin = t.spin + turned * (b * b / (2 - b) / std::max(dt, 1e-3f));
    }
    if (!shape) return;
    const Vec3 before = normalizeOr(t.shape.elbow - t.shape.wrist, {0, 0, 1}), now = normalizeOr(shape->elbow - shape->wrist, before);
    const float reach = length(t.shape.elbow - t.shape.wrist), fresh = length(shape->elbow - shape->wrist);
    const float a = 0.2f + 0.6f * ramp(0.004f, 0.025f, fingersApart(t.shape, *shape));
    t.shape = blendHands(t.shape, *shape, a);
    // Der Ellbogen ist oft nicht im Bild und dann nur geschätzt. Er folgt deshalb ruhiger, und der Arm behält seine Länge.
    const float arm = 0.1f + 0.5f * ramp(radians(4), radians(25), angleBetween(before, now));
    t.shape.elbow = t.shape.wrist + normalizeOr(lerp(before, now, arm), now) * (reach + (fresh - reach) * 0.03f);
}

void HandSteady::bridge(Track& t, const Track& other, bool left, float dt) {
    t.gap += dt;
    // Die andere Hand führt nur, solange sie selbst zu sehen ist und nicht loslässt.
    const int side = left ? 1 : 0;
    const bool led = m_together > 0.3f && other.known && other.gap <= 0 && handCurl(other.shape) > 0.65f * m_curls[side];
    if (t.gap > (led ? kCoupled : kFree)) {
        t.known = false;
        t.seen = t.odd = 0;
        t.out.source = HandSource::None;
        return;
    }
    if (led) {
        const Pose place = other.frame * (left ? inverse(m_between) : m_between);
        if (!std::exchange(t.led, true)) t.lag = inverse(place) * (t.frame * t.lag);
        t.frame = place;
        t.spin = other.spin;
        t.velocity = other.velocity + cross(other.spin, place.p - other.frame.p);
    } else {
        t.led = false;
        t.frame = expected(t, dt);
        const float fade = std::exp(-dt / 0.07f);
        t.velocity = t.velocity * fade;
        t.spin = t.spin * fade;
    }
    publish(t, HandSource::Bridged, dt);
}

void HandSteady::publish(Track& t, HandSource source, float dt) {
    t.lag = blend(t.lag, Pose{}, 1 - std::exp(-dt / 0.05f));
    const Pose shown = t.frame * t.lag;
    t.out.hand = transformHand(shown, t.shape);
    t.out.hand.confidence = source == HandSource::Measured ? 1.0f : source == HandSource::Arm ? 0.5f : 0.25f;
    t.out.spin = t.spin;
    t.out.velocity = t.velocity + cross(t.spin, t.out.hand.palm - shown.p);
    t.out.source = source;
    if (source != HandSource::Bridged) t.led = false;
}

// Halten beide Hände dasselbe? Dann ändert sich ihre Lage zueinander nicht.
void HandSteady::couple(float dt) {
    const Track &l = m_tracks[0], &r = m_tracks[1];
    if (l.out.source != HandSource::Measured || r.out.source != HandSource::Measured) return;  // bis dahin gilt, was war
    const Pose now = inverse(l.frame) * r.frame;
    const Pose change = inverse(m_between) * now;
    const float curls[2] = {handCurl(l.shape), handCurl(r.shape)};
    const bool closed = curls[0] > 0.7f && curls[1] > 0.7f;
    if (!closed || length(now.p) > 0.6f || length(change.p) > 0.05f || length(turnOf(change.q)) > radians(14)) {
        m_together = 0;
        m_between = now;
        m_curls[0] = curls[0], m_curls[1] = curls[1];
        return;
    }
    m_together += dt;
    const float a = 1 - std::exp(-dt / std::min(m_together + dt, 0.25f));
    m_between = blend(m_between, now, a);
    for (int side = 0; side < 2; ++side) m_curls[side] += (curls[side] - m_curls[side]) * a;
}

void HandSteady::update(const HandFrame& measured, float dt) {
    dt = clampf(dt, 1e-3f, 0.1f);
    const Hand* hands[2] = {};
    for (int i = 0; i < measured.count; ++i) {
        if (sane(measured.hands[i])) hands[measured.hands[i].left ? 0 : 1] = &measured.hands[i];
    }
    // Der Sensor hält manchmal die linke für die rechte Hand oder umgekehrt. Ihr Unterarm stimmt trotzdem.
    const Hand* arms[2] = {};
    bool swapped = false;
    for (int side = 0; side < 2 && !swapped; ++side) {
        const Track &own = m_tracks[side], &other = m_tracks[1 - side];
        if (!hands[side] || hands[1 - side] || !other.known || other.gap > 0.3f) continue;
        const Vec3 wrist = hands[side]->wrist;
        const bool there = length(wrist - transform(expected(other, dt), other.shape.wrist)) < 0.07f;
        const bool elsewhere = !own.known || length(wrist - transform(expected(own, dt), own.shape.wrist)) > 0.15f;
        if (!there || !elsewhere || m_swapped > 0.3f) continue;
        swapped = true;
        arms[1 - side] = hands[side];
        hands[side] = nullptr;
    }
    m_swapped = swapped ? m_swapped + dt : hands[0] && hands[1] ? 0 : m_swapped;

    bool missing[2] = {};
    for (int side = 0; side < 2; ++side) {
        Track& t = m_tracks[side];
        const Hand* hand = hands[side];
        if (!t.known) {
            t.seen = hand ? t.seen + dt : 0;
            if (!hand || t.seen < kAgain) continue;
            begin(t, *hand);
            publish(t, HandSource::Measured, dt);
            continue;
        }
        const Hand* arm = hand ? hand : arms[side];
        missing[side] = true;
        if (!arm) {
            t.odd = 0;
            continue;
        }
        const Pose next = expected(t, dt);
        const Vec3 wrist = transform(next, t.shape.wrist);
        const float slack = std::min(t.gap, 0.5f);
        const bool near = length(arm->wrist - wrist) < 0.05f + 2.5f * dt + 0.8f * slack;
        Pose place;
        Hand shape;
        bool fits = near && hand;
        if (hand) {
            place = handFrame(*hand);
            shape = transformHand(inverse(place), *hand);
            fits = fits && length(turnOf(place.q * conjugate(next.q))) < 0.6f + 5 * dt + 3 * slack &&
                   fingersApart(shape, t.shape) < 0.035f + 0.15f * slack && wristBend(shape) < 1.7f;
        }
        if (fits) {
            follow(t, place, &shape, dt);
            t.odd = 0;
            publish(t, HandSource::Measured, dt);
            missing[side] = false;
            continue;
        }
        if (hand) {
            // Bleibt der Widerspruch bestehen, war die Erwartung falsch.
            const bool same = t.odd > 0 && length(hand->wrist - t.strange.wrist) < 0.05f && fingersApart(*hand, t.strange) < 0.06f;
            t.odd = same ? t.odd + dt : dt;
            t.strange = *hand;
            if (t.odd > (near ? kBelieveShape : kBelieve) && wristBend(shape) < 2.2f) {
                begin(t, *hand);
                publish(t, HandSource::Measured, dt);
                missing[side] = false;
                continue;
            }
        }
        if (near) {
            // Nur der Unterarm: Die Hand behält Haltung und Winkel zu ihm.
            const Vec3 before = normalizeOr(rotate(next.q, t.shape.elbow - t.shape.wrist), {0, 0, 1});
            const Vec3 now = normalizeOr(arm->elbow - arm->wrist, before);
            place.q = angleBetween(before, now) < 0.6f ? rotationBetween(before, now) * next.q : next.q;
            place.p = arm->wrist - rotate(place.q, t.shape.wrist);
            follow(t, place, nullptr, dt);
            publish(t, HandSource::Arm, dt);
            missing[side] = false;
        }
    }
    for (int side = 0; side < 2; ++side) {
        if (missing[side]) bridge(m_tracks[side], m_tracks[1 - side], side == 0, dt);
    }
    couple(dt);
}

}  // namespace vra
