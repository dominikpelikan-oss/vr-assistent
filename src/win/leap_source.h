// Liest Hände vom Ultraleap-Dienst (LeapC.dll aus der installierten Ultraleap-Software).
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "core/hand.h"

namespace vra {

struct LeapApi;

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

    // Hände zum Zeitpunkt "jetzt + predictionMs", in Metern und Sensorachsen.
    HandFrame sample(float predictionMs);

private:
    void run();
    void applyTrackingMode();

    std::unique_ptr<LeapApi> m_api;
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
};

}  // namespace vra
