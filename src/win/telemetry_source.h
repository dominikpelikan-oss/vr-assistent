// Zugriff auf die Telemetrie, die iRacing anderen Programmen über die offizielle Schnittstelle
// (irsdk) bereitstellt. Nur lesend.
#pragma once

#include <mutex>

#include "core/telemetry.h"
#include "win/common.h"

namespace vra {

class TelemetrySource {
public:
    ~TelemetrySource();
    void refresh();   // gelegentlich, abseits des Bildtakts: verbinden und Auto bestimmen
    CarState read();  // in jedem Bild
    PitState readPit();
    DashState readDash();
    std::string describe();  // siehe describeTelemetry

private:
    std::mutex m_mutex;
    HANDLE m_mapping = nullptr;
    std::span<const uint8_t> m_memory;
    TelemetryLayout m_layout;
};

}  // namespace vra
