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
std::array<BoneFrame, kBones> makeFrames(const Hand& h) {
    std::array<BoneFrame, kBones> frames;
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
    // Der Unterarm wird nur als kurzer Bund gezeigt, seine Länge spielt keine Rolle.
    const Vec3 toElbow = normalizeOr(h.elbow - h.wrist, -palmForward);
    frames[kArmBone] = makeFrame(h.wrist, h.wrist + toElbow, back, h.armRadius);
    return frames;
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

float smoothMin(float a, float b, float k) {
    const float h = std::max(k - std::fabs(a - b), 0.0f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}

struct Shape {
    std::array<std::array<Cone, 3>, kFingers> fingers;
    std::vector<Cone> palm;
    Cone cuff;

    explicit Shape(const Hand& h) {
        for (int f = 0; f < kFingers; ++f) {
            for (int b = 1; b < kFingerBones; ++b) {
                const float r0 = h.radius[f][b];
                const float r1 = b + 1 < kFingerBones ? h.radius[f][b + 1] : r0 * 0.86f;
                Vec3 end = h.joints[f][b + 1];
                if (b == 3) {  // Kuppe soll an der gemessenen Spitze enden
                    end = end - normalizeOr(end - h.joints[f][b], {0, 0, -1}) * (r1 * 0.8f);
                }
                fingers[f][b - 1] = {h.joints[f][b], end, r0, r1};
            }
        }
        const auto add = [this](Vec3 a, Vec3 b, float ra, float rb) {
            palm.push_back({a, b, ra * kMm, rb * kMm});
        };
        const auto& j = h.joints;
        for (int f = 1; f < kFingers; ++f) {
            add(j[f][0], j[f][1], f == 4 ? 11.5f : 12.5f, f == 4 ? 10.0f : 11.0f);
            if (f > 1) {
                add(lerp(j[f - 1][0], j[f][0], 0.5f), lerp(j[f - 1][1], j[f][1], 0.5f) + Vec3{0, 0, 4 * kMm},
                    12.0f, 9.5f);
            }
        }
        const Vec3 thumbBase = j[0][1];
        add(thumbBase, j[0][2], 13.5f, 11.5f);                                    // Daumenballen
        add(thumbBase + Vec3{8, -2, 4} * kMm, lerp(j[1][0], j[1][1], 0.75f) + Vec3{0, -4 * kMm, 0},
            12.0f, 9.0f);                                                         // Haut Daumen-Zeigefinger
        add(j[4][0] + Vec3{3, -4, 2} * kMm, lerp(j[4][0], j[4][1], 0.7f) + Vec3{0, -4 * kMm, 0},
            12.0f, 10.0f);                                                        // Kleinfingerballen
        add({-13 * kMm, 0, 2 * kMm}, {13 * kMm, 0, 2 * kMm}, 15.0f, 15.0f);       // Handgelenk
        cuff = {{0, 0, 12 * kMm}, {0, 0, 75 * kMm}, 24 * kMm, 29 * kMm};
    }

    float cuffDistance(Vec3 p) const {
        p.y *= 1.35f;  // Unterarm ist flacher als breit
        return distance(cuff, p) / 1.35f;
    }
    float fingerDistance(int f, Vec3 p) const {
        float d = distance(fingers[f][0], p);
        for (int b = 1; b < 3; ++b) d = smoothMin(d, distance(fingers[f][b], p), 4 * kMm);
        return d;
    }
    float palmDistance(Vec3 p) const {
        float d = 1.0f;
        for (const Cone& c : palm) d = smoothMin(d, distance(c, p), 8 * kMm);
        return smoothMin(d, cuffDistance(p), 14 * kMm);
    }
    float operator()(Vec3 p) const {
        float d = palmDistance(p);
        for (int f = 0; f < kFingers; ++f) d = smoothMin(d, fingerDistance(f, p), 6 * kMm);
        return d;
    }
};

// ---------------------------------------------------------------------------------------------
// Gewichte und Farben

void assignWeights(const Shape& shape, const Hand& bind, HandVertex& v) {
    std::array<float, kBones> dist;
    dist.fill(1.0f);
    for (int f = 0; f < kFingers; ++f) {
        if (f > 0) {
            const Cone c{bind.joints[f][0], bind.joints[f][1], 11.5f * kMm, 11.0f * kMm};
            dist[f * kFingerBones] = distance(c, v.position);
        }
        for (int b = 0; b < 3; ++b) dist[f * kFingerBones + 1 + b] = distance(shape.fingers[f][b], v.position);
    }
    dist[kArmBone] = shape.cuffDistance(v.position);

    const int best = static_cast<int>(std::min_element(dist.begin(), dist.end()) - dist.begin());
    const int bestFinger = best / kFingerBones, bestJoint = best % kFingerBones;

    struct Candidate { int bone; float w; };
    std::vector<Candidate> candidates;
    for (int i = 0; i < kBones; ++i) {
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

void assignColor(const Hand& bind, HandVertex& v) {
    const Vec3 p = v.position;
    // Akzentmuster als Abstand zur Farbkante (0.5 = Kante, 2 mm Übergang). Der Shader macht
    // daraus eine scharfe Linie, die nicht dem groben Punktraster folgt.
    float edge = -1.0f;
    for (int f = 1; f < kFingers; ++f) {  // Streifen auf dem Handrücken je Finger
        const Vec3 a = lerp(bind.joints[f][0], bind.joints[f][1], 0.55f), b = bind.joints[f][3];
        const float t = clampf(dot(p - a, b - a) / dot(b - a, b - a), 0, 1);
        const Vec3 d = p - lerp(a, b, t);
        const float stripe = 3.4f * kMm - std::sqrt(d.x * d.x + d.z * d.z);
        edge = std::max(edge, std::min(stripe, (v.normal.y - 0.15f) * 8 * kMm));
    }
    edge = std::max(edge, 5 * kMm - std::fabs(p.z - 22 * kMm));  // Bündchen

    v.color[0] = clampf(0.5f + edge / (4 * kMm), 0, 1);
    v.color[1] = v.normal.y < -0.25f && p.z < 8 * kMm ? 0.20f : 0.32f;  // Innenfläche etwas dunkler
    v.color[2] = v.normal.y < -0.25f ? 0.15f : 0.35f;
    v.color[3] = 1.0f - clampf((p.z - 50 * kMm) / (30 * kMm), 0, 1);  // Arm läuft weich aus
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
    const float cell = 2.0f * kMm;
    const Vec3 lo{-92 * kMm, -42 * kMm, -186 * kMm};
    const int nx = 82, ny = 38, nz = 148;
    const auto at = [&](int x, int y, int z) { return lo + Vec3{float(x), float(y), float(z)} * cell; };
    const auto id = [&](int x, int y, int z) { return (z * ny + y) * nx + x; };

    std::vector<float> field(static_cast<size_t>(nx) * ny * nz);
    for (int z = 0; z < nz; ++z)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) field[id(x, y, z)] = shape(at(x, y, z));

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
                const auto gradient = [&](Vec3 p) {
                    const float e = 0.5f * kMm;
                    return normalizeOr({shape(p + Vec3{e, 0, 0}) - shape(p - Vec3{e, 0, 0}),
                                        shape(p + Vec3{0, e, 0}) - shape(p - Vec3{0, e, 0}),
                                        shape(p + Vec3{0, 0, e}) - shape(p - Vec3{0, 0, e})}, {0, 1, 0});
                };
                // Punkt exakt auf die Oberfläche ziehen, das glättet die Rasterung.
                v.position = v.position - gradient(v.position) * shape(v.position);
                v.normal = gradient(v.position);
                assignWeights(shape, bind, v);
                assignColor(bind, v);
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
    return mesh;
}

void computeSkin(const Hand& hand, Mat34 (&skin)[kBones]) {
    static const std::array<BoneFrame, kBones> bind = makeFrames(bindHand());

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
    const std::array<BoneFrame, kBones> live = makeFrames(h);
    for (int i = 0; i < kBones; ++i) {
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
}

}  // namespace vra
