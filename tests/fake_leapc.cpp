// Ersatz für LeapC.dll: liefert zwei bewegte Hände am Lenkrad, als säße der Sensor vorne an der
// Brille. Dient nur den automatischen Tests.
#define NOMINMAX
#include <windows.h>

#include <cstring>
#include <deque>

#include "core/hand_mesh.h"
#include "win/leapc_types.h"

using namespace vra;

namespace {

int64_t now() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<int64_t>(static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart) * 1e6);
}

struct Packet {
    LeapTrackingEvent event;
    LeapHand hands[2];
};

Hand wheelHand(bool left, double seconds) {
    Hand h = bindHand();
    // Finger um den Lenkradkranz krümmen.
    for (int f = 0; f < kFingers; ++f) {
        const Vec3 axis = f == 0 ? Vec3{0.2f, 0.9f, -0.3f} : Vec3{1, 0, 0};
        const float step = f == 0 ? -0.25f : -0.62f - 0.06f * static_cast<float>(std::sin(seconds * 2 + f));
        float angle = 0;
        Vec3 old = h.joints[f][1], fresh = old;
        for (int j = 2; j < kFingerJoints; ++j) {
            angle += step;
            const Vec3 bone = h.joints[f][j] - old;
            old = h.joints[f][j];
            fresh = fresh + rotate(axisAngle(axis, angle), bone);
            h.joints[f][j] = fresh;
        }
    }
    if (left) {
        h.left = true;
        for (auto& finger : h.joints)
            for (Vec3& j : finger) j.x = -j.x;
        h.palm.x = -h.palm.x;
    }
    // Lage im Kopf-Koordinatensystem: Lenkrad etwa 45 cm vor und 25 cm unter den Augen.
    const float side = left ? -1.0f : 1.0f;
    const Pose grip{axisAngle({0, 0, 1}, side * -0.5f) * axisAngle({1, 0, 0}, 0.75f),
                    {side * 0.17f, -0.30f + 0.01f * static_cast<float>(std::sin(seconds)), -0.33f}};
    return transformHand(grip, h);
}

LeapVector mm(Vec3 v) { return {v.x * 1000, v.y * 1000, v.z * 1000}; }

Packet makePacket(int64_t time) {
    const Pose sensor = sensorPose(MountConfig{});
    const Pose toSensor{conjugate(sensor.q), rotate(conjugate(sensor.q), -sensor.p)};
    Packet p{};
    for (int i = 0; i < 2; ++i) {
        const Hand h = transformHand(toSensor, wheelHand(i == 0, static_cast<double>(time) * 1e-6));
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
    p.event.handCount = 2;
    p.event.framerate = 90;
    return p;
}

int g_mode = -1;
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
    if (g_mode != 1) return kLeapTimeout;  // nur im Headset-Modus gibt es Daten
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
