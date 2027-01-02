// Liest Hände vom Ultraleap-Dienst (LeapC.dll aus der installierten Ultraleap-Software).
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "core/hand.h"
#include "stabil/hand_stream.h"

namespace vra {

struct LeapApi;

// LeapC.dll aus der installierten Ultraleap-Software, nullptr: nicht vorhanden.
HMODULE loadLeapC();

enum class LeapState : int {
    Off,
    SoftwareMissing,  // LeapC.dll nicht gefunden
    ServiceMissing,   // Dienst läuft nicht
    SensorMissing,    // Dienst läuft, aber kein Sensor angeschlossen
    Ready,
};

class LeapSource {
public:
    LeapSource();
    ~LeapSource();

    void start();
    void stop();
    void setMountType(MountType type) { m_mount = type; }
    LeapState state() const { return m_state; }
    // Bekommt jede Messung samt ihrem Alter in Sekunden, auf dem Thread des Sensors. Vor start() setzen.
    void listen(std::function<void(const HandFrame&, float)> listener) { m_listener = std::move(listener); }

    // Hände zum Zeitpunkt "jetzt + predictionMs", in Metern und Sensorachsen. Läuft der Hand-Stabilisator,
    // kommen sie von dort.
    HandFrame sample(float predictionMs);

private:
    void run();
    void applyTrackingMode();

    std::unique_ptr<LeapApi> m_api;
    std::function<void(const HandFrame&, float)> m_listener;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::atomic<LeapState> m_state{LeapState::Off};
    std::atomic<MountType> m_mount{MountType::Headset};
    MountType m_appliedMount{MountType::Headset};

    std::mutex m_mutex;  // schützt alles Folgende
    void* m_connection = nullptr;
    HandFrame m_latest;
    int64_t m_latestTime = 0;  // LeapGetNow() beim Eintreffen
    std::vector<uint64_t> m_buffer;
    hand_stream::Reader m_steady;
    bool m_steadied = false;
};

}  // namespace vra
