// Ersatz für LeapC.dll: liefert zwei bewegte Hände am Lenkrad, je nach Modus als säße der Sensor
// vorne an der Brille oder fest am Rig. Dient nur den automatischen Tests.
#define NOMINMAX
#include <windows.h>

#include <cstring>
#include <deque>

#include "test_hands.h"
#include "win/leapc_types.h"

using namespace vra;

namespace {

int64_t now() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<int64_t>(static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart) * 1e6);
}

int g_mode = -1;

struct Packet {
    LeapTrackingEvent event;
    LeapHand hands[2];
};

// Hände am Lenkrad, das vor dem Kopf genau dort steht, wo es die Grundeinstellung vermutet.
Hand wheelHand(bool left, double seconds) {
    const auto wave = [seconds](double speed) { return static_cast<float>(std::sin(seconds * speed)); };
    const Hand right = test::curled(-0.62f - 0.06f * wave(2), -0.25f);
    return transformHand(wheelPose(WheelPlacement{}, 0), test::handAtWheel(right, left, 0, {0.01f, 0.01f * wave(1), 0.02f}));
}

LeapVector mm(Vec3 v) { return {v.x * 1000, v.y * 1000, v.z * 1000}; }

// LEAP_STEER: Fahrt zum Kalibrieren an einem Rig, das nicht zu den Einstellungen passt.
bool g_steer = GetEnvironmentVariableA("LEAP_STEER", nullptr, 0) != 0;
// LEAP_STILL: Die Hände bewegen sich nicht, damit sich Bilder verschiedener Läufe vergleichen lassen.
bool g_still = GetEnvironmentVariableA("LEAP_STILL", nullptr, 0) != 0;

Packet makePacket(int64_t time) {
    const double seconds = static_cast<double>(time) * 1e-6;
    MountConfig mount = g_steer ? test::rigMount() : MountConfig{};
    mount.type = g_mode == 1 ? MountType::Headset : MountType::Desk;
    const Pose sensor = g_steer && g_mode == 1 ? test::lookingHead(seconds) * sensorPose(mount) : sensorPose(mount);
    const Pose turned = realWheelPose(test::rigWheel()) * Pose{axisAngle({0, 0, 1}, test::steeringAt(seconds)), {}};
    const Pose toSensor{conjugate(sensor.q), rotate(conjugate(sensor.q), -sensor.p)};
    Packet p{};
    for (int i = 0; i < 2; ++i) {
        const Hand h = transformHand(toSensor, g_steer ? transformHand(turned, test::handAtWheel(test::curled(-0.62f, -0.25f), i == 0, 0, {0, 0, 0}))
                                                       : wheelHand(i == 0, g_still ? 0 : seconds));
        LeapHand& out = p.hands[i];
        out.id = 10 + i;
        out.type = i;
        out.confidence = 1;
        out.visibleTime = 1'000'000;
        out.palm.position = mm(h.palm);
        out.palm.normal = {h.palmNormal.x, h.palmNormal.y, h.palmNormal.z};
        out.palm.width = 85;
        for (int f = 0; f < kFingers; ++f) {
            for (int b = 0; b < kFingerBones; ++b) {
                out.digits[f].bones[b] = {mm(h.joints[f][b]), mm(h.joints[f][b + 1]), h.radius[f][b] * 2000, {0, 0, 0, 1}};
            }
        }
        out.arm = {mm(h.elbow), mm(h.wrist), h.armRadius * 2000, {0, 0, 0, 1}};
    }
    p.event.timestamp = time;
    // LEAP_LOST setzt die iRacing-Attrappe, sobald der Sensor keine Hände mehr sehen soll.
    p.event.handCount = GetEnvironmentVariableA("LEAP_LOST", nullptr, 0) ? 0 : 2;
    p.event.framerate = 90;
    return p;
}

int g_step = 0;
Packet g_packet;

}  // namespace

#define EXPORT extern "C" __declspec(dllexport)

EXPORT int64_t LeapGetNow() { return now(); }
EXPORT uint32_t LeapCreateConnection(const void*, void** connection) {
    *connection = &g_packet;
    g_step = 0;
    return 0;
}
EXPORT uint32_t LeapOpenConnection(void*) { return 0; }
EXPORT void LeapCloseConnection(void*) {}
EXPORT void LeapDestroyConnection(void*) {}
EXPORT uint32_t LeapSetPolicyFlags(void*, uint64_t, uint64_t) { return 0; }
EXPORT uint32_t LeapSetTrackingMode(void*, int32_t mode) {
    g_mode = mode;
    return 0;
}
EXPORT uint32_t LeapPollConnection(void*, uint32_t, LeapMessage* message) {
    Sleep(10);
    message->size = sizeof(LeapMessage);
    if (g_step < 2) {
        message->type = g_step++ == 0 ? kLeapConnection : kLeapDevice;
        return 0;
    }
    if (g_mode < 0) return kLeapTimeout;  // ohne gewählten Modus gibt es keine Daten
    g_packet = makePacket(now());
    g_packet.event.hands = g_packet.hands;
    message->type = kLeapTracking;
    message->event = &g_packet.event;
    return 0;
}
EXPORT uint32_t LeapGetFrameSize(void*, int64_t, uint64_t* size) {
    *size = sizeof(Packet);
    return 0;
}
EXPORT uint32_t LeapInterpolateFrame(void*, int64_t time, LeapTrackingEvent* event, uint64_t size) {
    if (size < sizeof(Packet)) return 0xE2010003;
    auto* packet = reinterpret_cast<Packet*>(event);
    *packet = makePacket(time);
    packet->event.hands = packet->hands;
    return 0;
}
