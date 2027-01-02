// Benötigter Ausschnitt der LeapC-Schnittstelle (Ultraleap Gemini 5.x und Hyperion 6.x).
// Die Strukturen entsprechen LeapC.h; dort gilt durchgehend 1-Byte-Packung.
#pragma once

#include <cstdint>

namespace vra {

#pragma pack(push, 1)
struct LeapVector { float x, y, z; };
struct LeapQuaternion { float x, y, z, w; };
struct LeapBone { LeapVector prev, next; float width; LeapQuaternion rotation; };
struct LeapDigit { int32_t id; LeapBone bones[4]; int32_t extended; };
struct LeapPalm {
    LeapVector position, stabilizedPosition, velocity, normal;
    float width;
    LeapVector direction;
    LeapQuaternion orientation;
};
struct LeapHand {
    uint32_t id, flags;
    int32_t type;  // 0 = links, 1 = rechts
    float confidence;
    uint64_t visibleTime;
    float pinchDistance, grabAngle, pinchStrength, grabStrength;
    LeapPalm palm;
    LeapDigit digits[5];
    LeapBone arm;
};
struct LeapTrackingEvent {
    void* reserved;
    int64_t frameId, timestamp;
    int64_t trackingId;
    uint32_t handCount;
    const LeapHand* hands;
    float framerate;
};
struct LeapDeviceRef {
    void* handle;
    uint32_t id;
};
struct LeapDeviceEvent {
    uint32_t flags;
    LeapDeviceRef device;
    uint32_t status;
};
struct LeapConnectionConfig {
    uint32_t size, flags;
    const char* serverNamespace;
    int32_t trackingOrigin;  // erst ab 5.12
};
struct LeapMessage {
    uint32_t size;
    int32_t type;
    const void* event;
    uint32_t deviceId;
};
#pragma pack(pop)

static_assert(sizeof(LeapBone) == 44);
static_assert(sizeof(LeapDigit) == 184);
static_assert(sizeof(LeapPalm) == 80);
static_assert(sizeof(LeapHand) == 1084);
static_assert(sizeof(LeapTrackingEvent) == 48);
static_assert(sizeof(LeapMessage) == 20);
static_assert(sizeof(LeapDeviceEvent) == 20);
static_assert(sizeof(LeapConnectionConfig) == 20);

enum LeapEventType : int32_t {
    kLeapConnection = 1,
    kLeapConnectionLost = 2,
    kLeapDevice = 3,
    kLeapTracking = 0x100,
    kLeapDeviceLost = 0x104,
};
constexpr uint32_t kLeapSuccess = 0;
constexpr uint32_t kLeapTimeout = 0xE2010004;

}  // namespace vra
