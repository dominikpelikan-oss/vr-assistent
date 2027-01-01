#include "core/grip.h"

namespace vra {
namespace {

constexpr float kMm = 0.001f;
constexpr float kGlove = 1.8f * kMm;          // Stoff rund um den Finger, wie im Handmodell
constexpr float kPalmDepth = 12 * kMm;        // von den Knöcheln bis zur Innenseite des Handschuhs
constexpr float kReach = 90 * kMm, kLetGo = 130 * kMm;  // so weit wird eine greifende Hand herangezogen
constexpr float kFist = 1.15f, kOpen = 0.75f; // Krümmung (Radiant), ab der die Hand greift bzw. loslässt
constexpr float kMaxTilt = 1.05f;             // schräger greift niemand
constexpr float kFreeTilt = 0.35f;            // so schräg darf der Griff in der Hand liegen
constexpr float kBlendSeconds = 0.15f, kSettleSeconds = 0.06f;

float smooth(float lo, float hi, float v) {
    const float t = clampf((v - lo) / (hi - lo), 0, 1);
    return t * t * (3 - 2 * t);
}
float angleBetween(Vec3 a, Vec3 b) { return std::atan2(length(cross(a, b)), dot(a, b)); }

// Wie weit ist der Finger gegenüber der Mittelhand gebeugt?
float curl(const Hand& h, int f) {
    return angleBetween(h.joints[f][1] - h.joints[f][0], h.joints[f][4] - h.joints[f][3]);
}

// Stelle des Griffs, die am besten zur Hand passt: nah, aber ohne sie stark zu verdrehen.
WheelContact bestGrip(const WheelShape& shape, float scale, const auto& fist, Vec3 across) {
    // Ein Radiant Verdrehung zählt so viel wie diese Strecke, wenig Verdrehung fast nichts: Sonst sucht
    // sich die Hand am gebogenen Kranz die passende Richtung und springt, statt zu gleiten.
    constexpr float kTwist = 0.06f;
    WheelContact best;
    float least = 1e9f;
    forEachGrip(shape, scale, [&](const WheelTube& tube, size_t i, Vec3 a, Vec3 b, float from, float to) {
        const float radius = tube.radius * scale;
        const Vec3 p = fist(radius);
        const float t = clampf(dot(p - a, b - a) / dot(b - a, b - a), from, to);
        const Vec3 point = lerp(a, b, t), along = tubeDirection(tube, i, t);
        const float distance = length(p - point), angle = angleBetween(across, along), twist = std::min(angle, kPi - angle);
        const float cost = distance + kTwist * twist * twist;
        if (cost >= least) return;
        least = cost;
        best = {point, along, radius, distance};
    });
    return best;
}

// Nächster Punkt auf der Mittellinie aller Rohre (oder nur der Griffe).
WheelContact nearestTube(const WheelShape& shape, float scale, Vec3 p, bool gripsOnly) {
    WheelContact best;
    float surface = 1e9f;
    for (const WheelTube& tube : shape.tubes) {
        if (gripsOnly && !tube.grip) continue;
        for (size_t i = 1; i < tube.path.size(); ++i) {
            const Vec3 a = tube.path[i - 1] * scale, ab = tube.path[i] * scale - a;
            const Vec3 point = a + ab * clampf(dot(p - a, ab) / dot(ab, ab), 0, 1);
            const float distance = length(p - point);
            if (distance - tube.radius * scale >= surface) continue;
            surface = distance - tube.radius * scale;
            best = {point, ab, tube.radius * scale, distance};
        }
    }
    return best;
}

// Abstand eines Punkts von der Oberfläche der Griffe, innen negativ.
float clearance(const WheelShape& shape, float scale, Vec3 p) {
    const WheelContact c = nearestTube(shape, scale, p, true);
    return c.distance - c.radius;
}

// Legt den Daumen an das Lenkrad an. Er weicht als Ganzes aus und knickt nur so weit nach, wie es
// nötig ist. Steckt er in einem Rohr, kommt er auf der Seite heraus, auf der er beginnt; schwebt er
// knapp darüber, liegt er danach auf.
void restThumb(const WheelShape& shape, float scale, const Hand& hand, Vec3 start, Vec3 (&directions)[3]) {
    constexpr float kNear = 8 * kMm, kFar = 22 * kMm;  // Ein abgehobener Daumen soll abgehoben bleiben.
    const Vec3 base = start;
    float lengths[3];
    for (int i = 0; i < 3; ++i) lengths[i] = length(hand.joints[0][i + 2] - hand.joints[0][i + 1]);
    for (int pivot = 0; pivot < 3; ++pivot) {
        for (int pass = 0; pass < 8; ++pass) {
            float closest = 1e9f;
            Vec3 at, out;
            Vec3 joint = start;
            for (int i = pivot; i < 3; ++i) {
                for (const float t : {0.35f, 0.7f, 1.0f}) {
                    const Vec3 p = joint + directions[i] * (lengths[i] * t);
                    const WheelContact c = nearestTube(shape, scale, p, false);
                    const float over = c.distance - c.radius - hand.radius[0][i + 1] - kGlove;
                    if (over >= closest) continue;
                    closest = over;
                    at = p;
                    const Vec3 axis = normalizeOr(c.tangent, {0, 1, 0}), own = base - c.point;
                    const Vec3 side = normalizeOr(own - axis * dot(own, axis), {0, 0, 1});
                    out = normalizeOr(p - c.point, side);
                    if (dot(out, side) < 0.2f) out = normalizeOr(out + side * (1 - dot(out, side)), side);
                }
                joint = joint + directions[i] * lengths[i];
            }
            float shift = -closest;
            if (closest > 0) shift *= pivot == 0 ? 1 - smooth(kNear, kFar, closest) : 0.0f;
            if (std::fabs(shift) < 0.2f * kMm) break;
            const Vec3 lever = at - start;
            const Quat turn = rotationBetween(normalizeOr(lever, {0, 1, 0}), normalizeOr(lever + out * shift, {0, 1, 0}));
            for (int i = pivot; i < 3; ++i) directions[i] = rotate(turn, directions[i]);
        }
        start = start + directions[pivot] * lengths[pivot];
    }
}

// Beugt einen Finger Gelenk für Gelenk, bis jedes Glied aufliegt. Alles im Bezugssystem des
// Lenkrads; forward und palm spannen die Ebene auf, in der sich der Finger bewegt.
void wrapFinger(const WheelShape& shape, float scale, const Hand& hand, int f, Vec3 start, Vec3 forward, Vec3 palm,
                Vec3 (&directions)[3]) {
    constexpr float kLimit[3] = {1.45f, 1.75f, 1.05f};  // so weit beugt sich ein Gelenk höchstens
    constexpr float kStep = 0.06f;
    float flex = -0.2f;
    for (int i = 0; i < 3; ++i) {
        const float len = length(hand.joints[f][i + 2] - hand.joints[f][i + 1]);
        const float thick = hand.radius[f][i + 1] + kGlove;
        const auto direction = [&](float angle) { return forward * std::cos(angle) + palm * std::sin(angle); };
        const auto free = [&](float angle) {
            float least = 1e9f;
            for (const float t : {0.3f, 0.55f, 0.8f, 1.0f})
                least = std::min(least, clearance(shape, scale, start + direction(angle) * (len * t)) - thick);
            return least;
        };
        const float limit = (i == 0 ? 0 : flex) + kLimit[i];
        float before = free(flex);
        while (flex < limit) {
            const float next = std::min(flex + kStep, limit), after = free(next);
            if (after < 0 && after < before) {
                // Genau bis zur Berührung, sonst zittert der Finger im Raster der Schritte.
                flex += (next - flex) * clampf(before / (before - after), 0, 1);
                break;
            }
            flex = next;
            before = after;
        }
        directions[i] = direction(flex);
        start = start + directions[i] * len;
    }
}

}  // namespace

Pose handFrame(const Hand& h) {
    Vec3 knuckles;
    for (int f = 1; f < kFingers; ++f) knuckles = knuckles + h.joints[f][1] * 0.25f;
    Vec3 x = normalizeOr(h.joints[4][1] - h.joints[1][1], {1, 0, 0});
    if (h.left) x = -x;
    const Vec3 up = -h.palmNormal;
    const Vec3 y = normalizeOr(up - x * dot(up, x), {0, 1, 0});
    return {fromAxes(x, y, cross(x, y)), knuckles};
}

float handCurl(const Hand& h) { return (curl(h, 2) + curl(h, 3) + curl(h, 4)) / 3; }

Hand WheelGrip::apply(const Hand& measured, const WheelShape& shape, const Pose& wheel, float scale, float dt) {
    const Hand local = transformHand(inverse(wheel), measured);
    const Pose now = handFrame(local);

    // Mitte der Faust: dort liegt ein gegriffenes Rohr.
    const Vec3 palm = rotate(now.q, {0, -1, 0}), across = rotate(now.q, {1, 0, 0});
    const auto fist = [&](const Pose& hand, float radius) { return transform(hand, {0, -(kPalmDepth + radius), -6 * kMm}); };
    const WheelContact grip = bestGrip(shape, scale, [&](float radius) { return fist(now, radius); }, across);
    Vec3 tangent = grip.tangent;
    if (dot(tangent, across) < 0) tangent = -tangent;
    const float tilt = angleBetween(across, tangent);
    const float bend = handCurl(local);

    const bool before = m_holding;
    m_near = grip.distance < kReach && tilt < kMaxTilt;
    m_holding = m_holding ? bend > kOpen && grip.distance < kLetGo && tilt < kMaxTilt + 0.15f
                          : bend > kFist && grip.distance < kReach && tilt < kMaxTilt;
    if (m_holding) {
        // Die Handfläche liegt auf dem Griff auf. Schräg durch die Hand laufen darf er nur in ihr.
        Pose target = now;
        target.q = rotationBetween(normalizeOr(tangent - palm * dot(tangent, palm), tangent), tangent) * now.q;
        const Vec3 along = rotate(target.q, {1, 0, 0});
        const float slant = angleBetween(along, tangent);
        if (slant > kFreeTilt) target.q = axisAngle(cross(along, tangent), slant - kFreeTilt) * target.q;
        target.p = target.p + (grip.point - fist(target, grip.radius));
        // Im Bezugssystem des Lenkrads liegt eine greifende Hand still. Glätten nimmt dem Sensor das
        // Zittern, und beim Lenken dreht sich die Hand ohne Nachlauf mit.
        m_rest = before || m_amount > 0 ? blend(m_rest, target, 1 - std::exp(-dt / kSettleSeconds)) : target;
    }
    m_amount = clampf(m_amount + (m_holding ? dt : -dt) / kBlendSeconds, 0, 1);
    if (m_amount <= 0) return measured;
    const float amount = smooth(0, 1, m_amount);

    // Finger für die Lage am Griff lösen und als Richtungen relativ zur Hand merken.
    const Pose toHand = inverse(now), toRest = m_rest * toHand, pose = blend(now, m_rest, amount), move = pose * toHand;
    const Vec3 restPalm = rotate(m_rest.q, {0, -1, 0}), restForward = rotate(m_rest.q, {0, 0, -1});
    Hand out = transformHand(move, local);
    for (int f = 1; f < kFingers; ++f) {
        const Vec3 start = transform(toRest, local.joints[f][1]);
        // Quer zum Griff wickeln, auch wenn er etwas schräg in der Hand liegt.
        const WheelContact contact = nearestGrip(shape, scale, start + restPalm * (kPalmDepth + grip.radius));
        Vec3 forward = cross(contact.tangent, restPalm);
        if (dot(forward, restForward) < 0) forward = -forward;
        forward = normalizeOr(forward, restForward);
        const Vec3 palmward = normalizeOr(restPalm - contact.tangent * dot(restPalm, contact.tangent), restPalm);
        Vec3 wrapped[3];
        wrapFinger(shape, scale, local, f, start, forward, palmward, wrapped);

        // Gestreckte Finger liegen an der Schaltwippe oder auf einer Taste und bleiben, wie sie sind.
        const float weight = amount * smooth(0.35f, 0.85f, curl(local, f));
        for (int i = 0; i < 3; ++i) {
            const Vec3 bone = local.joints[f][i + 2] - local.joints[f][i + 1];
            const Vec3 seen = normalizeOr(rotate(move.q, bone), forward);
            const Vec3 held = rotate(pose.q * conjugate(m_rest.q), wrapped[i]);
            out.joints[f][i + 2] = out.joints[f][i + 1] + normalizeOr(lerp(seen, held, weight), held) * length(bone);
        }
    }
    // Den Daumen sieht der Sensor meist gut. Er behält seine Haltung und legt sich nur an.
    Vec3 thumb[3];
    for (int i = 0; i < 3; ++i) thumb[i] = normalizeOr(rotate(toRest.q, local.joints[0][i + 2] - local.joints[0][i + 1]), {0, 1, 0});
    restThumb(shape, scale, local, transform(toRest, local.joints[0][1]), thumb);
    for (int i = 0; i < 3; ++i) {
        const Vec3 bone = local.joints[0][i + 2] - local.joints[0][i + 1];
        const Vec3 held = rotate(pose.q * conjugate(m_rest.q), thumb[i]), seen = normalizeOr(rotate(move.q, bone), held);
        out.joints[0][i + 2] = out.joints[0][i + 1] + normalizeOr(lerp(seen, held, amount), held) * length(bone);
    }
    // Der Arm zeigt weiter dorthin, wo der echte Ellbogen ist.
    const Vec3 arm = local.elbow - local.wrist;
    out.elbow = out.wrist + normalizeOr(local.elbow - out.wrist, arm) * length(arm);
    return transformHand(wheel, out);
}

}  // namespace vra
