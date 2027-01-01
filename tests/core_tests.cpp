// Prüft den plattformunabhängigen Kern (läuft unter Linux und Windows).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>

#include "core/config.h"
#include "core/grip.h"
#include "core/hand.h"
#include "core/hand_mesh.h"
#include "core/holo_window.h"
#include "core/pad.h"
#include "core/telemetry.h"
#include "core/wheel.h"
#include "test_hands.h"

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

    // Beschriftungen sind freier Text, dürfen die Datei aber nicht durcheinanderbringen.
    Config labels;
    labels.pad.buttons[7].label = "  Öl = heiß # 90 %\nhands_enabled = 0 ";
    labels.pad.buttons[7].color = 3;
    labels.pad.buttons[kPadEnter].label = std::string(39, 'x') + "ü";  // das ü passt nicht mehr ganz hinein
    const Config read = Config::parse(labels.serialize());
    CHECK(read.pad.buttons[7].label == "Öl = heiß # 90 % hands_enabled = 0" && read.pad.buttons[7].color == 3);
    CHECK(read.pad.buttons[kPadEnter].label == std::string(39, 'x') && read.hands.enabled);
    CHECK(read.serialize() == Config::parse(read.serialize()).serialize());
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

static void testTelemetry() {
    const auto memory = test::telemetry("bmwm4gt3", -0.75f, true);
    const TelemetryLayout layout = readTelemetryLayout(memory);
    CHECK(layout.car == 0);
    const CarState state = readCarState(memory, layout);
    CHECK(state.car == 0 && state.driving && near(state.steering, -0.75f));
    CHECK(readTelemetryLayout(test::telemetry("dallarap217", 0, true)).car == 1);
    CHECK(readTelemetryLayout(test::telemetry("porsche992rgt3", 0, true)).car == -1);
    const auto garage = test::telemetry("bmwm4gt3", 0, false);
    CHECK(!readCarState(garage, readTelemetryLayout(garage)).driving);

    // Abgeschnittener oder unsinniger Speicher darf nie über das Ende hinaus gelesen werden.
    for (size_t size = 0; size < memory.size(); size += 7) {
        const std::vector<uint8_t> cut(memory.begin(), memory.begin() + static_cast<long>(size));
        readCarState(cut, readTelemetryLayout(cut));
        readCarState(cut, layout);
    }
    for (size_t at = 0; at < 80; ++at) {
        for (const uint8_t value : {uint8_t{0x7F}, uint8_t{0x80}, uint8_t{0xFF}}) {
            auto broken = memory;
            broken[at] = value;
            readCarState(broken, readTelemetryLayout(broken));
        }
    }
}

static void testWheel() {
    WheelPlacement w;
    w.xMm = 10;
    w.yMm = -250;
    w.zMm = -500;
    w.tiltDeg = 0;
    // Nach links eingeschlagen: Die rechte Seite wandert nach oben.
    CHECK(near(transform(wheelPose(w, kPi / 2), {0.1f, 0, 0}), {0.01f, -0.15f, -0.5f}));
    // Neigung: Die Oberkante entfernt sich vom Fahrer.
    w.tiltDeg = 30;
    CHECK(transform(wheelPose(w, 0), {0, 0.1f, 0}).z < -0.5f - 0.04f);

    for (int car = 0; car < kCars; ++car) {
        const WheelShape& shape = wheelShape(car);
        CHECK(carFromPath(shape.carPath) == car);
        const WheelMesh mesh = buildWheelMesh(shape);
        float width = 0;
        for (const WheelVertex& v : mesh.vertices) {
            CHECK(near(length(v.normal), 1, 1e-3f));
            width = std::max(width, std::fabs(v.position.x) * 2);
        }
        for (const uint32_t i : mesh.indices) CHECK(i < mesh.vertices.size());
        CHECK(width > 0.27f && width < 0.32f);
        int inverted = 0;
        for (size_t i = 0; i < mesh.indices.size(); i += 3) {
            const WheelVertex &a = mesh.vertices[mesh.indices[i]], &b = mesh.vertices[mesh.indices[i + 1]],
                              &c = mesh.vertices[mesh.indices[i + 2]];
            const Vec3 n = cross(b.position - a.position, c.position - a.position);
            if (length(n) > 1e-9f && dot(n, a.normal + b.normal + c.normal) < 0) ++inverted;
        }
        CHECK(inverted == 0);
    }
}

// Kleinster Abstand zwischen Handschuh und Griff entlang eines Fingers.
static float gap(const WheelShape& shape, const Hand& h, int f) {
    float least = 1e9f;
    for (int b = 1; b < kFingerBones; ++b) {
        for (float t = 0.1f; t <= 1.01f; t += 0.1f) {
            const Vec3 p = lerp(h.joints[f][b], h.joints[f][b + 1], t);
            for (const WheelTube& tube : shape.tubes) {
                for (size_t i = 1; tube.grip && i < tube.path.size(); ++i) {
                    const Vec3 a = tube.path[i - 1], ab = tube.path[i] - a;
                    const Vec3 to = p - a - ab * clampf(dot(p - a, ab) / dot(ab, ab), 0, 1);
                    least = std::min(least, length(to) - tube.radius - h.radius[f][b] - 0.0018f);
                }
            }
        }
    }
    return least;
}

static bool same(const Hand& a, const Hand& b, float eps) {
    bool ok = near(a.wrist, b.wrist, eps) && near(a.palm, b.palm, eps) && near(a.elbow, b.elbow, eps);
    for (int f = 0; f < kFingers; ++f)
        for (int j = 0; j < kFingerJoints; ++j) ok = ok && near(a.joints[f][j], b.joints[f][j], eps);
    return ok;
}

static void testGrip() {
    constexpr float kFrame = 1 / 90.0f;
    const auto hold = [](WheelGrip& grip, const Hand& h, const WheelShape& shape, const Pose& wheel, int frames) {
        Hand out;
        for (int i = 0; i < frames; ++i) out = grip.apply(h, shape, wheel, 1, kFrame);
        return out;
    };
    for (int car = 0; car < kCars; ++car) {
        const WheelShape& shape = wheelShape(car);
        for (const bool left : {false, true}) {
            for (const Vec3 error : {Vec3{}, Vec3{0.03f, 0.02f, -0.02f}, Vec3{-0.02f, -0.03f, 0.04f}}) {
                const Hand seen = test::handAtWheel(test::curled(-0.62f, -0.25f), left, car, error);
                WheelGrip grip;
                const Hand held = hold(grip, seen, shape, {}, 60);
                CHECK(grip.holding());
                for (int f = 0; f < kFingers; ++f) {
                    const float g = gap(shape, held, f);
                    if (f > 0) CHECK(g < 0.003f);  // liegt auf ...
                    CHECK(g > -0.0025f);           // ... und steckt nicht im Griff
                    for (int b = 0; b < kFingerBones; ++b) {
                        CHECK(near(length(held.joints[f][b + 1] - held.joints[f][b]),
                                   length(seen.joints[f][b + 1] - seen.joints[f][b]), 1e-4f));
                    }
                }
                // Die Hand bleibt am Griff, wenn sie sich mit dem Lenkrad dreht, egal wo es steht.
                const Pose turned = wheelPose(WheelPlacement{}, 1.2f);
                const Hand after = hold(grip, transformHand(turned, seen), shape, turned, 5);
                CHECK(same(after, transformHand(turned, held), 2e-3f));
                // Loslassen: Nach kurzer Zeit zählt wieder nur die Messung, und zwar ohne Sprung.
                const Hand open = test::handAtWheel(test::curled(-0.1f, -0.1f), left, car, error);
                const Hand first = hold(grip, open, shape, {}, 1);
                CHECK(!grip.holding() && !same(first, open, 1e-3f));
                CHECK(same(hold(grip, open, shape, {}, 30), open, 1e-6f));
            }
        }
        // Eine Faust fern vom Lenkrad und eine flache Hand davor bleiben unverändert.
        WheelGrip grip;
        const Hand far = test::handAtWheel(test::curled(-0.62f, -0.25f), false, car, {0.15f, 0, 0.1f});
        CHECK(same(hold(grip, far, shape, {}, 30), far, 1e-6f) && !grip.holding());
        const Hand flat = test::handAtWheel(bindHand(), false, car, {});
        CHECK(same(hold(grip, flat, shape, {}, 30), flat, 1e-6f) && !grip.holding());
        // Gestreckter Zeigefinger an der Schaltwippe bleibt gestreckt, die anderen greifen.
        Hand paddle = test::curled(-0.62f, -0.25f);
        for (int j = 2; j < kFingerJoints; ++j) paddle.joints[1][j] = bindHand().joints[1][j];
        const Hand shift = hold(grip, test::handAtWheel(paddle, false, car, {}), shape, {}, 60);
        CHECK(near(length(shift.joints[1][4] - shift.joints[1][1]), length(paddle.joints[1][4] - paddle.joints[1][1]), 1e-3f));
        CHECK(gap(shape, shift, 3) < 0.003f);
    }
    // Entartete Daten dürfen keine NaN erzeugen.
    WheelGrip grip;
    const Hand odd = hold(grip, Hand{}, wheelShape(0), {}, 3);
    CHECK(std::isfinite(odd.palm.x) && std::isfinite(odd.joints[1][4].x));
}

static void testPad() {
    // Alle Tasten liegen im Gehäuse und überdecken sich nicht.
    const auto keys = padKeys();
    float area = 0;
    for (size_t i = 0; i < keys.size(); ++i) {
        const PadKey& a = keys[i];
        area += a.width * a.height;
        CHECK(std::fabs(a.x) + a.width / 2 < kPadWidth / 2 - kPadMargin + 0.01f);
        CHECK(std::fabs(a.y) + a.height / 2 < kPadHeight / 2 - kPadMargin + 0.01f);
        for (size_t j = 0; j < i; ++j) {
            const PadKey& b = keys[j];
            CHECK(std::fabs(a.x - b.x) > (a.width + b.width) / 2 - 0.01f || std::fabs(a.y - b.y) > (a.height + b.height) / 2 - 0.01f);
        }
    }
    CHECK(near(area, 20 * kPadPitch * kPadPitch, 1));

    PadPlacement flat;
    flat.tiltDeg = 90;  // liegt auf dem Tisch: Tasten zeigen nach oben, die Num-Reihe vom Fahrer weg
    CHECK(near(rotate(padPose(flat).q, {0, 0, 1}), {0, 1, 0}, 1e-5f) && near(rotate(padPose(flat).q, {0, 1, 0}), {0, 0, -1}, 1e-5f));

    // Ausrichten durch Antippen: verschiedene echte Lagen, Messfehler von einigen Millimetern.
    const auto tip = [](const PadPlacement& real, int key, Vec3 error) {
        return padKeyPoint(real, key) + rotate(padPose(real).q, {0, 0, 0.009f}) + error;
    };
    const auto distance = [](const PadPlacement& a, const PadPlacement& b) {
        float worst = 0;
        for (int k = 0; k < kPadKeys; ++k) worst = std::max(worst, length(padKeyPoint(a, k) - padKeyPoint(b, k)));
        return worst;
    };
    const float poses[][6] = {{300, -350, -400, 90, 0, 0}, {250, -300, -450, 30, -35, 10}, {-350, -400, -300, 100, 15, -40},
                              {280, -330, -430, 55, 0, 0}, {400, -200, -350, 10, -60, 5}, {150, -500, -300, 80, 0, 170}};
    for (const auto& pose : poses) {
        PadPlacement real;
        real.xMm = pose[0], real.yMm = pose[1], real.zMm = pose[2];
        real.tiltDeg = pose[3], real.leanDeg = pose[4], real.turnDeg = pose[5];

        // Eine einzige Taste: sitzt genau, die Ausrichtung bleibt.
        const PadTap one[] = {{5, tip(real, 5, {})}};
        const PadPlacement moved = fitPad({}, one);
        CHECK(near(moved.tiltDeg, PadPlacement{}.tiltDeg, 0.01f) && near(moved.leanDeg, 0, 0.01f) && near(moved.turnDeg, 0, 0.01f));
        CHECK(near(tip(moved, 5, {}), one[0].tip, 1e-4f));

        // Wie im Programm: Nach jedem Druck wird mit allen bisherigen neu gerechnet.
        for (const float noise : {0.0f, 0.004f}) {
            std::vector<PadTap> taps;
            PadPlacement fitted;
            int n = 0;
            for (const int key : {7, 9, 3, 1, 5, 0, kPadPlus, 8, 2}) {
                const float s = noise * ((n % 2) ? 1.0f : -1.0f), t = noise * ((n / 2 % 2) ? 1.0f : -1.0f);
                taps.push_back({key, tip(real, key, {s, t, -s * 0.5f})});
                fitted = fitPad(fitted, taps);
                ++n;
            }
            for (int i = 0; i < 15 && noise == 0; ++i) fitted = fitPad(fitted, taps);
            const float off = distance(fitted, real);
            if (off > (noise > 0 ? 0.012f : 0.001f)) std::printf("Lage %.0f/%.0f/%.0f, Fehler %.4f: %.4f m\n", pose[3], pose[4], pose[5], noise, off);
            CHECK(off < (noise > 0 ? 0.012f : 0.001f));
        }
    }
    // Entartete Daten: dieselbe Stelle für zwei Tasten.
    const PadTap same[] = {{7, {0.1f, 0.1f, 0.1f}}, {3, {0.1f, 0.1f, 0.1f}}};
    const PadPlacement odd = fitPad({}, same);
    CHECK(std::isfinite(odd.xMm + odd.yMm + odd.zMm + odd.tiltDeg + odd.leanDeg + odd.turnDeg));
}

static void testPadFunctions() {
    // Nach jedem Schritt muss gelten: jede Funktion hat genau einen Weg zu iRacing, keine zwei denselben.
    const auto valid = [](const PadConfig& pad) {
        std::set<int> seen;
        for (int i = 0; i < kPadSlots; ++i) {
            const PadButton& b = pad.buttons[i];
            const bool used = padUsed(pad, i);
            if (b.command) {
                if (b.signal) return false;
            } else if (used && !b.signal) {
                return false;
            }
            if (b.signal == padOwnSignal(kPadNumLock) && (i != kPadNumLock || used)) return false;
            if (padNeedsBinding(b) && !seen.insert(b.signal).second) return false;
        }
        Config c;
        c.pad = pad;
        return Config::parse(c.serialize()).serialize() == c.serialize();
    };
    const auto find = [](const char* label) {
        for (const PadFunction& f : padCatalog()) {
            if (!std::strcmp(f.label, label)) return f;
        }
        CHECK(!"Funktion fehlt");
        return padCatalog()[0];
    };

    PadConfig pad;
    CHECK(valid(pad));
    for (int k = 0; k < kPadKeys; ++k) CHECK(!padUsed(pad, k) && !padReplaced(pad, k));

    // Auf einer leeren Taste braucht eine neue Funktion keinen Tastentausch.
    const PadFunction tc = find("TC +"), abs = find("ABS +"), limiter = find("Pit Limiter");
    CHECK(placePad(pad, 4, tc) && placePad(pad, 5, abs) && valid(pad));
    CHECK(!padReplaced(pad, 4) && !padReplaced(pad, 5) && padNeedsBinding(pad.buttons[4]));
    // Tauschen: Beide nehmen ihr Signal mit, zurück ist alles wie vorher.
    swapPad(pad, 4, 5);
    CHECK(valid(pad) && pad.buttons[5].label == "TC +" && pad.buttons[5].signal == padOwnSignal(4) && padReplaced(pad, 5));
    CHECK(pad.buttons[4].signal == padOwnSignal(5) && !padReplaced(pad, 6));
    swapPad(pad, 4, 5);
    CHECK(valid(pad) && !padReplaced(pad, 4) && !padReplaced(pad, 5));
    // Neue Funktion auf belegter Taste: Die alte wandert samt Signal in die Ablage und wieder zurück.
    CHECK(placePad(pad, 4, limiter) && valid(pad));
    CHECK(pad.buttons[kPadKeys].label == "TC +" && pad.buttons[kPadKeys].signal == padOwnSignal(4));
    CHECK(pad.buttons[4].signal != padOwnSignal(4) && padNeedsBinding(pad.buttons[4]));
    const int limiterSignal = pad.buttons[4].signal;
    CHECK(limiterSignal == padOwnSignal(kPadDivide) && pad.buttons[kPadDivide].signal == 0 && padReplaced(pad, kPadDivide));
    CHECK(placePad(pad, 4, tc) && valid(pad) && !padReplaced(pad, 4));
    CHECK(pad.buttons[kPadKeys].label == "Pit Limiter" && pad.buttons[kPadKeys].signal == limiterSignal);
    // Werkstaste und Befehl
    CHECK(placePad(pad, 8, find("Abstand")) && pad.buttons[8].signal == 0x72 && !padNeedsBinding(pad.buttons[8]));
    CHECK(placePad(pad, 9, find("Alle Reifen")) && padReplaced(pad, 9) && !padNeedsBinding(pad.buttons[9]) && valid(pad));
    // Löschen gibt die Taste wieder frei.
    clearPad(pad, 8);
    clearPad(pad, 9);
    CHECK(valid(pad) && !padUsed(pad, 8) && !padReplaced(pad, 8) && !padReplaced(pad, 9));
    // Die Num-Taste schaltet die Lampe nur, solange keine Funktion auf ihr liegt.
    swapPad(pad, 5, kPadNumLock);
    CHECK(valid(pad) && pad.buttons[kPadNumLock].signal == padOwnSignal(5) && pad.buttons[5].signal == 0);
    swapPad(pad, 5, kPadNumLock);
    CHECK(valid(pad) && !padReplaced(pad, 5) && !padReplaced(pad, kPadNumLock));
    // Einstellungen aus 0.4.0 kennen noch keine Signale.
    const Config old = Config::parse("pad_7_label = Licht\npad_7_color = 2\n");
    CHECK(old.pad.buttons[7].label == "Licht" && !padReplaced(old.pad, 7) && valid(old.pad));

    // Alles voll: Jede Funktion behält ihren Weg, und die nächste wird abgelehnt statt verdrängt.
    PadConfig full;
    std::vector<std::string> names;
    for (int i = 0; i < kPadSlots; ++i) names.push_back("F" + std::to_string(i));
    for (int i = 0; i < kPadSlots; ++i) {
        CHECK(placePad(full, i % kPadKeys, {"", names[static_cast<size_t>(i)].c_str(), "", 0, 0, 0}) && valid(full));
        // F13 und höher erst, wenn alle 16 Tasten vergeben sind.
        const bool high = std::any_of(std::begin(full.buttons), std::end(full.buttons), [](const PadButton& b) { return b.signal >= 0x7C && b.signal <= 0x87; });
        CHECK(high == (i >= kPadKeys - 1));
    }
    const std::string before = [&] { Config c; c.pad = full; return c.serialize(); }();
    CHECK(!placePad(full, 3, limiter));
    CHECK(before == [&] { Config c; c.pad = full; return c.serialize(); }());

    // Zufällige Bedienung: Tauschen allein ändert nie, was eine Funktion an iRacing schickt.
    std::srand(7);
    PadConfig random;
    for (int step = 0; step < 4000; ++step) {
        const int a = std::rand() % kPadSlots, b = std::rand() % kPadSlots, action = std::rand() % 10;
        std::map<std::string, int> signals;
        for (const PadButton& x : random.buttons) if (!x.label.empty()) signals[x.label] = x.signal;
        if (action < 6) {
            swapPad(random, a, b);
        } else if (action < 9) {
            placePad(random, a, padCatalog()[static_cast<size_t>(std::rand()) % padCatalog().size()]);
        } else {
            signals.erase(random.buttons[a].label);
            clearPad(random, a);
        }
        bool kept = valid(random);
        for (const auto& [label, signal] : signals) {
            kept = kept && std::any_of(std::begin(random.buttons), std::end(random.buttons),
                                       [&](const PadButton& x) { return x.label == label && x.signal == signal; });
        }
        CHECK(kept);
        if (!kept) break;
    }
    std::set<std::string> labels;
    for (const PadFunction& f : padCatalog()) CHECK(labels.insert(f.label).second && std::strlen(f.label) <= kPadLabelBytes);

    // Befehle hängen vom gegenwärtigen Boxenauftrag ab, den die Telemetrie meldet.
    const auto memory = test::telemetry("bmwm4gt3", 0, true, 0x10 | 0x05, 42.4f);
    const PitState pit = readPitState(memory, readTelemetryLayout(memory));
    CHECK(pit.services == 0x15 && near(pit.fuelLiters, 42.4f, 1e-4f));
    const auto text = [](int command, const PitState& state) {
        std::string out;
        for (const SimMessage& m : padMessages(command, state)) {
            out += std::to_string(m.type) + "/" + std::to_string(m.mode) + "/" + std::to_string(m.value) + " ";
        }
        return out;
    };
    CHECK(text(kPadFuel, pit) == "9/11/0 " && text(kPadFuel, {}) == "9/2/0 ");
    CHECK(text(kPadFuelMore, pit) == "9/2/47 " && text(kPadFuelLess, {}) == "9/2/1 ");
    CHECK(text(kPadTires, pit) == "9/3/0 9/4/0 9/5/0 9/6/0 " && text(kPadTires, {0x0F, 0}) == "9/7/0 ");
    CHECK(text(kPadTiresLeft, pit) == "9/7/0 " && text(kPadTiresLeft, {0x0F, 0}) == "9/7/0 9/4/0 9/6/0 ");
    CHECK(text(kPadTiresRight, pit) == "9/4/0 9/6/0 " && text(kPadClearPit, pit) == "9/0/0 ");
    CHECK(text(kPadWindshield, {0x20, 0}) == "9/9/0 " && text(kPadFastRepair, {}) == "9/8/0 ");
    CHECK(text(kPadChat + 15, {}) == "8/0/15 " && text(0, pit).empty() && text(99, pit).empty());
    CHECK(readPitState({}, {}).services == 0);
}

int main() {
    testMath();
    testConfig();
    testMount();
    testMesh();
    testSkin();
    testHoloWindow();
    testTelemetry();
    testWheel();
    testGrip();
    testPad();
    testPadFunctions();
    std::printf(g_failed ? "%d Prüfungen fehlgeschlagen\n" : "Alle Kern-Tests bestanden\n", g_failed);
    return g_failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
