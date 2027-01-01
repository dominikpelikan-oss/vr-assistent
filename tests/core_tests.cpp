// Prüft den plattformunabhängigen Kern (läuft unter Linux und Windows).
#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/config.h"
#include "core/hand.h"
#include "core/hand_mesh.h"
#include "core/holo_window.h"

using namespace vra;

static int g_failed = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FEHLER %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failed;                                                \
        }                                                              \
    } while (0)

static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) < eps; }
static bool near(Vec3 a, Vec3 b, float eps = 1e-4f) { return length(a - b) < eps; }

static void testMath() {
    const Quat q = axisAngle({0.3f, -0.7f, 0.2f}, 1.1f);
    const Quat r = fromAxes(rotate(q, {1, 0, 0}), rotate(q, {0, 1, 0}), rotate(q, {0, 0, 1}));
    CHECK(near(rotate(q, {1, 2, 3}), rotate(r, {1, 2, 3})));
    CHECK(near(rotate(axisAngle({0, 1, 0}, kPi / 2), {0, 0, -1}), {-1, 0, 0}));  // Drehung nach links
    // Alle vier Zweige von fromAxes: 180°-Drehungen um jede Achse.
    for (Vec3 axis : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}) {
        const Quat h = axisAngle(axis, kPi);
        const Quat s = fromAxes(rotate(h, {1, 0, 0}), rotate(h, {0, 1, 0}), rotate(h, {0, 0, 1}));
        CHECK(near(rotate(h, {1, 2, 3}), rotate(s, {1, 2, 3}), 1e-3f));
    }
    const Pose a{axisAngle({0, 1, 0}, 0.5f), {1, 2, 3}}, b{axisAngle({1, 0, 0}, -0.4f), {0, 1, 0}};
    CHECK(near(transform(a * b, {1, 1, 1}), transform(a, transform(b, {1, 1, 1}))));
}

static void testConfig() {
    Config c;
    c.mount.type = MountType::Desk;
    c.mount.zMm = -123.5f;
    c.hands.enabled = false;
    c.hands.mode = HandMode::Flat;
    c.hands.color[1] = 0.25f;
    c.panel.source = PanelSource::Desktop;
    c.panel.distanceM = 2.25f;
    const Config r = Config::parse(c.serialize());
    CHECK(r.serialize() == c.serialize());
    CHECK(r.mount.type == MountType::Desk && near(r.mount.zMm, -123.5f) && !r.hands.enabled);

    const Config bad = Config::parse(
        "hands_opacity = 99\r\nhands_resolution = abc\nmenu_width_m = nan\nhands_mode = 7\n"
        "quatsch\nunbekannt = 1\nsensor_x_mm = 12,5\nhands_enabled = vielleicht\n= 3\n");
    CHECK(near(bad.hands.opacity, 1.0f));
    CHECK(bad.hands.resolution == HandConfig{}.resolution);
    CHECK(near(bad.panel.widthM, PanelConfig{}.widthM));
    CHECK(bad.hands.mode == HandMode::Flat);
    CHECK(near(bad.mount.xMm, 0));
    CHECK(bad.hands.enabled);
    CHECK(Config::parse("").serialize() == Config{}.serialize());
}

static void testMount() {
    MountConfig m;
    m.xMm = 0;
    m.yMm = 20;
    m.zMm = -100;
    // 40 cm vor dem Sensor -> 50 cm vor den Augen.
    CHECK(near(transform(sensorPose(m), {0, 0.4f, 0}), {0, 0.02f, -0.5f}));
    // Leap +x zeigt am Headset nach links, Leap +z nach unten.
    CHECK(near(transform(sensorPose(m), {0.1f, 0, 0}), {-0.1f, 0.02f, -0.1f}));
    CHECK(near(transform(sensorPose(m), {0, 0, 0.1f}), {0, -0.08f, -0.1f}));
    // Positive Neigung: Punkt vor dem Sensor wandert nach unten.
    m.tiltDownDeg = 30;
    CHECK(transform(sensorPose(m), {0, 0.4f, 0}).y < 0.02f - 0.19f);
    m.tiltDownDeg = 0;
    m.flipped = true;
    CHECK(near(transform(sensorPose(m), {0.1f, 0, 0}), {0.1f, 0.02f, -0.1f}));

    MountConfig d;
    d.type = MountType::Desk;
    d.yMm = -450;
    d.zMm = -350;
    CHECK(near(transform(sensorPose(d), {0.1f, 0.2f, 0}), {0.1f, -0.25f, -0.35f}));
}

static void testMesh() {
    const HandMesh mesh = buildHandMesh();
    std::printf("Handmodell: %zu Punkte, %zu Dreiecke\n", mesh.vertices.size(), mesh.indices.size() / 3);
    CHECK(mesh.vertices.size() > 5000 && mesh.vertices.size() < 60000);

    float minZ = 0;
    int pads = 0;
    for (const HandVertex& v : mesh.vertices) {
        int sum = 0;
        for (int i = 0; i < 4; ++i) {
            sum += v.weights[i];
            CHECK(v.bones[i] < kBones);
        }
        CHECK(sum == 255);
        CHECK(near(length(v.normal), 1, 1e-3f));
        minZ = std::min(minZ, v.position.z);
        CHECK(v.joint >= -1 && v.joint <= 3 && v.occlusion >= 0 && v.occlusion <= 1 && std::fabs(v.pad) <= 6);
        // Der Handrücken zeigt nach oben, und Polster sitzen nur dort.
        if (v.normal.y > 0.9f) CHECK(v.side > 5);
        if (v.normal.y < -0.9f) CHECK(v.side < -5 && v.pad < 0);
        pads += v.pad > 2;
    }
    CHECK(pads > 200);
    CHECK(near(minZ, -0.175f, 0.003f));  // Mittelfinger endet samt Handschuh knapp hinter der Fingerspitze

    // Geschlossene Oberfläche: Volumen positiv, wenn alle Dreiecke nach außen zeigen.
    double volume = 0;
    int inverted = 0;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const HandVertex &a = mesh.vertices[mesh.indices[i]], &b = mesh.vertices[mesh.indices[i + 1]],
                         &c = mesh.vertices[mesh.indices[i + 2]];
        const Vec3 n = cross(b.position - a.position, c.position - a.position);
        volume += dot(a.position, cross(b.position, c.position)) / 6.0;
        if (dot(n, a.normal + b.normal + c.normal) < 0) ++inverted;
    }
    std::printf("Volumen: %.0f cm3, verdrehte Dreiecke: %d\n", volume * 1e6, inverted);
    CHECK(volume * 1e6 > 300 && volume * 1e6 < 900);
    CHECK(inverted < static_cast<int>(mesh.indices.size() / 3 / 200));
}

static void testSkin() {
    Mat34 skin[kBones];
    computeSkin(bindHand(), skin);
    const Vec3 p{-0.03f, 0.01f, -0.09f};
    for (int i = 1; i < kBones; ++i) CHECK(near(transform(skin[i], p), p, 1e-3f));

    // Bewegte rechte Hand: alle Knochen folgen derselben starren Bewegung.
    const Pose move{axisAngle({0.2f, 1, 0.4f}, 0.8f), {0.1f, -0.2f, -0.4f}};
    const Hand moved = transformHand(move, bindHand());
    computeSkin(moved, skin);
    for (int i = 1; i < kBones; ++i) CHECK(near(transform(skin[i], p), transform(move, p), 1e-3f));

    // Linke Hand = Spiegelbild der rechten.
    Hand left = bindHand();
    left.left = true;
    for (auto& f : left.joints)
        for (Vec3& j : f) j.x = -j.x;
    computeSkin(left, skin);
    for (int i = 1; i < kBones; ++i) CHECK(near(transform(skin[i], p), {-p.x, p.y, p.z}, 1e-3f));

    // Entartete Daten (alle Gelenke auf einem Punkt) dürfen keine NaN erzeugen.
    Hand zero;
    computeSkin(zero, skin);
    for (const Mat34& m : skin)
        for (const auto& row : m.m)
            for (float v : row) CHECK(std::isfinite(v));
}

static Vec3 clip(const Mat44& m, Vec3 p) {
    float r[4];
    for (int i = 0; i < 4; ++i) r[i] = m.m[i][0] * p.x + m.m[i][1] * p.y + m.m[i][2] * p.z + m.m[i][3];
    return {r[0] / r[3], r[1] / r[3], r[2] / r[3]};
}

static void testHoloWindow() {
    const Hand hand = transformHand({axisAngle({1, 0, 0}, 0.4f), {0.2f, -0.25f, -0.25f}}, bindHand());
    const Vec3 eyes[2] = {{-0.032f, 0, 0}, {0.032f, 0, 0}};
    HoloWindow w;
    CHECK(w.update(hand, eyes));
    CHECK(!w.update(hand, eyes));  // bleibt danach stehen
    CHECK(w.halfSize > 0.08f && w.halfSize < 0.4f);

    // Die Hand füllt das Bild gut aus, sonst ginge Auflösung verloren.
    float reach = 0;
    for (const Vec3& eye : eyes) {
        Mat44 m;
        CHECK(w.projection(eye, m));
        for (const auto& finger : hand.joints)
            for (const Vec3& j : finger) reach = std::max({reach, std::fabs(clip(m, j).x), std::fabs(clip(m, j).y)});
        // Fensterecken liegen für jedes Auge genau auf den Bildecken ...
        const Vec3 corner = transform(w.pose, {w.halfSize, w.halfSize, 0});
        const Vec3 c = clip(m, corner);
        CHECK(near(c.x, 1, 1e-3f) && near(c.y, 1, 1e-3f) && c.z > 0 && c.z < 1);
        // ... und jeder Punkt dort, wo der Sehstrahl das Fenster schneidet.
        const Vec3 tip = hand.joints[1][4];
        const Vec3 n = rotate(w.pose.q, {0, 0, 1});
        const float t = dot(w.pose.p - eye, n) / dot(tip - eye, n);
        const Vec3 hit = rotate(conjugate(w.pose.q), eye + (tip - eye) * t - w.pose.p);
        const Vec3 s = clip(m, tip);
        CHECK(near(s.x, hit.x / w.halfSize, 1e-3f) && near(s.y, hit.y / w.halfSize, 1e-3f));
        CHECK(std::fabs(s.x) < 1 && std::fabs(s.y) < 1);
    }

    CHECK(reach > 0.7f);

    // Kleine Bewegung: Fenster bleibt. Große Bewegung: Fenster folgt.
    CHECK(!w.update(transformHand({{}, {0.01f, 0.005f, 0}}, hand), eyes));
    CHECK(w.update(transformHand({{}, {-0.4f, 0.1f, 0}}, hand), eyes));

    // Tiefe: näher am Auge = kleinerer Tiefenwert.
    Mat44 m;
    CHECK(w.projection(eyes[0], m));
    const Vec3 n = rotate(w.pose.q, {0, 0, 1});
    CHECK(clip(m, w.pose.p + n * 0.05f).z < clip(m, w.pose.p).z);
    CHECK(!w.projection(w.pose.p - n * 0.2f, m));  // Auge hinter dem Fenster
}

int main() {
    testMath();
    testConfig();
    testMount();
    testMesh();
    testSkin();
    testHoloWindow();
    std::printf(g_failed ? "%d Prüfungen fehlgeschlagen\n" : "Alle Kern-Tests bestanden\n", g_failed);
    return g_failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
