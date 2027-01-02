// Prüft den plattformunabhängigen Kern (läuft unter Linux und Windows).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>

#include "core/calibration.h"
#include "core/config.h"
#include "core/grip.h"
#include "core/hand.h"
#include "core/hand_mesh.h"
#include "core/hand_steady.h"
#include "core/ini.h"
#include "core/holo_window.h"
#include "core/light.h"
#include "core/pad.h"
#include "core/resolution.h"
#include "core/road_shake.h"
#include "core/shadow.h"
#include "core/telemetry.h"
#include "core/wheel.h"
#include "core/wheel_finder.h"
#include "core/zero_key.h"
#include "depth_scene.h"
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
    CHECK(!Config::parse("real_wheel_known = 1\nreal_wheel_y_mm = 300\n").wheel.real.known && Config::parse("real_wheel_known = 1\nreal_wheel_y_mm = -300\n").wheel.real.known);
    CHECK(Config::parse("").layerMode == LayerMode::Full && Config::parse("layer_mode = 1\n").layerMode == LayerMode::Careful);
    CHECK(Config::parse(Config::parse("layer_mode = 2\n").serialize()).layerMode == LayerMode::PassThrough);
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
    CHECK(volume * 1e6 > 900 && volume * 1e6 < 1600);  // Hand und Unterarm samt Ärmel
    CHECK(inverted < static_cast<int>(mesh.indices.size() / 3 / 200));
}

static Vec3 clip(const Mat44& m, Vec3 p) {
    float r[4];
    for (int i = 0; i < 4; ++i) r[i] = m.m[i][0] * p.x + m.m[i][1] * p.y + m.m[i][2] * p.z + m.m[i][3];
    return {r[0] / r[3], r[1] / r[3], r[2] / r[3]};
}

static void testForearm() {
    // Der Ärmel folgt dem gemessenen Ellbogen, auch gestreckt und gespiegelt; die Stulpe behält ihre Maße.
    for (const float len : {0.21f, 0.26f, 0.32f}) {
        for (const bool left : {false, true}) {
            Hand hand = bindHand();
            hand.elbow = Vec3{0.05f, -0.03f, 0.25f} * (len / length(Vec3{0.05f, -0.03f, 0.25f}));
            if (left) hand = mirroredHand(hand);
            hand = transformHand({axisAngle({0.3f, 1, 0.1f}, 0.7f), {0.1f, -0.3f, -0.4f}}, hand);
            Mat34 skin[kBones];
            computeSkin(hand, skin);
            CHECK(near(transform(skin[kElbowBone], {0, 0, kElbow * 0.001f}), hand.elbow, 1e-3f));
            CHECK(near(transform(skin[kArmBone], {0, 0, 0}), hand.wrist, 1e-3f));
            CHECK(near(sleevePoint(hand, kElbow), hand.elbow, 1e-3f));
            CHECK(near(length(sleevePoint(hand, kCuffEnd) - hand.wrist), kCuffEnd * 0.001f, 1e-3f));
            // Das Fenster liegt längs des Arms und fasst ihn ganz, aus beiden Augen gesehen.
            const Vec3 eyes[2] = {{-0.032f, 0, 0}, {0.032f, 0, 0}};
            HoloWindow w;
            CHECK(w.update(hand, eyes, true) && !w.update(hand, eyes, true) && w.aspect == 2);
            for (const Vec3& eye : eyes) {
                Mat44 m;
                CHECK(w.projection(eye, m));
                for (const float z : {0.0f, 100.0f, 200.0f, sleeveRange(true).end}) {
                    const Vec3 c = clip(m, sleevePoint(hand, z));
                    CHECK(std::fabs(c.x) < 1 && std::fabs(c.y) < 1);
                }
                for (const auto& finger : hand.joints)
                    for (const Vec3& j : finger) CHECK(std::fabs(clip(m, j).x) < 1 && std::fabs(clip(m, j).y) < 1);
            }
            CHECK(w.update(hand, eyes, false) && w.aspect == 1);  // umgeschaltet
        }
    }
    // Ohne brauchbaren Ellbogen gilt eine übliche Länge.
    Hand odd = bindHand();
    odd.elbow = odd.wrist;
    CHECK(near(length(sleevePoint(odd, kElbow) - odd.wrist), kElbow * 0.001f, 1e-3f));
}

static void testShadow() {
    // Sonne: kräftig und scharf. Bedeckt: weich und schwach. Nacht: kaum etwas.
    const ShadowLight sunny = shadowLight(sceneLight(radians(35), 0, 0, 0, 0, true)), open = shadowLight(sceneLight(radians(35), 0, 0, 0, 0, false));
    const ShadowLight cloudy = shadowLight(sceneLight(radians(35), 0, 0, 3, 0.5f, true)), night = shadowLight(sceneLight(radians(-30), 0, 0, 0, 0, true));
    CHECK(sunny.strength > 0.5f && sunny.strength < 0.8f && cloudy.strength > 0.1f && cloudy.strength < 0.35f && night.strength < 0.05f);
    CHECK(open.spread < sunny.spread && sunny.spread < cloudy.spread);
    CHECK(near(length(sunny.direction), 1, 1e-3f) && dot(sunny.direction, {0, 0.57f, -0.82f}) > 0.95f && cloudy.direction.y > 0.8f);

    Hand hands[2] = {transformHand({axisAngle({1, 0, 0}, 0.5f), {0.18f, -0.3f, -0.45f}}, bindHand()), {}};
    hands[1] = mirroredHand(hands[0]);
    for (const Vec3 sun : {Vec3{0, 1, 0}, Vec3{0, 0, 1}, Vec3{-1, 0.1f, 0}, sunny.direction}) {
        const LightView view = lightView(hands, sun, true);
        const Mat44 m = view.projection();
        for (const Hand& hand : hands) {
            for (const Vec3 p : {hand.joints[1][4], hand.joints[0][4], hand.wrist, hand.elbow}) {
                const Vec3 c = clip(m, p);
                CHECK(std::fabs(c.x) < 1 && std::fabs(c.y) < 1 && c.z > 0 && c.z < 1);
                CHECK(clip(m, p + view.toLight * 0.02f).z < c.z);  // näher an der Sonne = kleiner
            }
        }
        CHECK(near(cross(view.x, view.y), view.toLight, 1e-3f) && view.half < 0.6f);
    }
    // Im Fenster liegt auch, worauf der Schatten fällt.
    const Vec3 eyes[2] = {{-0.032f, 0, 0}, {0.032f, 0, 0}};
    HoloWindow w;
    CHECK(updateShadowWindow(w, hands, sunny, true, eyes) && !updateShadowWindow(w, hands, sunny, true, eyes));
    Mat44 m;
    CHECK(w.projection(eyes[0], m) && w.aspect == kShadowAspect);
    for (const Hand& hand : hands) {
        const Vec3 c = clip(m, hand.palm - sunny.direction * 0.15f);
        CHECK(std::fabs(c.x) < 1 && std::fabs(c.y) < 1);
    }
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
    const auto memory = test::telemetry("bmwm4gt3", -0.75f, true, 0, 0, 4);
    const TelemetryLayout layout = readTelemetryLayout(memory);
    CHECK(layout.car == "bmwm4gt3");
    const CarState state = readCarState(memory, layout);
    CHECK(state.car == "bmwm4gt3" && state.driving && near(state.steering, -0.75f));
    CHECK(readTelemetryLayout(test::telemetry("dallarap217", 0, true)).car == "dallarap217");
    CHECK(readTelemetryLayout(test::telemetry("porsche992rgt3", 0, true)).car == "porsche992rgt3");
    CHECK(!state.scene.known);
    const auto sunny = test::telemetry("bmwm4gt3", 0, true, 0, 0, 1, {{"SolarAltitude", 0.5f}, {"YawNorth", 1.5f}, {"Skies", 2.0f}, {"Speed", 33.0f}},
                                       "   SuitDesignStr: 3,ff0000,00ff00,0000ff\n");
    const CarState outside = readCarState(sunny, readTelemetryLayout(sunny));
    CHECK(outside.scene.known && near(outside.scene.sunAltitude, 0.5f) && near(outside.scene.heading, 1.5f) && outside.scene.skies == 2);
    CHECK(near(outside.speed, 33) && outside.scene.sunAzimuth == 0);
    const std::string described = describeTelemetry(sunny);
    CHECK(described.find("SuitDesignStr: 3,ff0000") != std::string::npos && described.find("SolarAltitude | Typ 4 x 1") != std::string::npos);
    CHECK(described.find("UserName") == std::string::npos);
    const auto garage = test::telemetry("bmwm4gt3", 0, false);
    CHECK(!readCarState(garage, readTelemetryLayout(garage)).driving);

    // Abgeschnittener oder unsinniger Speicher darf nie über das Ende hinaus gelesen werden.
    for (size_t size = 0; size < memory.size(); size += 7) {
        const std::vector<uint8_t> cut(memory.begin(), memory.begin() + static_cast<long>(size));
        readCarState(cut, readTelemetryLayout(cut));
        readCarState(cut, layout);
        describeTelemetry(cut);
    }
    for (size_t at = 0; at < 80; ++at) {
        for (const uint8_t value : {uint8_t{0x7F}, uint8_t{0x80}, uint8_t{0xFF}}) {
            auto broken = memory;
            broken[at] = value;
            readCarState(broken, readTelemetryLayout(broken));
            describeTelemetry(broken);
        }
    }
}

// Fahrt zum Kalibrieren: Lenkrad und Sensor stehen woanders, als die Einstellungen sagen.
struct Ride {
    RealWheel wheel = test::rigWheel();
    MountConfig mount = test::rigMount();
    float direction = 1, noise = 0.004f, lag = 0.03f;
    bool looks = true;
    Vec3 places[2] = {{-0.19f, 0.01f, 0}, {0.185f, 0.02f, 0}};  // Knöchel im Bezugssystem des Lenkrads

    SteerSample at(float t, uint32_t grip = 1) const {
        const auto random = [this] { return noise * (static_cast<float>(std::rand() % 2001) / 1000 - 1) * 1.7f; };
        const auto turn = [](float time) { return test::steeringAt(time); };
        SteerSample s;
        s.seconds = t;
        s.steering = direction * turn(t - lag);
        if (looks) s.head = test::lookingHead(t);
        const Pose sensor = mount.type == MountType::Headset ? s.head * sensorPose(mount) : sensorPose(mount);
        const Pose turned = realWheelPose(wheel) * Pose{axisAngle({0, 0, 1}, turn(t)), {}};
        for (int side = 0; side < 2; ++side) {
            s.hands[side] = {grip, transform(inverse(sensor), transform(turned, places[side])) + Vec3{random(), random(), random()}};
        }
        return s;
    }
    std::vector<SteerSample> drive(float seconds) const {
        std::vector<SteerSample> all;
        for (float t = 0; t < seconds; t += 0.05f) all.push_back(at(t));
        return all;
    }
};

static float away(const RealWheel& a, const RealWheel& b) {
    return length(Vec3{a.xMm - b.xMm, a.yMm - b.yMm, a.zMm - b.zMm});
}

static void testUpright() {
    const Quat seat = axisAngle({0, 1, 0}, 1.2f) * axisAngle({1, 0, 0}, 0.1f) * axisAngle({0, 0, 1}, 0.05f);
    for (const float roll : {0.0f, 90.0f, 180.0f, -90.0f}) {
        const Quat q = upright(seat * axisAngle({0, 0, 1}, radians(roll)));
        CHECK(near(rotate(q, {0, 1, 0}), rotate(seat, {0, 1, 0})) && near(rotate(q, {0, 0, -1}), rotate(seat, {0, 0, -1})));
    }
}

static void testCalibration() {
    std::srand(7);
    Ride ride;
    CHECK(away(realWheelFrom(realWheelPose(ride.wheel)), ride.wheel) < 0.01f);
    CHECK(near(realWheelFrom(realWheelPose(ride.wheel)).yawDeg, -4, 1e-3f) && near(realWheelFrom(realWheelPose(ride.wheel)).tiltDeg, 28, 1e-3f));

    // Sensor an der Brille, 3 cm und einige Grad neben der Einstellung: beides wird gefunden.
    const MountConfig set;
    auto samples = ride.drive(18);
    auto found = calibrate(samples, set, nullptr, {true, true, false});
    CHECK(found && !found->steeringReversed && found->mountFound && found->mount.type == MountType::Headset);
    if (found) {
        std::printf("Kalibrierung: Lenkrad %.1f mm, %.1f/%.1f°, Sensor %.0f %.0f %.0f mm %.1f %.1f %.1f° daneben, Rest %.1f mm, Unsicherheit %.1f mm %.1f°\n",
                    away(found->wheel, ride.wheel), found->wheel.tiltDeg - 28, found->wheel.yawDeg + 4, found->mount.xMm - 12,
                    found->mount.yMm + 25, found->mount.zMm + 80, found->mount.tiltDownDeg - 9, found->mount.yawDeg + 4,
                    found->mount.rollDeg - 3, found->errorMm, found->wheelSigmaMm, found->wheelSigmaDeg);
        CHECK(away(found->wheel, ride.wheel) < 15 && std::fabs(found->wheel.tiltDeg - 28) < 2 && std::fabs(found->wheel.yawDeg + 4) < 2);
        CHECK(std::fabs(found->mount.tiltDownDeg - 9) < 2 && std::fabs(found->mount.yawDeg + 4) < 2 && std::fabs(found->mount.rollDeg - 3) < 2);
    }
    // Andersherum montiert und iRacing zählt den Lenkwinkel umgekehrt.
    ride.mount.flipped = true;
    ride.direction = -1;
    samples = ride.drive(18);
    found = calibrate(samples, set, nullptr, {true, true, false});
    CHECK(found && found->mount.flipped && found->steeringReversed && away(found->wheel, ride.wheel) < 15);
    // Sensor am Rig, eingestellt war die Brille.
    Ride desk = ride;
    desk.direction = 1;
    desk.mount = {};
    desk.mount.type = MountType::Desk;
    desk.mount.yMm = -450, desk.mount.zMm = -350;
    found = calibrate(desk.drive(18), set, nullptr, {true, true, false});
    CHECK(found && found->mount.type == MountType::Desk && !found->mount.flipped && away(found->wheel, desk.wheel) < 10);
    // Ohne Kopfbewegung bleibt der Sitz offen, aber die Hände kommen trotzdem ans Lenkrad.
    ride.mount.flipped = false;
    ride.direction = 1;
    ride.looks = false;
    samples = ride.drive(12);
    found = calibrate(samples, set, nullptr, {true, true, false});
    CHECK(found && !found->mountFound);
    if (found) {
        const Pose shown = inverse(realWheelPose(found->wheel)) * sensorPose(found->mount);
        CHECK(length(transform(shown, samples[0].hands[1].point) - rotate(axisAngle({0, 0, 1}, samples[0].steering), ride.places[1])) < 0.02f);
    }
    // Wer nicht lenkt, verrät nichts.
    Ride still = ride;
    std::vector<SteerSample> parked(200, still.at(0));
    CHECK(!calibrate(parked, set, nullptr, {true, true, false}));

    // Ganzer Ablauf: anbieten, zugreifen, lenken, umsehen, fertig. Dann zentriert der Fahrer neu.
    ride.looks = true;
    Config config;
    config.pad.place.xMm = 300;
    Calibrator guide;
    guide.start(0);
    Calibrator::Result result;
    float t = 0;
    std::set<Hint> seen;
    for (; t < 60 && !result.finished; t += 0.05f) {
        guide.add(ride.at(t));
        seen.insert(guide.hint());
        if (static_cast<int>(t / 0.05f) % 5 == 0) result = guide.update(config, 0, t);
    }
    CHECK(result.finished && result.aligned && result.changed && config.wheel.real.known && config.wheel.cars[0].enabled);
    CHECK(seen.count(Hint::Steer) && seen.count(Hint::Look) && guide.hint() == Hint::Done);
    std::printf("Ablauf: fertig nach %.0f s, Lenkrad %.1f mm daneben\n", t, away(config.wheel.real, ride.wheel));
    CHECK(away(config.wheel.real, ride.wheel) < 15);
    CHECK(near(config.wheel.cars[0].xMm, config.wheel.real.xMm, 0.01f));
    const auto straight = handCorrection(config.wheel, 0);
    CHECK(straight && length(straight->p) < 0.1f && !handCorrection(config.wheel, 1) && !handCorrection(config.wheel, -1));
    config.wheel.cars[0].yMm += 60;
    const auto raised = handCorrection(config.wheel, 0);
    CHECK(raised && near(transform(*raised, realWheelPose(config.wheel.real).p), wheelPose(config.wheel.cars[0], 0).p));
    config.wheel.cars[0].yMm += 600;
    CHECK(!handCorrection(config.wheel, 0));

    // Neu zentriert: Alles Echte wandert gemeinsam, der Abstand vom Nummernpad zum Lenkrad bleibt.
    const Pose change{axisAngle({0, 1, 0}, 0.1f), {0.03f, 0.02f, -0.05f}};
    const auto between = [&] { return length(padPose(config.pad.place).p - realWheelPose(config.wheel.real).p); };
    const float apart = between();
    guide.recentered(change, config);
    CHECK(near(between(), apart, 1e-3f));
    Ride moved = ride;
    moved.wheel = realWheelFrom(change * realWheelPose(ride.wheel));
    CHECK(away(config.wheel.real, moved.wheel) < 20);
    // Auch ohne Meldung findet es die neue Lage beim Fahren selbst.
    moved.wheel.xMm += 40;
    bool followed = false;
    for (const float end = t + 40; t < end; t += 0.05f) {
        guide.add(moved.at(t, 5));
        if (static_cast<int>(t / 0.05f) % 5 == 0) followed |= guide.update(config, 0, t).changed;
    }
    std::printf("Nachgeführt: %.1f mm daneben\n", away(config.wheel.real, moved.wheel));
    CHECK(followed && away(config.wheel.real, moved.wheel) < 15 && guide.hint() == Hint::None);

    // Der Sensor verliert beim Lenken ständig eine Hand, mal die eine, mal die andere, selten sind beide zu sehen.
    Config patchy;
    Calibrator patient;
    patient.start(0, true);
    result = {};
    uint32_t grips[2] = {1, 1};
    int both = 0;
    for (t = 0; t < 120 && !result.finished; t += 0.05f) {
        SteerSample s = ride.at(t);
        for (int side = 0; side < 2; ++side) {
            const float phase = std::fmod(t + 0.6f * static_cast<float>(side), 1.2f);
            if (phase < 0.05f) ++grips[side];
            s.hands[side].grip = phase < 0.65f ? grips[side] : 0;
        }
        both += s.hands[0].grip && s.hands[1].grip;
        patient.add(s);
        if (static_cast<int>(t / 0.05f) % 5 == 0) result = patient.update(patchy, 0, t);
    }
    std::printf("Mit Aussetzern: fertig nach %.0f s, %d Messungen mit beiden Händen, Lenkrad %.1f mm daneben\n", t, both, away(patchy.wheel.real, ride.wheel));
    CHECK(result.finished && away(patchy.wheel.real, ride.wheel) < 20);

    // Greift die Hand zu, um und wieder los?
    GripWatch grip;
    const Hand fist = test::curled(-0.62f, -0.25f), open = test::curled(-0.1f, 0);
    CHECK(grip.update(&open, 0.01f) == 0 && grip.update(&fist, 0.01f) == 1 && grip.update(nullptr, 0.05f) == 0);
    CHECK(grip.update(&fist, 0.01f) == 1 && grip.update(&open, 0.01f) == 0 && grip.update(&fist, 0.01f) == 2);
}

// Ein Sensor mit Schwächen an der Brille: zittert, verliert Hände, dreht sie um und verwechselt sie.
struct ShakySensor {
    uint32_t seed = 11;
    float lost[2] = {}, odd[2] = {}, swapped = 0;
    bool faults = true;
    float next() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8) / 16777216.0f;
    }
    float bell() { return (next() + next() + next() + next() - 2) * 1.73f; }
    Vec3 shake(float size) { return Vec3{bell(), bell(), bell()} * size; }

    // Beide Hände am Lenkrad. Von 12 bis 16 s greift die rechte zur Mittelkonsole und zurück.
    static Hand truth(int side, double t) {
        const Pose sensor = test::lookingHead(t) * sensorPose(test::rigMount());
        const Pose wheel = realWheelPose(test::rigWheel()) * Pose{axisAngle({0, 0, 1}, test::steeringAt(t)), {}};
        const float away = side == 1 && t > 12 && t < 16 ? 0.5f - 0.5f * std::cos(static_cast<float>(t - 12) * kPi / 2) : 0;
        Hand h = transformHand(wheel, test::handAtWheel(test::curled(-0.62f + 0.5f * away, -0.25f), side == 0, 0, {}));
        for (auto& finger : h.joints) {
            for (Vec3& j : finger) j = j + Vec3{0.18f, -0.12f, 0.1f} * away;
        }
        for (Vec3* v : {&h.palm, &h.wrist, &h.elbow}) *v = *v + Vec3{0.18f, -0.12f, 0.1f} * away;
        return transformHand(inverse(sensor), h);
    }
    HandFrame measure(double t, float dt) {
        HandFrame out;
        swapped = faults && swapped <= 0 && next() < 0.15f * dt ? 0.1f : swapped - dt;
        for (int side = 0; side < 2; ++side) {
            if (faults && lost[side] <= 0 && next() < 0.9f * dt) lost[side] = 0.03f + 0.6f * next() * next();
            if (faults && odd[side] <= 0 && next() < 0.6f * dt) odd[side] = 0.01f + 0.07f * next();
            lost[side] -= dt, odd[side] -= dt;
            Hand h = truth(side, t);
            if (lost[side] > 0) continue;
            const Pose frame = handFrame(h);
            h = transformHand(Pose{axisAngle(shake(1), radians(1.5f) * bell()), frame.p + shake(0.002f)} * Pose{{}, -frame.p}, h);
            for (auto& finger : h.joints) {
                for (Vec3& j : finger) j = j + shake(0.0012f);
            }
            h.elbow = h.elbow + shake(0.01f);
            if (odd[side] > 0) {  // Handfläche nach oben geklappt
                const Hand turned = transformHand({axisAngle(h.wrist - h.elbow, 2.6f), {}}, h);
                const Vec3 back = h.wrist - turned.wrist;
                h = transformHand({{}, back}, turned);
            }
            out.hands[out.count++] = h;
        }
        if (swapped > 0 && out.count == 1) out.hands[0].left = !out.hands[0].left;
        return out;
    }
};

static void testSteady() {
    struct Score {
        int there = 0, count = 0;
        std::vector<float> off, jolt;
        float share(float part, std::vector<float> v) const {
            std::sort(v.begin(), v.end());
            return v.empty() ? 0 : v[static_cast<size_t>(part * static_cast<float>(v.size() - 1))] * 1000;
        }
    };
    for (const bool faults : {false, true}) {
        ShakySensor sensor;
        sensor.faults = faults;
        HandSteady steady;
        Score raw, calm;
        constexpr float dt = 1 / 90.0f;
        bool finite = true;
        Vec3 before[2][2], real[2];
        bool had[2][2] = {};
        int kinds[4] = {};
        for (int i = 0; i < 90 * 60; ++i) {
            const double t = i * static_cast<double>(dt);
            const HandFrame frame = sensor.measure(t, dt);
            steady.update(frame, dt);
            for (int side = 0; side < 2; ++side) {
                const Vec3 truth = ShakySensor::truth(side, t).joints[1][3];  // Zeigefinger: zeigt auch Fehler der Haltung
                const SteadyHand& s = steady.hand(side);
                ++kinds[static_cast<int>(s.source)];
                const Hand* shown[2] = {nullptr, s.source == HandSource::None ? nullptr : &s.hand};
                for (int n = 0; n < frame.count; ++n) {
                    if (frame.hands[n].left == (side == 0)) shown[0] = &frame.hands[n];
                }
                for (int k = 0; k < 2; ++k) {
                    Score& score = k ? calm : raw;
                    ++score.count;
                    if (shown[k]) {
                        ++score.there;
                        const Vec3 p = shown[k]->joints[1][3];
                        finite &= std::isfinite(p.x + p.y + p.z);
                        score.off.push_back(length(p - truth));
                        if (had[k][side]) score.jolt.push_back(length((p - before[k][side]) - (truth - real[side])));
                        before[k][side] = p;
                    }
                    had[k][side] = shown[k] != nullptr;
                }
                real[side] = truth;
            }
        }
        for (const Score* s : {&raw, &calm}) {
            std::printf("%s, %s: da %.1f %%, daneben %.1f / %.1f / %.0f mm, Ruck %.2f / %.1f / %.0f mm (Mitte / 99 %% / Höchstwert)\n", faults ? "Mit Aussetzern" : "Nur Zittern",
                        s == &raw ? "Sensor" : "beruhigt", 100.0f * static_cast<float>(s->there) / static_cast<float>(s->count), s->share(0.5f, s->off), s->share(0.99f, s->off),
                        s->share(1, s->off), s->share(0.5f, s->jolt), s->share(0.99f, s->jolt), s->share(1, s->jolt));
        }
        std::printf("  fehlt %d, gemessen %d, nach Unterarm %d, überbrückt %d\n", kinds[0], kinds[1], kinds[2], kinds[3]);
        CHECK(finite);
        CHECK(calm.share(0.5f, calm.jolt) < 0.5f * raw.share(0.5f, raw.jolt));
        CHECK(calm.share(0.5f, calm.off) < raw.share(0.5f, raw.off));
        if (faults) {
            CHECK(calm.there > calm.count * 99 / 100 && raw.there < raw.count * 92 / 100);
            CHECK(calm.share(0.99f, calm.off) < 40 && calm.share(0.99f, calm.jolt) < 8);
        }
    }
}

static void testIni() {
    const std::string file = "[Display]\r\nDepthLayerExtensionEnabled=5\r\n[OpenXR]\r\nA=1 ; eins\r\n DepthLayerExtensionEnabled = 0   ; (0=off) tief=1\r\nB=\r\n";
    std::string text = file;
    CHECK(iniNumber(text, "OpenXR", "DepthLayerExtensionEnabled") == 0 && iniNumber(text, "OpenXR", "A") == 1);
    CHECK(!iniNumber(text, "OpenXR", "B") && !iniNumber(text, "OpenXR", "C") && !iniNumber("", "", ""));
    CHECK(!setIniNumber(text, "OpenXR", "C", 1) && text == file);
    CHECK(setIniNumber(text, "OpenXR", "DepthLayerExtensionEnabled", 1));
    CHECK(text.size() == file.size() && text.find("DepthLayerExtensionEnabled = 1   ; (0=off) tief=1\r\n") != std::string::npos);
    CHECK(iniNumber(text, "Display", "DepthLayerExtensionEnabled") == 5);
}

static void testLight() {
    // Ein klarer Nachmittag sieht etwa so aus wie das Licht ohne Angaben.
    const SceneLight plain, day = sceneLight(0.65f, 0, 0, 0, 0, false), dusk = sceneLight(0.03f, 0, 0, 0, 0, true),
                            night = sceneLight(-0.5f, 0, 0, 0, 0, true), rain = sceneLight(0.65f, 0, 0, 3, 1, true);
    CHECK(near(day.sun.y, plain.sun.y, 0.25f) && near(day.sky.y, plain.sky.y, 0.05f));
    CHECK(dusk.sun.x > 3 * dusk.sun.z && dusk.sky.y < 0.6f * day.sky.y);       // abends warm und dunkler
    CHECK(length(night.sun) < 1e-3f && night.sky.y < 0.15f * day.sky.y && night.sky.y > 0.02f);
    CHECK(length(rain.sun) < 0.05f && std::fabs(rain.sky.x - rain.sky.z) < 0.02f);
    // Sonne im Osten, Fahrt nach Norden: Licht von rechts. Fahrt nach Osten: von vorne.
    CHECK(near(sceneLight(0, kPi / 2, 0, 0, 0, true).toSun, {1, 0.02f, 0}, 0.01f));
    CHECK(near(sceneLight(0, kPi / 2, kPi / 2, 0, 0, true).toSun, {0, 0.02f, -1}, 0.01f));
    CHECK(sceneLight(0.4f, kPi, 0, 0, 0, true).sun.y < 0.5f * sceneLight(0.4f, 0, 0, 0, 0, true).sun.y);  // von hinten hält das Dach ab
    // In welche Richtung iRacing zählt, findet sich in einer Linkskurve.
    for (const float clockwise : {1.0f, -1.0f}) {
        SunLight source;
        CarState car;
        car.speed = 40;
        car.scene.known = true;
        car.scene.sunAltitude = 0.3f;
        car.scene.sunAzimuth = 0;
        SceneLight light;
        float heading = 0;
        for (int i = 0; i < 900; ++i) {
            car.steering = i < 400 ? 0.6f : 0;
            if (i < 400) heading -= 0.004f;  // nach links, also gegen den Uhrzeigersinn
            car.scene.heading = clockwise * heading;
            light = source.update(car, false, 0.011f);
        }
        CHECK(light.toSun.x > 0.5f);  // Norden liegt jetzt rechts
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

    for (int car = 0; car < kKnownCars; ++car) {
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
    for (int car = 0; car < kKnownCars; ++car) {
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
        // Gleitet die Hand am Griff entlang, gleitet auch die gezeigte, statt von Knick zu Knick zu springen.
        for (const float steering : {-0.3f, 0.0f, 0.2f, 0.4f}) {
            const Pose turned = wheelPose(WheelPlacement{}, steering);
            Vec3 last;
            for (int mm = -35; mm <= 35; ++mm) {
                WheelGrip sliding;
                const Hand seen = test::handAtWheel(test::curled(-0.62f, -0.25f), false, car, {0.01f, mm * 1e-3f, 0.02f});
                sliding.apply(transformHand(wheelPose(WheelPlacement{}, 0), seen), shape, turned, 1, 1);
                CHECK(sliding.holding() && (mm == -35 || length(sliding.rest().p - last) < 0.0155f));
                last = sliding.rest().p;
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

static void testShifts() {
    constexpr float kFrame = 1 / 90.0f;
    // Gänge mit der Zahl der Bilder, in denen sie anstehen. Ergebnis: alle erkannten Schaltvorgänge.
    const auto run = [](std::initializer_list<std::pair<int, int>> gears) {
        ShiftWatch watch;
        std::string out;
        for (const auto& [gear, frames] : gears) {
            for (int i = 0; i < frames; ++i) {
                const int shift = watch.update(true, gear, kFrame);
                if (shift) out += shift > 0 ? '+' : '-';
            }
        }
        return out;
    };
    CHECK(run({{3, 10}}).empty());                            // einsteigen ist kein Schalten
    CHECK(run({{0, 50}, {1, 10}, {2, 10}}) == "++");
    CHECK(run({{2, 10}, {0, 5}, {3, 10}, {0, 5}, {4, 10}}) == "++");       // mit kurzem Leerlauf dazwischen
    CHECK(run({{4, 10}, {0, 5}, {3, 2}, {0, 4}, {2, 1}, {1, 10}}) == "---");
    CHECK(run({{1, 10}, {0, 60}, {-1, 10}, {0, 60}, {1, 9}}) == "--++");  // langsam in den Rückwärtsgang und zurück
    CHECK(run({{1, 10}, {0, 5}, {-1, 10}}) == "-");
    CHECK(run({{3, 10}, {0, 4}, {3, 10}}).empty());           // verschaltet: derselbe Gang wieder drin
    CHECK(run({{5, 10}, {0, 200}, {1, 5}}) == "+");           // zurückgesetzt, dann angefahren
    ShiftWatch watch;
    CHECK(watch.update(true, 2, kFrame) == 0 && watch.update(false, 0, kFrame) == 0 && watch.update(true, 1, kFrame) == 0);
}

// Kleinster Abstand eines Fingers zu allen Rohren des Lenkrads.
static float clearOfWheel(const WheelShape& shape, const Hand& h, int f) {
    WheelShape all = shape;
    for (WheelTube& tube : all.tubes) tube.grip = true;
    return gap(all, h, f);
}

static float farthestMove(const Hand& a, const Hand& b) {
    float most = std::max(length(a.wrist - b.wrist), length(a.elbow - b.elbow));
    for (int f = 0; f < kFingers; ++f)
        for (int j = 0; j < kFingerJoints; ++j) most = std::max(most, length(a.joints[f][j] - b.joints[f][j]));
    return most;
}

static void testDriverHand() {
    constexpr float kFrame = 1 / 90.0f;
    constexpr DriverHand::Options kAll{true, true};
    for (int car = 0; car < kKnownCars; ++car) {
        const WheelShape& shape = wheelShape(car);
        WheelPlacement place;
        const auto hold = [&](float steering) { return WheelHold{&shape, wheelPose(place, steering), wheelPose(place, 0), 1}; };
        for (const bool left : {false, true}) {
            const float side = left ? -1.0f : 1.0f;
            const WheelHold straight = hold(0);
            // Ohne je gesehen worden zu sein: Die Hand hält das Lenkrad auf ihrer Seite, alle Finger liegen auf.
            DriverHand never;
            CHECK(never.update(left, nullptr, &straight, kAll, kFrame) && never.parked());
            const Hand parked = transformHand(inverse(straight.wheel), never.shown());
            CHECK(parked.left == left && parked.palm.x * side > 0.1f && std::fabs(parked.palm.y) < 0.06f);
            for (int f = 0; f < kFingers; ++f) CHECK(gap(shape, parked, f) > -0.0025f && (f == 0 || gap(shape, parked, f) < 0.003f));
            // Ohne Lenkrad oder auf Wunsch verschwindet sie wie bisher.
            CHECK(!DriverHand{}.update(left, nullptr, nullptr, kAll, kFrame));
            CHECK(!DriverHand{}.update(left, nullptr, &straight, {false, true}, kFrame));

            // Am Griff verloren: bleibt dort, lenkt mit und springt nirgends, auch nicht bei der Rückkehr.
            const Hand seen = test::handAtWheel(test::curled(-0.62f, -0.25f), left, car, {0.01f, 0.02f, 0.02f});
            DriverHand hand;
            for (int i = 0; i < 60; ++i) {
                const Hand now = transformHand(straight.wheel, seen);
                CHECK(hand.update(left, &now, &straight, kAll, kFrame));
            }
            CHECK(hand.holding());
            Hand before = hand.shown();
            float fastest = 0;
            for (int i = 0; i < 30; ++i) {
                CHECK(hand.update(left, nullptr, &straight, kAll, kFrame) && hand.parked());
                fastest = std::max(fastest, farthestMove(before, hand.shown()));
                before = hand.shown();
            }
            CHECK(fastest < 0.004f);
            CHECK(length(hand.shown().palm - transform(straight.wheel, seen.palm)) < 0.05f);
            const Hand atRest = transformHand(inverse(straight.wheel), hand.shown());
            for (float steering = 0; steering < 2.5f; steering += 0.05f) {
                const WheelHold turned = hold(steering);
                hand.update(left, nullptr, &turned, kAll, kFrame);
                const Hand now = transformHand(inverse(turned.wheel), hand.shown());
                for (int f = 0; f < kFingers; ++f) CHECK(near(now.joints[f][4], atRest.joints[f][4], 1e-4f));
                // Der Unterarm bleibt beim Fahrer, soweit das Handgelenk das zulässt.
                CHECK(near(length(now.elbow - now.wrist), length(seen.elbow - seen.wrist), 1e-3f));
                CHECK(dot(normalizeOr(now.elbow - now.wrist, {}), rotate(handFrame(now).q, {0, 0, 1})) > 0.35f);
            }
            hand.update(left, nullptr, &straight, kAll, kFrame);
            before = hand.shown();
            fastest = 0;
            for (int i = 0; i < 60; ++i) {
                const Hand now = transformHand(straight.wheel, seen);
                hand.update(left, &now, &straight, kAll, kFrame);
                fastest = std::max(fastest, farthestMove(before, hand.shown()));
                before = hand.shown();
            }
            CHECK(fastest < 0.004f && hand.holding() && !hand.parked());

            // Fern vom Lenkrad verloren: erst kurz abwarten, dann ans Lenkrad, mit den Maßen der echten Hand.
            Hand away = test::mirrored(test::mirrored(bindHand()));
            for (auto& finger : away.joints)
                for (Vec3& j : finger) j = j * 1.1f;
            away.wrist = away.wrist * 1.1f, away.palm = away.palm * 1.1f, away.elbow = away.elbow * 1.1f;
            away = transformHand({{}, {0.35f, -0.3f, -0.3f}}, away);
            if (left) away = test::mirrored(away);
            DriverHand lost;
            for (int i = 0; i < 5; ++i) lost.update(left, &away, &straight, kAll, kFrame);
            CHECK(same(lost.shown(), away, 1e-6f));
            for (int i = 0; i < 9; ++i) CHECK(lost.update(left, nullptr, &straight, kAll, kFrame));
            CHECK(!lost.parked() && same(lost.shown(), away, 1e-6f));
            before = lost.shown();
            fastest = 0;
            for (int i = 0; i < 60; ++i) {
                lost.update(left, nullptr, &straight, kAll, kFrame);
                fastest = std::max(fastest, farthestMove(before, lost.shown()));
                before = lost.shown();
            }
            CHECK(lost.parked() && fastest < 0.06f);
            const Hand home = transformHand(inverse(straight.wheel), lost.shown());
            for (int f = 0; f < kFingers; ++f) {
                CHECK(gap(shape, home, f) > -0.0025f && (f == 0 || gap(shape, home, f) < 0.003f));
                for (int b = 0; b < kFingerBones; ++b)
                    CHECK(near(length(home.joints[f][b + 1] - home.joints[f][b]), length(away.joints[f][b + 1] - away.joints[f][b]), 1e-4f));
            }

            // Schalten: Zeige- und Mittelfinger hinter die Wippe, zum Fahrer ziehen, zurück an den Griff.
            for (const bool tracked : {false, true}) {
                DriverHand driver;
                const Hand now = transformHand(straight.wheel, seen);
                const auto step = [&] { driver.update(left, tracked ? &now : nullptr, &straight, kAll, kFrame); };
                for (int i = 0; i < 60; ++i) step();
                const Hand rest = transformHand(inverse(straight.wheel), driver.shown());
                before = driver.shown();
                fastest = 0;
                float deepest = 0, pulled = -1, tightest = 1, inside = 1, usual = 0;
                for (int f = 1; f < kFingers; ++f) usual = std::min(usual, clearOfWheel(shape, rest, f));
                int back = 0;
                driver.pullPaddle();
                for (int i = 0; i < 60; ++i) {
                    step();
                    const Hand h = transformHand(inverse(straight.wheel), driver.shown());
                    fastest = std::max(fastest, farthestMove(before, driver.shown()));
                    before = driver.shown();
                    for (int f = 1; f < kFingers; ++f) {
                        tightest = std::min(tightest, clearOfWheel(shape, h, f));
                        for (int b = 0; b < kFingerBones; ++b)
                            CHECK(near(length(h.joints[f][b + 1] - h.joints[f][b]), length(rest.joints[f][b + 1] - rest.joints[f][b]), 1e-4f));
                    }
                    const Vec3 tip = h.joints[2][4];  // der Mittelfinger zieht in jedem Auto
                    if (i * kFrame > 0.05f && i * kFrame < 0.15f) {
                        deepest = std::min(deepest, tip.z);
                        pulled = std::max(pulled, tip.z);
                        inside = std::min(inside, 0.118f - tip.x * side);  // hinter der Wippe, nicht daneben
                    }
                    if (!back && i > 5 && same(h, rest, 1e-4f)) back = i;
                }
                CHECK(pulled - deepest > 0.007f && deepest < shape.paddle.back - 0.005f && inside > 0.005f);
                CHECK(tightest > std::min(usual - 0.003f, -0.0045f) && fastest < 0.05f);  // nicht durch Kranz oder Speichen
                CHECK(back > 0 && back * kFrame < 0.45f);
            }
        }
    }
    // Anderes Auto oder andere Größe, während die Hand abgelegt ist: Sie greift das neue Lenkrad.
    DriverHand swap;
    for (const auto& [car, scale] : {std::pair{0, 1.0f}, {1, 1.0f}, {1, 1.2f}, {0, 0.8f}}) {
        const WheelHold next{&wheelShape(car), {}, {}, scale};
        for (int i = 0; i < 60; ++i) swap.update(false, nullptr, &next, kAll, kFrame);
        DriverHand fresh;
        fresh.update(false, nullptr, &next, kAll, kFrame);
        CHECK(farthestMove(swap.shown(), fresh.shown()) < 2e-3f);
    }
    // Aussteigen mitten im Übergang: Es zählt sofort nur noch die Messung.
    {
        const Pose wheel = wheelPose(WheelPlacement{}, 0);
        const WheelHold seat{&wheelShape(0), wheel, wheel, 1};
        const Hand now = transformHand(wheel, test::handAtWheel(test::curled(-0.62f, -0.25f), false, 0, {}));
        DriverHand leaving;
        for (int i = 0; i < 60; ++i) leaving.update(false, i < 40 ? &now : nullptr, &seat, kAll, kFrame);
        leaving.update(false, &now, &seat, kAll, kFrame);
        CHECK(leaving.update(false, &now, nullptr, kAll, kFrame) && same(leaving.shown(), now, 1e-6f));
    }
    DriverHand odd;
    const WheelHold hold{&wheelShape(0), {}, {}, 1};
    const Hand broken{};
    for (int i = 0; i < 40; ++i) odd.update(false, i < 5 ? &broken : nullptr, &hold, kAll, kFrame);
    CHECK(std::isfinite(odd.shown().palm.x) && std::isfinite(odd.shown().joints[1][4].x));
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

static void testZeroKey() {
    // Spielt Drücken und Loslassen ab (Zeiten in ms, immer abwechselnd) und notiert, was daraus wird.
    const auto play = [](std::vector<int> times, int step = 1) {
        ZeroKey zero;
        std::string out;
        size_t at = 0;
        int begun = 0;
        for (int ms = 0; ms < 1000; ++ms) {
            if (at < times.size() && times[at] == ms) zero.event(at % 2 == 0, ms * 0.001), ++at;
            if (ms % step) continue;
            while (const auto change = zero.next(ms * 0.001)) {
                if (change->down) begun = ms;
                if (!change->down) CHECK(ms - begun >= 1000 * ZeroKey::kShortest - step - 1 || at > 2);
                out += (change->key == 0 ? "0" : change->key == kPadDoubleZero ? "00" : "?") + std::string(change->down ? " " : "- ");
            }
        }
        CHECK(!zero.busy());
        return out;
    };
    for (const int step : {1, 10, 16}) {
        CHECK(play({100, 180}, step) == "0 0- ");                      // gewöhnlicher Druck
        CHECK(play({100, 120}, step) == "0 0- ");                      // ganz kurz angetippt
        CHECK(play({100, 800}, step) == "0 0- ");                      // gehalten
        CHECK(play({100, 108, 116, 124}, step) == "00 00- ");          // 00
        CHECK(play({100, 108, 116, 700}, step) == "00 00- ");          // 00, deren zweite Null gehalten wird
        CHECK(play({100, 116, 148, 164}, step) == "00 00- ");          // ein langsames Pad
        CHECK(play({100, 160, 230, 300}, step) == "0 0- 0 0- ");       // schnell doppelt getippt
        CHECK(play({100, 108, 116, 124, 300, 308, 316, 324}, step) == "00 00- 00 00- ");
        CHECK(play({100, 108, 116, 124, 140, 220}, step) == "00 00- 0 0- ");
    }
    CHECK(play({}).empty());
    // Ohne neues Drücken bewirkt Loslassen nichts, und Wiederholungen zählen nicht.
    ZeroKey zero;
    zero.event(false, 1);
    CHECK(!zero.busy() && !zero.next(2));
    for (int i = 0; i < 20; ++i) zero.event(true, 3 + i * 0.03);
    CHECK(zero.next(4)->key == 0 && !zero.next(5) && zero.busy());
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
            for (const int own : {kPadNumLock, kPadBackspace}) {
                if (b.signal == padOwnSignal(own) && (i != own || used)) return false;
            }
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
    // Backspace löscht in iRacing Text und dient deshalb nie als Signal. Trägt 00 eine Funktion, schickt das Programm auch die 0.
    for (const int key : {kPadBackspace, kPadDoubleZero}) {
        PadConfig extra;
        CHECK(placePad(extra, key, tc) && valid(extra) && padReplaced(extra, key) && padNeedsBinding(extra.buttons[key]));
        CHECK(padReplaced(extra, 0) == (key == kPadDoubleZero) && extra.buttons[0].signal == padOwnSignal(0));
        swapPad(extra, key, 5);
        CHECK(valid(extra) && extra.buttons[5].label == "TC +" && !padUsed(extra, key) && !padReplaced(extra, key) && !padReplaced(extra, 0));
        clearPad(extra, 5);
        for (int k = 0; k < kPadKeys; ++k) CHECK(!padReplaced(extra, k));
    }
    // Einstellungen aus 0.4.0 kennen noch keine Signale.
    const Config old = Config::parse("pad_7_label = Licht\npad_7_color = 2\n");
    CHECK(old.pad.buttons[7].label == "Licht" && !padReplaced(old.pad, 7) && valid(old.pad));
    // Der Sprachbefehl aus 0.10.0 ist abgeschafft, seine Taste ist wieder frei.
    const Config talk = Config::parse("pad_9_label = Sprachbefehl\npad_9_color = 6\npad_9_command = 10\nvoice_enabled = 1\n");
    CHECK(!padUsed(talk.pad, 9) && !padReplaced(talk.pad, 9) && valid(talk.pad) && talk.serialize().find("voice") == std::string::npos);

    // Alles voll: Jede Funktion behält ihren Weg, und die nächste wird abgelehnt statt verdrängt.
    PadConfig full;
    std::vector<std::string> names;
    for (int i = 0; i < kPadSlots; ++i) names.push_back("F" + std::to_string(i));
    for (int i = 0; i < kPadSlots; ++i) {
        CHECK(placePad(full, i % kPadKeys, {"", names[static_cast<size_t>(i)].c_str(), "", 0, 0, 0}) && valid(full));
        // F13 und höher erst, wenn alle 16 Tasten vergeben sind.
        const bool high = std::any_of(std::begin(full.buttons), std::end(full.buttons), [](const PadButton& b) { return b.signal >= 0x7C && b.signal <= 0x87; });
        CHECK(high == (i >= kPadNumLock));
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

// Lenkrad im Tiefenbild finden: bekannte und fremde Autos, auch andersherum gezählte Lenkwinkel.
static void testWheelFinder() {
    struct Case {
        const char* car;
        bool flatDash, visible, reversed;
        float tilt, yaw, x, range;  // range: so weit wird gelenkt, in Grad
    };
    for (const Case& k : {Case{"bmwm4gt3", false, true, false, 18, 0, 0, 50}, Case{"dallarap217", true, true, false, 24, 0, 5, 40},
                          Case{"rund", true, true, false, 28, 3, 20, 60}, Case{"rund", false, true, true, 10, -3, -15, 30},
                          Case{"bmwm4gt3", false, false, false, 18, 0, 0, 50}}) {
        const int car = carFromPath(k.car);
        test::Cockpit cockpit{car >= 0 ? wheelShape(car) : test::roundWheel(), {}, k.flatDash, k.visible};
        WheelPlacement truth;
        truth.xMm = k.x, truth.yMm = -290, truth.zMm = -510, truth.tiltDeg = k.tilt, truth.yawDeg = k.yaw;
        cockpit.column = wheelPose(truth, 0);
        std::mt19937 random(3);
        WheelFinder finder;
        CHECK(!finder.ready() && finder.wants(0, 0) && !finder.wants(0, 2) && !finder.wants(3, 0));
        for (int i = 0; i < 7; ++i) {
            const float angle = radians(k.range * static_cast<float>(i - 3) / 3 + 1), t = static_cast<float>(i);
            const Pose eye{axisAngle({0, 1, 0}, 0.15f * std::sin(t * 1.3f)) * axisAngle({1, 0, 0}, -0.3f + 0.1f * std::cos(t * 2)),
                           {-0.033f + 0.01f * std::sin(t * 2.1f), 0.01f * std::cos(t), 0.01f * t - 0.04f}};
            DepthImage image = test::look(cockpit, eye, angle, 320, random);
            image.steering = (k.reversed ? -1 : 1) * (image.steering + 0.01f * std::sin(t * 3));  // die Telemetrie hinkt etwas
            finder.add(std::move(image));
        }
        CHECK(finder.ready());
        const std::optional<FoundWheel> found = findWheel(finder.images());
        CHECK(found.has_value() == k.visible);
        if (!found) continue;
        WheelPlacement w = found->place;
        CHECK(near(Vec3{w.xMm, w.yMm, w.zMm}, Vec3{truth.xMm, truth.yMm, truth.zMm}, 3));
        CHECK(near(w.tiltDeg, truth.tiltDeg, 0.5f) && near(w.yawDeg, truth.yawDeg, 0.5f) && found->steeringReversed == k.reversed && found->grips);
        // Über die Datei und zurück: Die Hand findet den Griff, wie ihn das Spiel zeigt.
        Config config;
        w.car = k.car;
        if (car >= 0) {
            config.wheel.cars[car] = w;
        } else {
            config.wheel.cars.push_back(w);
        }
        const Config loaded = Config::parse(config.serialize());
        const int index = loaded.wheel.indexOf(k.car);
        CHECK(index == (car >= 0 ? car : kKnownCars) && loaded.wheel.cars.size() == (car >= 0 ? 2u : 3u));
        const WheelPlacement& back = loaded.wheel.cars[index];
        CHECK(back.found && back.enabled && back.shape && back.grips[0].size() == w.grips[0].size() && near(back.gripRadiusMm, w.gripRadiusMm));
        const Pose toTruth = inverse(cockpit.column) * wheelPose(back, 0);
        for (const float side : {-1.0f, 1.0f}) {
            const Vec3 hold{side * 0.15f, cockpit.wheel.holdHeight, 0};
            const WheelContact got = nearestGrip(*back.shape, 1, hold), wanted = nearestGrip(cockpit.wheel, 1, transform(toTruth, got.point));
            CHECK(wanted.distance < 0.004f && near(got.radius, wanted.radius, 0.0025f));
        }
    }
    // Kaputte oder leere Einträge fallen weg.
    CHECK(Config::parse("wheel_other1_car = x\nwheel_other1_found = 1\n").wheel.cars.size() == 2);
    CHECK(Config::parse("wheel_other1_car = x\nwheel_other1_grip_left = 1 2 3 4 5 6\nwheel_other1_grip_right = 1 2 3 4 a 6\n").wheel.cars.size() == 2);
    CHECK(Config{}.wheel.indexOf("") == -1 && Config{}.wheel.indexOf("mx5") == -1);
}

// Werte aus dem Auto, Farbe des Anzugs, Erschütterungen.
static void testCarFeel() {
    CHECK(suitColor("3,111111,ffcc00,ffffff") == 0xFFCC00);
    CHECK(suitColor("12,101010,FFFFFF,202020") == 0xFFFFFF);  // nichts Buntes
    CHECK(suitColor("") == -1 && suitColor("3,-11111,zzzzzz,12345,1234567") == -1 && suitColor("1,0a0a0a,101010,141414") == -1);

    const auto memory = test::telemetry("dallarap217", 0, true, 0x15, 40.4f, 3,
                                        {{"dcTractionControl", 4.0f}, {"dcBrakeBias", 52.25f}, {"dcPitSpeedLimiterToggle", 1.0f}, {"FuelLevel", 61.6f},
                                         {"VertAccel", 12.0f}, {"LatAccel", 3.0f}, {"TireRF_RumblePitch", 25.0f}},
                                        "   SuitDesignStr: 3,111111,e01010,ffffff\n");
    const TelemetryLayout layout = readTelemetryLayout(memory);
    const CarState car = readCarState(memory, layout);
    CHECK(car.suitColor == 0xE01010 && near(car.accel, {-3, 12, 0}) && near(car.rumbleHz, 25));
    const DashState dash = readDashState(memory, layout);
    CHECK(padValueText(kPadTraction, dash) == "4" && padValueText(kPadBrakeBias, dash) == "52.2 %" && padValueText(kPadFuelLevel, dash) == "62 L");
    CHECK(padValueText(kPadAbs, dash).empty() && padValueText(kPadNoValue, dash).empty() && padValueText(99, dash).empty());  // kein ABS im Auto
    CHECK(padValueText(kPadLimiter, dash) == "an" && padValueText(kPadPitFuel, dash) == "40 L");
    CHECK(padValueText(kPadPitTiresLeft, dash) == "an" && padValueText(kPadPitTires, dash) == "aus");
    CHECK(padValueText(kPadTraction, DashState{}).empty() && padValueText(kPadPitFuel, DashState{}).empty());

    // Alte Einstellungen: Wert nach dem Namen der Funktion, eigene Wahl von Farbe und Auflösung bleibt.
    const Config old = Config::parse("pad_7_label = TC +\npad_8_label = Meine\nhands_color_r = 0.9\nhands_resolution = 768\n");
    CHECK(old.pad.buttons[7].value == kPadTraction && old.pad.buttons[8].value == kPadNoValue && !old.hands.suitColor && !old.hands.autoResolution);
    CHECK(Config::parse("").hands.suitColor && Config::parse("").hands.autoResolution);
    Config renamed = old;
    renamed.pad.buttons[7].label = "Schlupf";
    const Config again = Config::parse(renamed.serialize());
    CHECK(again.pad.buttons[7].value == kPadTraction && !again.hands.suitColor);
    const PadTexts texts = padTexts(again.pad, dash);
    CHECK(texts[7] == "4" && texts[8].empty());
    renamed.pad.values = false;
    CHECK(padTexts(renamed.pad, dash)[7].empty());
    for (const PadFunction& f : padCatalog()) CHECK(f.value >= 0 && f.value < kPadValues && padValueOf(f.label) == f.value);

    // Ruhige Fahrt: nichts zu sehen, auch nicht in langen Kurven. Kerb: deutliches Zittern, aber nie mehr als 4 mm.
    const auto drive = [](float seconds, auto&& state) {
        RoadShake shake;
        float most = 0, least = 1;
        Vec3 before;
        for (float t = 0; t < seconds; t += 1 / 90.0f) {
            const Vec3 at = shake.update(state(t), 1 / 90.0f);
            if (t > 1) most = std::max(most, length(at)), least = std::min(least, length(at));
            before = at;
        }
        return std::pair(least, most);
    };
    const auto at = [](Vec3 accel, float rumble) {
        CarState state;
        state.driving = true;
        state.speed = 50;
        state.accel = accel;
        state.rumbleHz = rumble;
        return state;
    };
    CHECK(drive(4, [&](float) { return at({15, 9.8f, 0}, 0); }).second < 0.0001f);
    CHECK(drive(4, [&](float t) { return at({15 * std::sin(t), 9.8f, 0}, 0); }).second < 0.0022f);
    const float kerb = drive(3, [&](float) { return at({0, 9.8f, 0}, 60); }).second;
    CHECK(kerb > 0.0009f && kerb < 0.002f);
    const float bumps = drive(3, [&](float t) { return at({0, 9.8f + 25 * std::sin(t * 70), 0}, 60); }).second;
    CHECK(bumps > 0.002f && bumps <= 0.0041f);
    CHECK(length(RoadShake{}.update(CarState{}, 0.01f)) == 0);
}

// Auflösung nach Leistung der Grafikkarte.
static void testResolution() {
    // cost: Millisekunden bei 1024 Pixeln. Ergebnis: Auflösung am Ende und Zahl der Wechsel.
    const auto run = [](float cost, float seconds) {
        ResolutionGovernor governor;
        int changes = 0;
        for (float t = 0; t < seconds; t += 0.09f) {
            const float scale = static_cast<float>(governor.size()) / 1024;
            changes += governor.add(cost * scale * scale * (1 + 0.1f * std::sin(t * 7)), 0.93f, 0.09f);
        }
        return std::pair(governor.size(), changes);
    };
    CHECK(run(0.2f, 60).first == 1536);
    CHECK(run(4, 60).first == 512 && run(4, 60).second <= 3);
    const auto [size, changes] = run(0.8f, 1800);
    CHECK(size == 1024 && changes <= 6);  // pendelt nicht
    ResolutionGovernor governor;
    CHECK(!governor.add(std::nanf(""), 1, 1) && !governor.add(1, 0, 1) && governor.size() == 1280);
}

// Ungesehene Hand drückt eine Taste der Buttonbox.
static void testKeyReach() {
    KeyReach reach;
    CHECK(reach.update(1u << 4, 0.01f) == -1);  // war schon vorher unten
    CHECK(reach.update(0, 0.01f) == -1 && reach.update(1u << 5, 0.01f) == 5);
    int held = 0;
    while (reach.update(0, 0.01f) == 5 && held < 200) ++held;
    CHECK(held >= 30 && held <= 60);  // kurz bleibt sie noch da
    CHECK(reach.update(1u << 2, 0.01f) == 2 && reach.update(1u << 2 | 1u << 9, 0.01f) == 9);

    for (const bool left : {false, true}) {
        const WheelPlacement place;
        const WheelHold hold{&wheelShape(0), wheelPose(place, 0.3f), wheelPose(place, 0), 1};
        const float side = left ? -1.0f : 1.0f;
        const Pose pad{axisAngle({1, 0, 0}, -0.7f), {side * 0.32f, -0.38f, -0.42f}};
        KeyPress press{7, pad.p, rotate(pad.q, {0, 0, 1}), rotate(pad.q, {0, 1, 0}), true};
        const Hand seen = transformHand(hold.wheel, test::handAtWheel(test::curled(-0.6f, -0.2f), left, 0, {}));
        DriverHand driver;
        for (int i = 0; i < 20; ++i) driver.update(left, &seen, &hold, {true, true}, 1 / 90.0f);
        for (int i = 0; i < 90; ++i) driver.update(left, nullptr, &hold, {true, true}, 1 / 90.0f);
        const Hand resting = driver.shown();
        CHECK(driver.parked() && !driver.pressing());

        // Hin in höchstens einer Viertelsekunde, ohne Sprung, und die Spitze liegt genau auf der Taste.
        const auto tip = [&] { return driver.shown().joints[1][kFingerJoints - 1]; };
        Vec3 before = tip();
        float fastest = 0;
        for (int i = 0; i < 27; ++i) {
            CHECK(driver.update(left, nullptr, &hold, {true, true}, 1 / 90.0f, &press));
            fastest = std::max(fastest, length(tip() - before));
            before = tip();
        }
        CHECK(driver.pressing() && near(tip(), press.tip, 0.002f) && fastest < 0.06f);
        const Hand& hand = driver.shown();
        CHECK(hand.left == left);
        for (int f = 0; f < kFingers; ++f) {  // keine Hand im Pad, kein verrenkter Arm
            for (int j = 1; j < kFingerJoints; ++j) CHECK(dot(hand.joints[f][j] - press.tip, press.out) > -0.002f);
            if (f) CHECK(near(length(hand.joints[f][2] - hand.joints[f][1]), length(seen.joints[f][2] - seen.joints[f][1]), 0.002f));
        }
        CHECK(dot(hand.wrist - press.tip, press.out) > 0.02f && dot(normalizeOr(hand.elbow - hand.wrist, {}), {0, 0, 1}) > 0);
        CHECK(dot(handFrame(hand).q.w ? rotate(handFrame(hand).q, {0, 1, 0}) : Vec3{}, press.out) > 0.5f);  // Handrücken nach oben

        // Losgelassen hebt sich der Finger, schalten lässt die Hand in Ruhe, und danach geht es zurück an den Griff.
        press.down = false;
        driver.pullPaddle();
        for (int i = 0; i < 20; ++i) driver.update(left, nullptr, &hold, {true, true}, 1 / 90.0f, &press);
        CHECK(near(dot(tip() - press.tip, press.out), 0.012f, 0.002f));
        for (int i = 0; i < 90; ++i) driver.update(left, nullptr, &hold, {true, true}, 1 / 90.0f);
        CHECK(!driver.pressing() && near(driver.shown().palm, resting.palm, 0.001f));

        // Sieht der Sensor die Hand wieder, gilt die Messung.
        for (int i = 0; i < 10; ++i) driver.update(left, nullptr, &hold, {true, true}, 1 / 90.0f, &press);
        for (int i = 0; i < 40; ++i) driver.update(left, &seen, &hold, {true, true}, 1 / 90.0f, &press);
        CHECK(!driver.pressing() && near(driver.shown().palm, driver.live().palm, 0.001f));
        // Ohne Lenkrad im Spiel gibt es keinen Platz, von dem sie kommen könnte.
        CHECK(!DriverHand{}.update(left, nullptr, nullptr, {true, true}, 0.01f, &press));
    }
}

int main() {
    testMath();
    testConfig();
    testMount();
    testMesh();
    testSkin();
    testForearm();
    testShadow();
    testHoloWindow();
    testTelemetry();
    testIni();
    testLight();
    testUpright();
    testSteady();
    testCalibration();
    testShifts();
    testDriverHand();
    testWheel();
    testWheelFinder();
    testCarFeel();
    testResolution();
    testKeyReach();
    testGrip();
    testPad();
    testZeroKey();
    testPadFunctions();
    std::printf(g_failed ? "%d Prüfungen fehlgeschlagen\n" : "Alle Kern-Tests bestanden\n", g_failed);
    return g_failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
