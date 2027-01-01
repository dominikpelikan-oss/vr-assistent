#include "core/driver_hand.h"

#include <bit>
#include <utility>

#include "core/hand_mesh.h"

namespace vra {
namespace {

constexpr float kMm = 0.001f;
constexpr float kGlove = 1.8f * kMm;

float smooth(float t) { return t * t * (3 - 2 * t); }
float fade(float lo, float hi, float v) { return smooth(clampf((v - lo) / (hi - lo), 0, 1)); }
float angleBetween(Vec3 a, Vec3 b) { return std::atan2(length(cross(a, b)), dot(a, b)); }
Vec3 bone(const Hand& h, int f, int i) { return h.joints[f][i + 1] - h.joints[f][i]; }

// Der Unterarm zeigt zum Ellbogen, knickt am Handgelenk aber nicht weiter ab, als es ein Gelenk kann.
void aimArm(Hand& h, Vec3 elbow, float len) {
    constexpr float kMaxBend = 1.15f;
    const Vec3 straight = rotate(handFrame(h).q, {0, 0, 1});
    Vec3 arm = normalizeOr(elbow - h.wrist, straight);
    const float bend = angleBetween(straight, arm);
    if (bend > kMaxBend) arm = rotate(axisAngle(cross(straight, arm), kMaxBend), straight);
    h.elbow = h.wrist + arm * len;
}

// Übergang zwischen zwei Haltungen, bei dem die Hand ihre Maße behält.
Hand blendHands(const Hand& a, const Hand& b, float t) {
    const Pose frameA = handFrame(a), frameB = handFrame(b);
    const Hand from = transformHand(inverse(frameA), a), to = transformHand(inverse(frameB), b);
    Hand out = to;
    out.palm = lerp(from.palm, to.palm, t);
    out.palmNormal = normalizeOr(lerp(from.palmNormal, to.palmNormal, t), to.palmNormal);
    out.wrist = lerp(from.wrist, to.wrist, t);
    out.armRadius = from.armRadius + (to.armRadius - from.armRadius) * t;
    for (int f = 0; f < kFingers; ++f) {
        out.joints[f][0] = lerp(from.joints[f][0], to.joints[f][0], t);
        for (int i = 0; i < kFingerBones; ++i) {
            const Vec3 x = bone(from, f, i), y = bone(to, f, i);
            const Vec3 direction = normalizeOr(lerp(normalizeOr(x, {}), normalizeOr(y, {}), t), normalizeOr(y, {}));
            out.joints[f][i + 1] = out.joints[f][i] + direction * (length(x) + (length(y) - length(x)) * t);
            out.radius[f][i] = from.radius[f][i] + (to.radius[f][i] - from.radius[f][i]) * t;
        }
    }
    out = transformHand(blend(frameA, frameB, t), out);
    const Vec3 armA = a.elbow - a.wrist, armB = b.elbow - b.wrist;
    const float lenA = length(armA), lenB = length(armB);
    out.elbow = out.wrist + normalizeOr(lerp(normalizeOr(armA, {}), normalizeOr(armB, {}), t), {0, -1, 0}) * (lenA + (lenB - lenA) * t);
    return out;
}

// Haltung der einen Hand mit den Maßen der anderen.
Hand withMeasures(const Hand& posture, const Hand& own) {
    for (int f = 0; f < kFingers; ++f) {
        for (int i = 1; i < kFingerBones; ++i) {
            const float len = length(bone(own, f, i));
            if (!(len > 8 * kMm && len < 90 * kMm)) return posture;  // keine brauchbare Messung
        }
    }
    const Pose place = handFrame(posture);
    const Hand measured = transformHand(place * inverse(handFrame(own)), own);
    Hand out = measured;
    out.palmNormal = posture.palmNormal;
    for (int f = 0; f < kFingers; ++f) {
        for (int i = f == 0 ? 0 : 1; i < kFingerBones; ++i)
            out.joints[f][i + 1] = out.joints[f][i] + normalizeOr(bone(posture, f, i), {0, 0, -1}) * length(bone(measured, f, i));
    }
    out.elbow = out.wrist + normalizeOr(posture.elbow - posture.wrist, {0, 0, 1}) * length(own.elbow - own.wrist);
    return out;
}

// Richtungen der drei Fingerglieder, mit denen die Spitze hinter dem Griff herum zur Wippe kommt: Das
// Grundglied schmiegt sich an das Rohr, die anderen strecken sich zum Ziel, so weit sie reichen.
void reachPaddle(Vec3 start, const WheelContact& grip, Vec3 target, const float (&len)[3], float thick, Vec3 palm,
                 Vec3 (&directions)[3]) {
    const Vec3 axis = normalizeOr(grip.tangent, {0, 1, 0});
    Vec3 to = grip.point - start;
    to = to - axis * dot(to, axis);
    const Vec3 in = normalizeOr(to, palm);
    Vec3 around = cross(axis, in);
    if (dot(around, palm) > 0) around = -around;  // außen herum, nicht durch die Handfläche
    constexpr float kSquash = 2.5f * kMm;  // so weit gibt die Fingerkuppe samt Handschuh nach
    const float lean = std::asin(std::min((grip.radius + thick - kSquash) / std::max(length(to), 1e-4f), 1.0f));
    directions[0] = in * std::cos(lean) + around * std::sin(lean);

    const Vec3 middle = start + directions[0] * len[0];
    const float most = 0.995f * (len[1] + len[2]), y = target.y - middle.y, z = target.z - middle.z;
    const float across = std::sqrt(std::max(most * most - y * y - z * z, 0.0f));
    target.x = target.x > 0 ? std::max(target.x, middle.x - across) : std::min(target.x, middle.x + across);

    const Vec3 along = normalizeOr(target - middle, {0, 0, -1});
    const Vec3 inward = normalizeOr(palm - along * dot(palm, along), {0, 0, 1});
    const float d = clampf(length(target - middle), std::fabs(len[1] - len[2]) + 1e-4f, most);
    const float bend = std::acos(clampf((len[1] * len[1] + d * d - len[2] * len[2]) / (2 * len[1] * d), -1, 1));
    directions[1] = along * std::cos(bend) - inward * std::sin(bend);
    directions[2] = normalizeOr(along * d - directions[1] * len[1], along);
}

}  // namespace

// ---------------------------------------------------------------------------------------------

int ShiftWatch::update(bool driving, int gear, float dt) {
    constexpr float kRealNeutral = 0.25f;
    if (!driving || !m_known) {
        m_known = driving;
        m_gear = gear;
        m_neutral = 0;
        return 0;
    }
    if (gear == m_gear) {
        m_neutral = 0;
        return 0;
    }
    if (gear == 0) {
        // Zwischen zwei Gängen meldet iRacing kurz Leerlauf. Erst der nächste Gang zeigt die Richtung.
        m_neutral += dt;
        if (m_neutral < kRealNeutral) return 0;
        const int from = std::exchange(m_gear, 0);
        return from == 1 ? -1 : from == -1 ? 1 : 0;  // aus höheren Gängen: abgestellt oder zurückgesetzt
    }
    m_neutral = 0;
    return gear > std::exchange(m_gear, gear) ? 1 : -1;
}

Hand PaddlePull::apply(const Hand& hand, const WheelShape& shape, const Pose& wheel, float scale, bool atWheel, float dt) {
    constexpr float kOut = 0.045f, kBack = 0.14f;             // zur Wippe und zurück, Sekunden
    constexpr float kPullIn = 0.035f, kHold = 0.03f, kLetOut = 0.04f, kStroke = kPullIn + kHold + kLetOut;
    if (!atWheel) m_waiting = 0;
    const bool busy = m_waiting > 0 || m_stroke > 0 || m_linger > 0;
    m_reach = clampf(m_reach + (busy && atWheel ? dt / kOut : -dt / kBack), 0, 1);
    if (m_reach >= 1 && m_stroke <= 0 && m_waiting > 0) {
        --m_waiting;
        m_stroke = kStroke;
        m_linger = 0.05f;
    } else if (m_stroke > 0) {
        m_stroke = std::max(m_stroke - dt, 0.0f);
    } else {
        m_linger = std::max(m_linger - dt, 0.0f);
    }
    const WheelPaddle& paddle = shape.paddle;
    Hand out = transformHand(inverse(wheel), hand);
    if (m_reach <= 0) {
        // Zeige- und Mittelfinger ziehen. Greift die Hand weit oben, sind es die beiden darunter.
        m_first = out.joints[1][1].y - paddle.top * scale > 26 * kMm ? 2 : 1;
        return hand;
    }
    const float done = kStroke - m_stroke;
    const float pull = m_stroke <= 0 ? 0 : std::min(fade(0, kPullIn, done), fade(0, kLetOut, m_stroke));

    // Wer das Lenkrad woanders hält, erreicht die Wippe nicht.
    const float side = hand.left ? -1.0f : 1.0f;
    const Vec3 middle{side * paddle.x * scale, clampf(out.joints[m_first][1].y, paddle.bottom * scale, paddle.top * scale), paddle.back * scale};
    const float weight = smooth(m_reach) * (1 - fade(105 * kMm, 135 * kMm, length(middle - out.joints[m_first][1])));
    if (weight <= 0) return hand;

    // Die Hand rollt etwas um den Griff nach vorne, sonst sind die Finger zu kurz. Der Daumen bleibt liegen.
    const Hand before = out;
    const WheelContact hub = nearestGrip(shape, scale, handFrame(out).p);
    Vec3 axis = normalizeOr(hub.tangent, {0, 1, 0});
    if (cross(axis, out.joints[1][1] - hub.point).z > 0) axis = -axis;
    const Quat roll = axisAngle(axis, 0.15f * weight);
    out = transformHand({roll, hub.point - rotate(roll, hub.point)}, out);
    aimArm(out, before.elbow, length(before.elbow - before.wrist));
    const Vec3 thumb = out.joints[0][1];
    const Quat stay = rotationBetween(normalizeOr(out.joints[0][4] - thumb, {0, 1, 0}), normalizeOr(before.joints[0][4] - thumb, {0, 1, 0}));
    for (int j = 2; j < kFingerJoints; ++j) out.joints[0][j] = thumb + rotate(stay, out.joints[0][j] - thumb);

    float above = paddle.top * scale;
    for (int f = m_first; f < m_first + 2; ++f) {
        const Vec3 start = out.joints[f][1];
        float len[3];
        for (int i = 0; i < 3; ++i) len[i] = length(bone(out, f, i + 1));
        const float thick = out.radius[f][3] + kGlove, y = clampf(start.y, paddle.bottom * scale, above - thick);
        above = y - thick;
        const Vec3 target{side * paddle.x * scale, y, (paddle.back + paddle.travel * pull) * scale - thick};
        Vec3 wanted[3];
        reachPaddle(start, nearestGrip(shape, scale, start), target, len, out.radius[f][1] + kGlove, out.palmNormal, wanted);
        // Jedes Gelenk für sich drehen, so rollt sich der Finger vom Griff ab, statt hindurchzufahren.
        const Hand rolled = out;
        Vec3 last = normalizeOr(bone(rolled, f, 0), {0, 0, -1}), goal = last, now = last;
        for (int i = 0; i < 3; ++i) {
            const Vec3 current = normalizeOr(bone(rolled, f, i + 1), last);
            const Quat turn = blend(rotationBetween(last, current), rotationBetween(goal, wanted[i]), weight);
            last = current;
            goal = wanted[i];
            now = normalizeOr(rotate(turn, now), goal);
            out.joints[f][i + 2] = out.joints[f][i + 1] + now * len[i];
        }
    }
    return transformHand(wheel, out);
}

// ---------------------------------------------------------------------------------------------

void DriverHand::startBlend(const WheelHold* hold, bool turns, float seconds) {
    m_fromTurns = turns && hold;
    m_from = m_fromTurns ? transformHand(inverse(hold->wheel), m_base) : m_base;
    m_blend = 0;
    m_blendSeconds = seconds;
}

int KeyReach::update(uint32_t pressed, float dt) {
    constexpr float kLeast = 0.45f, kLinger = 0.35f;  // ein kurzer Druck soll zu sehen sein, und oft folgt gleich der nächste
    const uint32_t fresh = pressed & ~std::exchange(m_before, pressed);
    if (fresh) {
        m_key = std::countr_zero(fresh);
        m_since = m_loose = 0;
    }
    if (m_key < 0) return -1;
    m_since += dt;
    m_loose = pressed >> m_key & 1 ? 0 : m_loose + dt;
    if (m_since > kLeast && m_loose > kLinger) m_key = -1;
    return m_key;
}

bool DriverHand::update(bool left, const Hand* measured, const WheelHold* hold, Options options, float dt, const KeyPress* press) {
    constexpr float kPatience = 0.2f;  // so lange darf eine freie Hand aussetzen, ohne dass sie losfährt
    Hand target;
    if (measured) {
        const bool held = m_parked || m_grip.holding();
        if (hold) {
            // Nach einer Lücke sorgt der Übergang unten für Ruhe, der Griff selbst soll sofort sitzen.
            m_live = m_grip.apply(*measured, *hold->shape, hold->wheel, hold->scale, m_parked ? 1 : dt);
        } else {
            m_grip.reset();
            m_live = *measured;
        }
        if (m_known && m_lost > 0) startBlend(hold, held && m_key < 0, m_parked ? 0.2f : 0.1f);
        m_parked = false;
        m_key = -1;
        m_lost = 0;
        target = m_live;
    } else {
        m_lost += dt;
        if (!hold || !options.keep) {
            m_parked = false;
            m_key = -1;
            return false;
        }
        if (m_restShape != hold->shape || m_restScale != hold->scale) m_parked = false;  // anderes Auto oder neu ausgerichtet
        if (!m_parked && !press && m_known && !m_grip.holding() && m_lost < kPatience) return true;
        if (!m_parked) {
            // Wo sie zuletzt hielt, bleibt sie, solange die Wippe von dort zu erreichen ist.
            const WheelPaddle& paddle = hold->shape->paddle;
            const Vec3 reach{(left ? -1.0f : 1.0f) * paddle.x, 0.5f * (paddle.top + paddle.bottom), paddle.back};
            const bool stay = m_grip.holding() && length(m_grip.rest().p - reach * hold->scale) < 110 * kMm;
            const Pose at = m_grip.rest();
            m_rest = restingHand(*hold->shape, hold->scale, left, m_known ? &m_live : nullptr, stay ? &at : nullptr);
            m_restShape = hold->shape;
            m_restScale = hold->scale;
            m_elbow = m_rest.elbow;
            if (m_known) {
                const float way = length(transform(hold->wheel, m_rest.palm) - m_base.palm);
                startBlend(hold, m_grip.holding(), clampf(0.12f + way / 1.5f, 0.12f, 0.45f));
                if (stay) m_elbow = transform(inverse(hold->column), m_base.elbow);
            }
            m_grip.reset();
            m_parked = true;
        }
        target = transformHand(hold->wheel, m_rest);
        const Vec3 elbow = transform(hold->column, m_elbow);
        aimArm(target, elbow, length(m_rest.elbow - m_rest.wrist));
        if (press) {
            // Die Taste ist schon unten, wenn sie gemeldet wird: Die Hand muss sich beeilen.
            if (m_key != press->key) {
                const float way = length(press->tip - m_base.joints[1][kFingerJoints - 1]);
                startBlend(hold, m_key < 0, m_known ? clampf(way / 2.4f, 0.07f, 0.24f) : 0.01f);
                m_key = press->key;
                m_lift = 0;
            }
            m_lift = clampf(m_lift + (press->down ? -dt : dt) * 0.12f, 0, 0.012f);
            KeyPress now = *press;
            now.tip = now.tip + now.out * (m_lift + 0.05f * (1 - smooth(std::min(m_blend + dt / m_blendSeconds, 1.0f))));
            target = pressingHand(left, m_known ? &m_live : nullptr, now, elbow);
        } else if (m_key >= 0) {
            m_key = -1;
            startBlend(hold, false, clampf(0.15f + length(target.palm - m_base.palm) / 1.5f, 0.15f, 0.5f));
        }
    }
    m_blend = m_fromTurns && !hold ? 1.0f : std::min(m_blend + dt / m_blendSeconds, 1.0f);
    const Hand from = m_fromTurns && hold ? transformHand(hold->wheel, m_from) : m_from;
    m_base = m_blend < 1 ? blendHands(from, target, smooth(m_blend)) : target;
    m_base.left = left;
    m_known = true;
    const bool atWheel = hold && options.shift && m_key < 0 && (m_parked || m_grip.holding() || m_grip.inReach());
    m_shown = hold ? m_paddle.apply(m_base, *hold->shape, hold->wheel, hold->scale, atWheel, dt) : m_base;
    return true;
}

// ---------------------------------------------------------------------------------------------

static Hand bentHand(const float (&angles)[kFingers]) {
    Hand h = bindHand();
    for (int f = 0; f < kFingers; ++f) {
        const Vec3 axis = f == 0 ? Vec3{0.2f, 0.9f, -0.3f} : Vec3{1, 0, 0};
        float angle = 0;
        Vec3 old = h.joints[f][1], fresh = old;
        for (int j = 2; j < kFingerJoints; ++j) {
            angle += angles[f];
            const Vec3 segment = h.joints[f][j] - old;
            old = h.joints[f][j];
            fresh = fresh + rotate(axisAngle(axis, angle), segment);
            h.joints[f][j] = fresh;
        }
    }
    return h;
}

Hand curledHand(float fingers, float thumb) { return bentHand({thumb, fingers, fingers, fingers, fingers}); }

Hand pressingHand(bool left, const Hand* own, const KeyPress& press, Vec3 elbow) {
    // Der Zeigefinger tippt, die anderen schweben leicht gekrümmt über den Tasten.
    Hand hand = bentHand({-0.22f, -0.32f, -0.13f, -0.14f, -0.20f});
    if (left) hand = mirroredHand(hand);
    if (own) hand = withMeasures(hand, *own);
    // Die Finger zeigen vom Arm weg und ein Stück die Tasten hinauf, der Handrücken schaut zum Betrachter.
    const Vec3 out = normalizeOr(press.out, {0, 0, 1});
    Vec3 fingers = normalizeOr(press.tip - elbow, -out) * 0.75f + normalizeOr(press.up, {0, 1, 0}) * 0.55f;
    if (const float away = dot(fingers, out); away > -0.15f) fingers = fingers - out * (away + 0.15f);
    const Vec3 z = -normalizeOr(fingers, -out);
    const Vec3 back = normalizeOr(out - z * dot(out, z), {0, 1, 0});
    const Pose frame = handFrame(hand);
    const Quat q = fromAxes(normalizeOr(cross(back, z), {1, 0, 0}), back, z) * conjugate(frame.q);
    hand = transformHand({q, press.tip - rotate(q, hand.joints[1][kFingerJoints - 1])}, hand);
    aimArm(hand, elbow, length(hand.elbow - hand.wrist));
    return hand;
}

Hand mirroredHand(Hand h) {
    h.left = !h.left;
    for (auto& finger : h.joints)
        for (Vec3& j : finger) j.x = -j.x;
    for (Vec3* v : {&h.palm, &h.palmNormal, &h.wrist, &h.elbow}) v->x = -v->x;
    return h;
}

Hand handAtWheel(const Hand& right, bool left, const WheelShape& shape, float scale, Vec3 error) {
    const Vec3 grip = nearestGrip(shape, scale, Vec3{0.2f, shape.holdHeight, 0} * scale).point;
    // Handrücken nach außen und etwas zum Fahrer, Finger nach vorne um den Griff.
    const Quat q = axisAngle({1, 0, 0}, 0.3f) * axisAngle({0, 1, 0}, -0.5f) * fromAxes({0, -1, 0}, {1, 0, 0}, {0, 0, 1});
    const Vec3 knuckles = lerp(right.joints[2][1], right.joints[3][1], 0.5f);
    Hand h = transformHand({q, grip + Vec3{0.027f, 0, 0} + error - rotate(q, knuckles)}, right);
    h.elbow = h.wrist + normalizeOr({0.15f, -0.75f, 0.65f}, {}) * length(h.elbow - h.wrist);  // Ellbogen tiefer
    return left ? mirroredHand(h) : h;
}

Hand restingHand(const WheelShape& shape, float scale, bool left, const Hand* own, const Pose* at) {
    Hand hand = handAtWheel(curledHand(-0.62f, -0.25f), left, shape, scale, {});
    if (own) hand = withMeasures(hand, *own);
    if (at) hand = transformHand(*at * inverse(handFrame(hand)), hand);
    // Ein einziger langer Schritt schließt die Hand ganz um den Griff.
    return WheelGrip{}.apply(hand, shape, {}, scale, 1);
}

}  // namespace vra
