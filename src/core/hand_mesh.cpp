#include "core/hand_mesh.h"

#include <array>
#include <cstdlib>
#include <unordered_map>

namespace vra {
namespace {

// ---------------------------------------------------------------------------------------------
// Ruhehaltung

constexpr float kMm = 0.001f;

struct BoneFrame {
    Vec3 origin, x, y, z;  // z zeigt vom Knochenende zum Anfang, y zum Handrücken
    float len = 0;
    float radius = 0;
};

// Kleinste Drehung, die Richtung a auf Richtung b abbildet, angewendet auf v.
Vec3 transport(Vec3 a, Vec3 b, Vec3 v) {
    const Vec3 axis = cross(a, b);
    const float s = length(axis);
    if (s < 1e-5f) return v;
    return rotate(axisAngle(axis, std::atan2(s, dot(a, b))), v);
}

BoneFrame makeFrame(Vec3 a, Vec3 b, Vec3 up, float radius) {
    BoneFrame f;
    f.origin = a;
    f.len = length(b - a);
    f.radius = radius;
    f.z = normalizeOr(a - b, {0, 0, 1});
    f.x = normalizeOr(cross(up, f.z), {1, 0, 0});
    f.y = cross(f.z, f.x);
    return f;
}

// Knochenachsen nur aus Gelenkpositionen und Handflächennormale. Die Rollachse wird vom
// Handrücken aus entlang der Fingerkette mitgeführt, damit sie auch bei Faust stabil bleibt.
using Frames = std::array<BoneFrame, kArmBone + 1>;
Frames makeFrames(const Hand& h) {
    Frames frames;
    const Vec3 back = -h.palmNormal;
    const Vec3 palmForward = normalizeOr(h.joints[2][1] - h.wrist, {0, 0, -1});
    for (int f = 0; f < kFingers; ++f) {
        Vec3 dir = palmForward;
        Vec3 up = back;
        for (int b = 0; b < kFingerBones; ++b) {
            const Vec3 p0 = h.joints[f][b];
            const Vec3 p1 = h.joints[f][b + 1];
            const Vec3 next = normalizeOr(p1 - p0, dir);
            up = transport(dir, next, up);
            dir = next;
            frames[f * kFingerBones + b] = makeFrame(p0, p1, up, h.radius[f][b]);
        }
    }
    // Um seine wirkliche Länge kümmert sich der Ellbogen (computeSkin), sonst würde auch die Stulpe gestreckt.
    const Vec3 toElbow = normalizeOr(h.elbow - h.wrist, -palmForward);
    frames[kArmBone] = makeFrame(h.wrist, h.wrist + toElbow, back, h.armRadius);
    return frames;
}

float forearmLength(const Hand& h) {
    const float len = length(h.elbow - h.wrist);
    return len > 0.12f ? clampf(len, 0.20f, 0.34f) : kElbow * kMm;
}

// ---------------------------------------------------------------------------------------------
// Distanzfunktion

struct Cone {  // Kapsel mit unterschiedlichen Endradien
    Vec3 a, b;
    float ra, rb;
};

float distance(const Cone& c, Vec3 p) {
    const Vec3 ab = c.b - c.a;
    const float t = clampf(dot(p - c.a, ab) / std::max(dot(ab, ab), 1e-12f), 0, 1);
    return length(p - lerp(c.a, c.b, t)) - (c.ra + (c.rb - c.ra) * t);
}

float smoothStep(float lo, float hi, float x) {
    const float t = clampf((x - lo) / (hi - lo), 0, 1);
    return t * t * (3 - 2 * t);
}

float smoothMin(float a, float b, float k) {
    const float h = std::max(k - std::fabs(a - b), 0.0f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}

struct Shape {
    static constexpr float kGlove = 1.8f * kMm;  // Handschuh trägt auf

    struct Pad {  // Polster über dem Knöchel, von oben gesehen ein Langloch
        Vec3 a, b;
        float radius;
    };

    std::array<std::array<Cone, 3>, kFingers> fingers;
    std::vector<Cone> palm;
    std::array<Pad, kFingers - 1> pads;
    Cone cuff;

    explicit Shape(const Hand& h) {
        for (int f = 0; f < kFingers; ++f) {
            for (int b = 1; b < kFingerBones; ++b) {
                const float r0 = h.radius[f][b];
                const float r1 = b + 1 < kFingerBones ? h.radius[f][b + 1] : r0 * 0.9f;
                Vec3 end = h.joints[f][b + 1];
                if (b == 3) {  // Kuppe soll an der gemessenen Spitze enden
                    end = end - normalizeOr(end - h.joints[f][b], {0, 0, -1}) * (r1 * 0.8f);
                }
                fingers[f][b - 1] = {h.joints[f][b], end, r0 + kGlove, r1 + kGlove};
            }
        }
        const auto add = [this](Vec3 a, Vec3 b, float ra, float rb) {
            palm.push_back({a, b, ra * kMm + kGlove, rb * kMm + kGlove});
        };
        const auto& j = h.joints;
        for (int f = 1; f < kFingers; ++f) {
            add(j[f][0], j[f][1], f == 4 ? 11.5f : 12.5f, f == 4 ? 10.0f : 11.0f);
            if (f > 1) {
                add(lerp(j[f - 1][0], j[f][0], 0.5f), lerp(j[f - 1][1], j[f][1], 0.5f) + Vec3{0, 0, 4 * kMm},
                    12.0f, 9.5f);
            }
            const Vec3 back = normalizeOr(j[f][0] - j[f][1], {0, 0, 1}), front = normalizeOr(j[f][2] - j[f][1], {0, 0, -1});
            pads[f - 1] = {j[f][1] + back * (10 * kMm), j[f][1] + front * (9 * kMm), (f == 4 ? 5.8f : 7.0f) * kMm};
        }
        const Vec3 thumbBase = j[0][1];
        add(thumbBase, j[0][2], 13.5f, 11.5f);                                    // Daumenballen
        add(thumbBase + Vec3{8, -2, 4} * kMm, lerp(j[1][0], j[1][1], 0.75f) + Vec3{0, -4 * kMm, 0},
            12.0f, 9.0f);                                                         // Haut Daumen-Zeigefinger
        add(j[4][0] + Vec3{3, -4, 2} * kMm, lerp(j[4][0], j[4][1], 0.7f) + Vec3{0, -4 * kMm, 0},
            12.0f, 10.0f);                                                        // Kleinfingerballen
        add({-13 * kMm, 0, 2 * kMm}, {13 * kMm, 0, 2 * kMm}, 15.0f, 15.0f);       // Handgelenk
        cuff = {{0, 0, 12 * kMm}, {0, 0, 78 * kMm}, 25 * kMm, 28 * kMm};
    }

    float cuffDistance(Vec3 p) const {
        p.y *= 1.35f;  // Unterarm ist flacher als breit
        return distance(cuff, p) / 1.35f;
    }
    float fingerDistance(int f, Vec3 p) const {
        float d = distance(fingers[f][0], p);
        for (int b = 1; b < 3; ++b) d = smoothMin(d, distance(fingers[f][b], p), 1.5f * kMm);  // mehr würde die Gelenke aufblähen
        return d;
    }
    float palmDistance(Vec3 p) const {
        float d = 1.0f;
        for (const Cone& c : palm) d = smoothMin(d, distance(c, p), 8 * kMm);
        return smoothMin(d, cuffDistance(p), 14 * kMm);
    }
    // Glatte Hand ohne Aufsätze.
    float body(Vec3 p) const {
        float d = palmDistance(p);
        for (int f = 0; f < kFingers; ++f) d = smoothMin(d, fingerDistance(f, p), 6 * kMm);
        return d;
    }
    // Abstand zum Polsterrand von oben gesehen, innen positiv.
    float padEdge(Vec3 p) const {
        float edge = -1.0f;
        for (const Pad& pad : pads) {
            const Vec3 ab = pad.b - pad.a;
            const float t = clampf(dot(p - pad.a, ab) / dot(ab, ab), 0, 1);
            const Vec3 d = p - lerp(pad.a, pad.b, t);
            if (d.y > 0) edge = std::max(edge, pad.radius - std::sqrt(d.x * d.x + d.z * d.z));
        }
        return edge;
    }
    // Aufgesetzte Teile als Höhe über der glatten Hand, höchstens kMaxRelief.
    static constexpr float kMaxRelief = 2.5f * kMm;
    float relief(Vec3 p) const {
        const float z = p.z / kMm;
        float h = 1.7f * smoothStep(-0.3f, 2.2f, padEdge(p) / kMm);
        h += 1.3f * smoothStep(kStrapStart - 0.6f, kStrapStart + 0.6f, z) * (1 - smoothStep(kStrapEnd - 0.6f, kStrapEnd + 0.6f, z));
        h += 2.2f * smoothStep(kStrapEnd, kCuffEnd - 6, z) * (1 - smoothStep(kCuffEnd - 1.2f, kCuffEnd + 1.6f, z));
        h -= 0.9f * smoothStep(-2, 5, z) * (1 - smoothStep(11, kStrapStart, z));  // Gummizug schnürt ein
        return h * kMm;
    }
    float operator()(Vec3 p) const { return body(p) - relief(p); }
};

// ---------------------------------------------------------------------------------------------
// Gewichte und Handschuhdaten

void assignWeights(const Shape& shape, const Hand& bind, HandVertex& v) {
    std::array<float, kArmBone + 1> dist;
    dist.fill(1.0f);
    for (int f = 0; f < kFingers; ++f) {
        if (f > 0) {
            const Cone c{bind.joints[f][0], bind.joints[f][1], 11.5f * kMm + Shape::kGlove, 11.0f * kMm + Shape::kGlove};
            dist[f * kFingerBones] = distance(c, v.position);
        }
        for (int b = 0; b < 3; ++b) dist[f * kFingerBones + 1 + b] = distance(shape.fingers[f][b], v.position);
    }
    dist[kArmBone] = shape.cuffDistance(v.position);

    const int best = static_cast<int>(std::min_element(dist.begin(), dist.end()) - dist.begin());
    const int bestFinger = best / kFingerBones, bestJoint = best % kFingerBones;

    struct Candidate { int bone; float w; };
    std::vector<Candidate> candidates;
    for (int i = 0; i <= kArmBone; ++i) {
        const int finger = i / kFingerBones, joint = i % kFingerBones;
        bool allowed;
        if (i == kArmBone || best == kArmBone) {
            // Der Arm mischt sich nur mit der Mittelhand.
            allowed = i == best || (i == kArmBone ? bestJoint == 0 || best == 1 : joint == 0 || i == 1);
        } else if (finger == bestFinger) {
            allowed = std::abs(joint - bestJoint) <= 1;
        } else {
            // Benachbarte Finger teilen sich nur Handfläche und Fingeransatz.
            allowed = joint <= 1 && bestJoint <= 1 && std::abs(finger - bestFinger) <= 1;
        }
        if (!allowed || (finger == 0 && joint == 0)) continue;  // Daumen hat keine Mittelhand
        const float w = std::exp(-(dist[i] - dist[best]) / (3.0f * kMm));
        if (w > 0.02f) candidates.push_back({i, w});
    }
    std::sort(candidates.begin(), candidates.end(), [](auto& a, auto& b) { return a.w > b.w; });
    if (candidates.size() > 4) candidates.resize(4);

    float sum = 0;
    for (const auto& c : candidates) sum += c.w;
    int rest = 255;
    for (size_t i = 0; i < 4; ++i) {
        v.bones[i] = static_cast<uint8_t>(i < candidates.size() ? candidates[i].bone : best);
        v.weights[i] = i < candidates.size() ? static_cast<uint8_t>(candidates[i].w / sum * 255.0f) : 0;
        rest -= v.weights[i];
    }
    v.weights[0] = static_cast<uint8_t>(v.weights[0] + rest);
}

template <class Field>
Vec3 gradient(const Field& field, Vec3 p) {
    const float e = 0.5f * kMm;
    return normalizeOr({field(p + Vec3{e, 0, 0}) - field(p - Vec3{e, 0, 0}), field(p + Vec3{0, e, 0}) - field(p - Vec3{0, e, 0}),
                        field(p + Vec3{0, 0, e}) - field(p - Vec3{0, 0, e})}, {0, 1, 0});
}

void assignGlove(const Shape& shape, const Hand& bind, HandVertex& v) {
    const Vec3 p = v.position;
    const Vec3 smooth = gradient([&](Vec3 q) { return shape.body(q); }, p);

    v.pad = clampf(std::min(shape.padEdge(p) / kMm, (smooth.y - 0.25f) * 20), -6, 6);
    v.side = 10.5f * std::asin(clampf(smooth.y, -1, 1));

    // Lage entlang des nächsten Fingers. Am Übergang zweier Glieder weich gemischt, sonst
    // bekäme die Innenseite des Knicks einen Sprung.
    float best = 1.0f;
    for (int f = 0; f < kFingers; ++f) {
        std::array<float, kFingerBones> dist, at;
        dist.fill(1.0f);
        for (int b = f == 0 ? 1 : 0; b < kFingerBones; ++b) {
            const Vec3 a = bind.joints[f][b], ab = bind.joints[f][b + 1] - a;
            const float t = dot(p - a, ab) / dot(ab, ab);
            dist[b] = length(p - a - ab * clampf(t, 0, 1));
            at[b] = static_cast<float>(b - 1) + t;  // darf über das Glied hinausreichen, damit der Abstand stimmt
        }
        const float nearest = *std::min_element(dist.begin(), dist.end());
        if (nearest >= best) continue;
        best = nearest;
        float sum = 0, total = 0;
        for (int b = f == 0 ? 1 : 0; b < kFingerBones; ++b) {
            const float w = std::exp((nearest - dist[b]) / (1.5f * kMm));
            sum += w * at[b];
            total += w;
        }
        v.joint = clampf(sum / total, -1, 3);
    }

    // Wie viel Platz ist über dem Punkt? In Fingerzwischenräumen und Falten wird es dunkler.
    float open = 0, sum = 0;
    for (const float step : {2.0f, 5.0f, 10.0f, 18.0f}) {
        const float weight = 1 / (step + 4);
        open += weight * clampf(shape(p + v.normal * (step * kMm)) / (step * kMm), 0, 1);
        sum += weight;
    }
    v.occlusion = open / sum;
}

// ---------------------------------------------------------------------------------------------
// Ärmel des Rennanzugs: kommt unter der Stulpe hervor und reicht bis über den Ellbogen.

constexpr float kSleeveStart = kCuffEnd - 5;  // steckt noch in der Stulpe

// Wie tief eine Falte an dieser Stelle einschneidet, 0 bis 1.
float crease(float z, float angle) {
    const float phase = z * 0.115f + 0.9f * std::sin(angle + 0.7f) + 0.55f * std::sin(2 * angle - z * 0.021f) + 0.35f * std::sin(3 * angle + z * 0.05f);
    const float deep = 1 - std::fabs(std::sin(phase));
    return deep * deep * (0.55f + 0.45f * std::sin(angle * 1.5f + z * 0.033f + 1));
}

// angle: 0 = Handrücken, in Richtung +x. Ergebnis in mm.
Vec3 sleeveSurface(float z, float angle) {
    // Halbe Breite des Ärmels entlang des Arms: eng an der Stulpe, am Muskel am dicksten.
    constexpr float kShape[][2] = {{kSleeveStart, 24.5f}, {62, 29}, {80, 32}, {120, 36}, {170, 42}, {215, 45}, {260, 45}, {290, 41}, {kSleeveEnd, 0}};
    constexpr int kCount = static_cast<int>(std::size(kShape));
    int i = 0;
    while (i + 2 < kCount && z > kShape[i + 1][0]) ++i;
    float wide;
    if (i == kCount - 2) {  // Ende als Halbkugel
        const float t = clampf((z - kShape[i][0]) / (kSleeveEnd - kShape[i][0]), 0, 1);
        wide = kShape[i][1] * std::sqrt(std::max(1 - t * t, 0.0f));
    } else {  // glatt durch alle Stützstellen
        const auto slope = [&](int k) {
            k = std::clamp(k, 1, kCount - 3);
            return (kShape[k + 1][1] - kShape[k - 1][1]) / (kShape[k + 1][0] - kShape[k - 1][0]);
        };
        const float h = kShape[i + 1][0] - kShape[i][0], t = (z - kShape[i][0]) / h, t2 = t * t, t3 = t2 * t;
        wide = (2 * t3 - 3 * t2 + 1) * kShape[i][1] + (t3 - 2 * t2 + t) * h * slope(i) + (3 * t2 - 2 * t3) * kShape[i + 1][1] + (t3 - t2) * h * slope(i + 1);
    }
    const float flat = 1.35f - 0.23f * smoothStep(70, 190, z);  // am Handgelenk flacher als am Ellbogen
    // Der Stoff wirft Falten: über der Stulpe gestaucht, am Ellbogen in der Beuge am stärksten.
    const float deep = smoothStep(60, 72, z) * (1.1f + 0.9f * (1 - smoothStep(75, 110, z)) + 1.2f * smoothStep(165, 235, z));
    wide -= deep * crease(z, angle) * std::min(wide / 20, 1.0f);
    return {wide * std::sin(angle), wide * std::cos(angle) / flat, z};
}

void addSleeve(HandMesh& mesh) {
    constexpr int kAround = 64, kAlong = 84;
    const auto first = static_cast<uint32_t>(mesh.vertices.size());
    for (int ring = 0; ring <= kAlong; ++ring) {
        // Am runden Ende liegen die Ringe dichter.
        const float t = static_cast<float>(ring) / kAlong, even = kSleeveStart + (kSleeveEnd - kSleeveStart) * t;
        const float z = ring == kAlong ? kSleeveEnd - 0.01f : std::min(even + 4.0f * smoothStep(0.85f, 1, t) * (1 - t) * 10, kSleeveEnd - 0.01f);
        for (int step = 0; step < kAround; ++step) {
            const float angle = 2 * kPi * step / kAround;
            HandVertex v{};
            const Vec3 p = sleeveSurface(z, angle);
            v.position = p * kMm;
            const Vec3 along = sleeveSurface(std::min(z + 0.8f, kSleeveEnd - 0.005f), angle) - sleeveSurface(z - 0.8f, angle);
            const Vec3 around = sleeveSurface(z, angle + 0.02f) - sleeveSurface(z, angle - 0.02f);
            v.normal = ring == kAlong ? Vec3{0, 0, 1} : normalizeOr(cross(along, around), {0, 0, 1});
            v.pad = -6;
            v.joint = -1;
            v.side = 10.5f * std::asin(clampf(v.normal.y, -1, 1));
            v.occlusion = (1 - 0.5f * crease(z, angle) * smoothStep(60, 72, z)) * (0.35f + 0.65f * smoothStep(kCuffEnd, kCuffEnd + 9, z));
            // Zwischen Stulpe und Ellbogen gleichmäßig gestreckt
            const int elbow = static_cast<int>(clampf((z - 75) / (kElbow - 75), 0, 1) * 255 + 0.5f);
            v.bones[0] = kArmBone, v.bones[1] = kElbowBone;
            v.weights[0] = static_cast<uint8_t>(255 - elbow), v.weights[1] = static_cast<uint8_t>(elbow);
            mesh.vertices.push_back(v);
        }
    }
    for (uint32_t ring = 0; ring < kAlong; ++ring) {
        for (uint32_t step = 0; step < kAround; ++step) {
            const uint32_t next = (step + 1) % kAround, a = first + ring * kAround, b = a + kAround;
            for (const uint32_t i : {a + step, b + next, a + next, a + step, b + step, b + next}) mesh.indices.push_back(i);
        }
    }
}

}  // namespace

Hand bindHand() {
    Hand h;
    h.left = false;
    h.confidence = 1;
    h.palmNormal = {0, -1, 0};
    // Gelenke in Millimetern, Durchschnittsmaße.
    const float j[kFingers][kFingerJoints][3] = {
        {{-19, -7, -10}, {-19, -7, -10}, {-46, -15, -45}, {-63, -17, -73}, {-75, -18, -96}},
        {{-13, 1, -8}, {-27, 3, -76}, {-34, 2, -115}, {-38, 0, -138}, {-41, -2, -161}},
        {{-3, 2, -8}, {-4, 5, -77}, {-5, 4, -121}, {-5, 2, -148}, {-5, 0, -173}},
        {{7, 1, -8}, {16, 3, -71}, {23, 2, -111}, {27, 0, -137}, {30, -2, -161}},
        {{15, -1, -8}, {33, -1, -62}, {45, -2, -94}, {51, -4, -112}, {57, -6, -133}},
    };
    const float r[kFingers][kFingerBones] = {
        {11, 11, 10, 9}, {9.5f, 9.2f, 8.2f, 7.4f}, {9.5f, 9.4f, 8.4f, 7.6f},
        {9, 8.9f, 8.0f, 7.2f}, {8, 7.8f, 7.0f, 6.4f}};
    for (int f = 0; f < kFingers; ++f) {
        for (int i = 0; i < kFingerJoints; ++i) {
            h.joints[f][i] = Vec3{j[f][i][0], j[f][i][1], j[f][i][2]} * kMm;
        }
        for (int b = 0; b < kFingerBones; ++b) h.radius[f][b] = r[f][b] * kMm;
    }
    h.wrist = {0, 0, 0};
    h.elbow = {0, 0, 0.26f};
    h.armRadius = 0.029f;
    h.palm = lerp(h.joints[2][0], h.joints[2][1], 0.6f);
    return h;
}

HandMesh buildHandMesh() {
    // "Surface Nets": je geschnittener Zelle ein Punkt, je geschnittener Gitterkante ein Viereck.
    const Hand bind = bindHand();
    const Shape shape(bind);
    const float cell = 1.5f * kMm;
    const Vec3 lo{-93 * kMm, -42 * kMm, -186 * kMm};
    const int nx = 111, ny = 51, nz = 174;  // endet im Ärmel, der den Rest übernimmt
    const auto at = [&](int x, int y, int z) { return lo + Vec3{float(x), float(y), float(z)} * cell; };
    const auto id = [&](int x, int y, int z) { return (z * ny + y) * nx + x; };

    std::vector<float> field(static_cast<size_t>(nx) * ny * nz);
    // Nur nahe der Oberfläche genau rechnen: Liegt ein ganzer Würfel weit weg, genügt sein Mittelwert.
    constexpr int kBlock = 6;
    const float reach = cell * kBlock * 0.5f * 1.7321f + Shape::kMaxRelief + cell;
    for (int bz = 0; bz < nz; bz += kBlock) {
        for (int by = 0; by < ny; by += kBlock) {
            for (int bx = 0; bx < nx; bx += kBlock) {
                const float middle = shape(at(bx, by, bz) + Vec3{1, 1, 1} * (cell * (kBlock - 1) * 0.5f));
                const bool near = std::fabs(middle) < reach;
                for (int z = bz; z < std::min(bz + kBlock, nz); ++z)
                    for (int y = by; y < std::min(by + kBlock, ny); ++y)
                        for (int x = bx; x < std::min(bx + kBlock, nx); ++x)
                            field[id(x, y, z)] = near ? shape(at(x, y, z)) : middle;
            }
        }
    }

    HandMesh mesh;
    std::unordered_map<int, uint32_t> cellVertex;
    for (int z = 0; z + 1 < nz; ++z) {
        for (int y = 0; y + 1 < ny; ++y) {
            for (int x = 0; x + 1 < nx; ++x) {
                Vec3 sum;
                int crossings = 0;
                const auto edge = [&](int ax, int ay, int az, int bx, int by, int bz) {
                    const float a = field[id(x + ax, y + ay, z + az)], b = field[id(x + bx, y + by, z + bz)];
                    if ((a < 0) == (b < 0)) return;
                    sum = sum + lerp(at(x + ax, y + ay, z + az), at(x + bx, y + by, z + bz), a / (a - b));
                    ++crossings;
                };
                for (int i = 0; i < 2; ++i) {
                    for (int k = 0; k < 2; ++k) {
                        edge(0, i, k, 1, i, k);
                        edge(i, 0, k, i, 1, k);
                        edge(i, k, 0, i, k, 1);
                    }
                }
                if (!crossings) continue;
                HandVertex v{};
                v.position = sum * (1.0f / crossings);
                // Punkt exakt auf die Oberfläche ziehen, das glättet die Rasterung.
                v.position = v.position - gradient(shape, v.position) * shape(v.position);
                v.normal = gradient(shape, v.position);
                assignWeights(shape, bind, v);
                assignGlove(shape, bind, v);
                cellVertex[id(x, y, z)] = static_cast<uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back(v);
            }
        }
    }

    // Vierecke um jede Gitterkante; Umlaufsinn so, dass die Vorderseite nach außen zeigt.
    const int step[3] = {1, nx, nx * ny};
    for (int z = 1; z + 1 < nz; ++z) {
        for (int y = 1; y + 1 < ny; ++y) {
            for (int x = 1; x + 1 < nx; ++x) {
                const int c = id(x, y, z);
                for (int axis = 0; axis < 3; ++axis) {
                    const bool in0 = field[c] < 0, in1 = field[c + step[axis]] < 0;
                    if (in0 == in1) continue;
                    const int u = step[(axis + 1) % 3], w = step[(axis + 2) % 3];
                    uint32_t q[4] = {cellVertex.at(c - u - w), cellVertex.at(c - w), cellVertex.at(c),
                                     cellVertex.at(c - u)};
                    if (!in0) std::swap(q[1], q[3]);
                    for (const int i : {0, 1, 2, 0, 2, 3}) mesh.indices.push_back(q[i]);
                }
            }
        }
    }

    // Hinter der Stulpe verschwindet der Handschuh im Ärmel.
    for (HandVertex& v : mesh.vertices) {
        const float shrink = 1 - 0.14f * smoothStep(kCuffEnd + 1.6f, kCuffEnd + 6, v.position.z / kMm);
        v.position.x *= shrink;
        v.position.y *= shrink;
    }
    addSleeve(mesh);
    return mesh;
}

Vec3 sleevePoint(const Hand& hand, float z) {
    const Vec3 toElbow = normalizeOr(hand.elbow - hand.wrist, {0, 0, 1});
    return hand.wrist + toElbow * (z * kMm + (forearmLength(hand) - kElbow * kMm) * clampf((z - 75) / (kElbow - 75), 0, 1));
}

void computeSkin(const Hand& hand, Mat34 (&skin)[kBones]) {
    static const Frames bind = makeFrames(bindHand());

    // Linke Hände an der yz-Ebene spiegeln, als rechte Hand berechnen und zurückspiegeln.
    Hand h = hand;
    if (hand.left) {
        const auto mirror = [](Vec3& v) { v.x = -v.x; };
        mirror(h.palm);
        mirror(h.palmNormal);
        mirror(h.wrist);
        mirror(h.elbow);
        for (auto& finger : h.joints)
            for (Vec3& j : finger) mirror(j);
    }
    const Frames live = makeFrames(h);
    for (int i = 0; i <= kArmBone; ++i) {
        const BoneFrame& a = bind[i];
        const BoneFrame& b = live[i];
        const float thick = b.radius > 0 ? clampf(b.radius / a.radius, 0.8f, 1.3f) : 1.0f;
        const float along = a.len > 1e-4f && b.len > 1e-4f ? clampf(b.len / a.len, 0.5f, 1.8f) : 1.0f;
        const Mat34 toBone = {{{a.x.x, a.x.y, a.x.z, -dot(a.x, a.origin)},
                               {a.y.x, a.y.y, a.y.z, -dot(a.y, a.origin)},
                               {a.z.x, a.z.y, a.z.z, -dot(a.z, a.origin)}}};
        skin[i] = fromColumns(b.x * thick, b.y * thick, b.z * along, b.origin) * toBone;
        if (hand.left) {
            for (float& v : skin[i].m[0]) v = -v;
        }
    }
    const Vec3 longer = normalizeOr(hand.elbow - hand.wrist, {}) * (forearmLength(hand) - kElbow * kMm);
    skin[kElbowBone] = skin[kArmBone];
    skin[kElbowBone].m[0][3] += longer.x;
    skin[kElbowBone].m[1][3] += longer.y;
    skin[kElbowBone].m[2][3] += longer.z;
}

}  // namespace vra
