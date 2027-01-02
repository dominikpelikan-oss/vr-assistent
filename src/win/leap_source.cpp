#include "win/leap_source.h"

#include <utility>

#include "win/common.h"
#include "win/leapc_types.h"

namespace vra {

HMODULE loadLeapC() {
    wchar_t programFiles[MAX_PATH];
    if (!GetEnvironmentVariableW(L"ProgramW6432", programFiles, MAX_PATH) && !GetEnvironmentVariableW(L"ProgramFiles", programFiles, MAX_PATH)) return nullptr;
    const std::wstring path = std::wstring(programFiles) + L"\\Ultraleap\\LeapSDK\\lib\\x64\\LeapC.dll";
    return LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
}

struct LeapApi {
    uint32_t(__cdecl* createConnection)(const void*, void**) = nullptr;
    uint32_t(__cdecl* openConnection)(void*) = nullptr;
    void(__cdecl* closeConnection)(void*) = nullptr;
    void(__cdecl* destroyConnection)(void*) = nullptr;
    uint32_t(__cdecl* pollConnection)(void*, uint32_t, LeapMessage*) = nullptr;
    int64_t(__cdecl* getNow)() = nullptr;
    uint32_t(__cdecl* getFrameSize)(void*, int64_t, uint64_t*) = nullptr;
    uint32_t(__cdecl* interpolateFrame)(void*, int64_t, LeapTrackingEvent*, uint64_t) = nullptr;
    uint32_t(__cdecl* setPolicyFlags)(void*, uint64_t, uint64_t) = nullptr;
    uint32_t(__cdecl* setTrackingMode)(void*, int32_t) = nullptr;  // erst ab Gemini 5

    bool load() {
        const HMODULE dll = loadLeapC();
        if (!dll) return false;
        const auto get = [dll](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(dll, name));
            return fn != nullptr;
        };
        get(setTrackingMode, "LeapSetTrackingMode");
        const bool ok = get(createConnection, "LeapCreateConnection") && get(openConnection, "LeapOpenConnection") &&
                        get(closeConnection, "LeapCloseConnection") &&
                        get(destroyConnection, "LeapDestroyConnection") &&
                        get(pollConnection, "LeapPollConnection") && get(getNow, "LeapGetNow") &&
                        get(getFrameSize, "LeapGetFrameSize") && get(interpolateFrame, "LeapInterpolateFrame") &&
                        get(setPolicyFlags, "LeapSetPolicyFlags");
        if (!ok) logLine("LeapC.dll ist unvollständig oder zu alt");
        return ok;
    }
};

namespace {

Vec3 toMeters(LeapVector v) { return {v.x * 0.001f, v.y * 0.001f, v.z * 0.001f}; }

Hand convert(const LeapHand& in) {
    Hand h;
    h.left = in.type == 0;
    h.confidence = 1;  // Ultraleap füllt das Feld nicht, jede gemeldete Hand ist gemessen
    h.palm = toMeters(in.palm.position);
    h.palmNormal = normalizeOr({in.palm.normal.x, in.palm.normal.y, in.palm.normal.z}, {0, -1, 0});
    for (int f = 0; f < kFingers; ++f) {
        h.joints[f][0] = toMeters(in.digits[f].bones[0].prev);
        for (int b = 0; b < kFingerBones; ++b) {
            h.joints[f][b + 1] = toMeters(in.digits[f].bones[b].next);
            h.radius[f][b] = in.digits[f].bones[b].width * 0.0005f;
        }
    }
    h.elbow = toMeters(in.arm.prev);
    h.wrist = toMeters(in.arm.next);
    h.armRadius = in.arm.width * 0.0005f;
    return h;
}

HandFrame convert(const LeapTrackingEvent& event) {
    // Höchstens eine linke und eine rechte Hand; bei Doppelten gewinnt die länger sichtbare.
    const LeapHand* best[2] = {};
    for (uint32_t i = 0; i < event.handCount; ++i) {
        const LeapHand& h = event.hands[i];
        const LeapHand*& slot = best[h.type == 0 ? 0 : 1];
        if (!slot || h.visibleTime > slot->visibleTime) slot = &h;
    }
    HandFrame frame;
    for (const LeapHand* h : best) {
        if (h) frame.hands[frame.count++] = convert(*h);
    }
    return frame;
}

Vec3 vec(const float (&v)[3]) { return {v[0], v[1], v[2]}; }

HandFrame convert(const hand_stream::Data& data) {
    HandFrame frame;
    for (int side = 0; side < 2; ++side) {
        const hand_stream::Hand& in = data.hands[side];
        if (in.source == hand_stream::kMissing) continue;
        Hand& h = frame.hands[frame.count++];
        h.left = side == 0;
        h.confidence = in.source == hand_stream::kMeasured ? 1.0f : 0.5f;
        h.palm = vec(in.palm);
        h.palmNormal = normalizeOr(vec(in.palmNormal), {0, -1, 0});
        for (int f = 0; f < kFingers; ++f) {
            for (int j = 0; j < kFingerJoints; ++j) h.joints[f][j] = vec(in.joints[f][j]);
            for (int b = 0; b < kFingerBones; ++b) h.radius[f][b] = in.radius[f][b];
        }
        h.wrist = vec(in.wrist);
        h.elbow = vec(in.elbow);
        h.armRadius = in.armRadius;
    }
    return frame;
}

}  // namespace

LeapSource::LeapSource() : m_api(std::make_unique<LeapApi>()) {}
LeapSource::~LeapSource() { stop(); }

void LeapSource::start() {
    if (m_thread.joinable()) return;
    m_stop = false;
    m_thread = std::thread([this] { run(); });
}

void LeapSource::stop() {
    m_stop = true;
    if (m_thread.joinable()) m_thread.join();
    m_state = LeapState::Off;
}

void LeapSource::applyTrackingMode() {
    m_appliedMount = m_mount;
    const bool headset = m_appliedMount == MountType::Headset;
    constexpr uint64_t kBackgroundFrames = 1, kOptimizeHmd = 4;
    // Daten auch dann empfangen, wenn ein anderes Fenster im Vordergrund ist.
    m_api->setPolicyFlags(m_connection, kBackgroundFrames | (headset ? kOptimizeHmd : 0), headset ? 0 : kOptimizeHmd);
    if (m_api->setTrackingMode) m_api->setTrackingMode(m_connection, headset ? 1 : 0);
}

void LeapSource::run() {
    const auto pause = [this](int ms) {
        for (int i = 0; i < ms / 50 && !m_stop; ++i) Sleep(50);
    };
    while (!m_stop && !m_api->load()) {
        m_state = LeapState::SoftwareMissing;
        pause(3000);
    }
    if (m_stop) return;
    m_state = LeapState::ServiceMissing;

    void* connection = nullptr;
    while (m_api->createConnection(nullptr, &connection) != kLeapSuccess ||
           m_api->openConnection(connection) != kLeapSuccess) {
        logLine("Ultraleap: Verbindung konnte nicht angelegt werden");
        if (connection) m_api->destroyConnection(connection);
        connection = nullptr;
        pause(3000);
        if (m_stop) return;
    }
    {
        const std::lock_guard lock(m_mutex);
        m_connection = connection;
    }
    logLine("Ultraleap: LeapC geladen, warte auf Dienst");

    while (!m_stop) {
        LeapMessage msg{sizeof(LeapMessage)};
        const uint32_t result = m_api->pollConnection(connection, 100, &msg);
        if (result != kLeapSuccess) {
            if (result != kLeapTimeout) pause(100);
            continue;
        }
        switch (msg.type) {
            case kLeapConnection:
                logLine("Ultraleap: mit Dienst verbunden");
                m_state = LeapState::SensorMissing;
                applyTrackingMode();
                break;
            case kLeapConnectionLost:
                logLine("Ultraleap: Dienst getrennt");
                m_state = LeapState::ServiceMissing;
                break;
            case kLeapDevice:
                logLine("Ultraleap: Sensor gefunden");
                m_state = LeapState::Ready;
                applyTrackingMode();
                break;
            case kLeapDeviceLost:
                logLine("Ultraleap: Sensor getrennt");
                m_state = LeapState::SensorMissing;
                break;
            case kLeapTracking: {
                m_state = LeapState::Ready;
                const auto& event = *static_cast<const LeapTrackingEvent*>(msg.event);
                const HandFrame frame = convert(event);
                if (m_listener) m_listener(frame, clampf(static_cast<float>(m_api->getNow() - event.timestamp) * 1e-6f, 0, 0.1f));
                const std::lock_guard lock(m_mutex);
                m_latest = frame;
                m_latestTime = m_api->getNow();
                break;
            }
            default: break;
        }
        if (m_mount != m_appliedMount) applyTrackingMode();
    }

    const std::lock_guard lock(m_mutex);
    m_connection = nullptr;
    m_latest = {};
    m_latestTime = 0;
    m_api->closeConnection(connection);
    m_api->destroyConnection(connection);
}

HandFrame LeapSource::sample(float predictionMs) {
    const std::lock_guard lock(m_mutex);
    hand_stream::Data steady;
    const bool steadied = m_steady.read(predictionMs, steady);
    if (std::exchange(m_steadied, steadied) != steadied) logLine("Hände: %s", steadied ? "kommen vom Hand-Stabilisator" : "kommen wieder direkt vom Sensor");
    if (steadied) return convert(steady);
    if (!m_connection || !m_latestTime) return {};
    const int64_t now = m_api->getNow();  // Mikrosekunden
    if (now - m_latestTime > 150'000) return {};  // Sensor liefert nichts mehr

    // Der Dienst rechnet die Hände auf den gewünschten Zeitpunkt um. Ohne das würden
    // Sensor- und Brillentakt gegeneinander ruckeln.
    const int64_t target = now + static_cast<int64_t>(predictionMs * 1000.0f);
    uint64_t size = 0;
    if (m_api->getFrameSize(m_connection, target, &size) == kLeapSuccess && size >= sizeof(LeapTrackingEvent)) {
        m_buffer.resize((size + 7) / 8);
        auto* event = reinterpret_cast<LeapTrackingEvent*>(m_buffer.data());
        if (m_api->interpolateFrame(m_connection, target, event, size) == kLeapSuccess) {
            // Taucht eine Hand gerade erst wieder auf, kennt der Dienst sie nur in der letzten Messung.
            const HandFrame frame = convert(*event);
            return frame.count < m_latest.count && now - m_latestTime < 60'000 ? m_latest : frame;
        }
    }
    return m_latest;
}

}  // namespace vra
