#include "stabil/sensor_hints.h"

#include <type_traits>
#include <vector>

#include "win/common.h"
#include "win/leap_source.h"
#include "win/leapc_types.h"

namespace vra {

void SensorHints::start() {
    if (m_thread.joinable()) return;
    m_stop = false;
    m_thread = std::thread([this] { run(); });
}

void SensorHints::stop() {
    m_stop = true;
    if (m_thread.joinable()) m_thread.join();
}

void SensorHints::run() {
    const auto pause = [this](int ms) {
        for (int i = 0; i < ms / 50 && !m_stop; ++i) Sleep(50);
    };
    HMODULE dll = nullptr;
    while (!m_stop && !(dll = loadLeapC())) pause(3000);
    if (m_stop) return;

    uint32_t(__cdecl * createConnection)(const LeapConnectionConfig*, void**) = nullptr;
    uint32_t(__cdecl * openConnection)(void*) = nullptr;
    void(__cdecl * closeConnection)(void*) = nullptr;
    void(__cdecl * destroyConnection)(void*) = nullptr;
    uint32_t(__cdecl * pollConnection)(void*, uint32_t, LeapMessage*) = nullptr;
    uint32_t(__cdecl * openDevice)(LeapDeviceRef, void**) = nullptr;
    void(__cdecl * closeDevice)(void*) = nullptr;
    uint32_t(__cdecl * subscribeEvents)(void*, void*) = nullptr;
    uint32_t(__cdecl * setDeviceHints)(void*, void*, const char**) = nullptr;
    uint32_t(__cdecl * checkLicense)(void*, const char*, bool*) = nullptr;
    const auto get = [dll](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(dll, name));
        return fn != nullptr;
    };
    get(checkLicense, "LeapCheckLicenseFlag");
    if (!get(createConnection, "LeapCreateConnection") || !get(openConnection, "LeapOpenConnection") || !get(closeConnection, "LeapCloseConnection") ||
        !get(destroyConnection, "LeapDestroyConnection") || !get(pollConnection, "LeapPollConnection") || !get(openDevice, "LeapOpenDevice") ||
        !get(closeDevice, "LeapCloseDevice") || !get(subscribeEvents, "LeapSubscribeEvents") || !get(setDeviceHints, "LeapSetDeviceHints")) {
        logLine("Ultraleap: Diese Version kennt keine Wünsche an die Erkennung");
        m_state = HintState::Unsupported;
        return;
    }

    // Wünsche nimmt der Dienst nur von Programmen an, die mit mehreren Sensoren umgehen können.
    constexpr uint32_t kMultiDeviceAware = 1;
    void* connection = nullptr;
    while (!m_stop) {
        bool open = false;
        for (const uint32_t size : {20u, 16u}) {  // ältere Versionen kennen das letzte Feld nicht
            const LeapConnectionConfig config{size, kMultiDeviceAware, nullptr, 0};
            if (createConnection(&config, &connection) == kLeapSuccess && openConnection(connection) == kLeapSuccess) {
                open = true;
                break;
            }
            if (connection) destroyConnection(connection);
            connection = nullptr;
        }
        if (open) break;
        pause(3000);
    }
    if (!connection) return;

    std::vector<void*> devices;
    int applied = 0;
    const auto apply = [&] {
        applied = m_wanted;
        std::vector<const char*> hints;  // das Wichtigste zuerst
        if (applied & 1) hints.push_back("hand_on_object");
        if (applied & 2) hints.push_back("high_background_illumination");
        if (applied) hints.push_back("high_hand_fidelity");
        hints.push_back(nullptr);
        bool ok = true;
        for (void* device : devices) {
            const uint32_t result = setDeviceHints(connection, device, hints.data());
            logLine("Ultraleap: Wünsche%s%s%s: 0x%08X", applied & 1 ? " hand_on_object" : "", applied & 2 ? " high_background_illumination" : "",
                    applied ? " high_hand_fidelity" : " (keine)", result);
            ok &= result == kLeapSuccess;
        }
        m_state = devices.empty() ? HintState::Waiting : ok ? HintState::Active : HintState::Refused;
    };
    const auto forget = [&] {
        for (void* device : devices) closeDevice(device);
        devices.clear();
        m_state = HintState::Waiting;
    };
    while (!m_stop) {
        LeapMessage msg{sizeof(LeapMessage)};
        const uint32_t result = pollConnection(connection, 100, &msg);
        if (result != kLeapSuccess && result != kLeapTimeout) pause(100);
        if (result == kLeapSuccess) {
            if (msg.type == kLeapDevice && msg.event) {
                void* device = nullptr;
                if (openDevice(static_cast<const LeapDeviceEvent*>(msg.event)->device, &device) == kLeapSuccess) {
                    subscribeEvents(connection, device);
                    devices.push_back(device);
                    bool licensed = false;
                    if (checkLicense && checkLicense(connection, "Hyperion", &licensed) == kLeapSuccess) m_hyperion = licensed;
                    logLine("Ultraleap: Sensor gefunden, Hyperion: %s", m_hyperion < 0 ? "unbekannt" : m_hyperion ? "ja" : "nein");
                    apply();
                }
            } else if (msg.type == kLeapConnectionLost || msg.type == kLeapDeviceLost) {
                forget();
            }
        }
        if (!devices.empty() && applied != m_wanted) apply();
    }
    forget();
    closeConnection(connection);
    destroyConnection(connection);
}

}  // namespace vra
