// VR-Sitzung für das Hauptmenü: zeigt iRacing-Fenster oder Desktop als Leinwand in der Brille.
// Läuft nur, solange keine iRacing-Simulation aktiv ist, denn die Brille gehört immer genau
// einem Programm.
#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#include "app/capture.h"
#include "core/hand_mesh.h"
#include "win/leap_source.h"

namespace vra {

struct MenuStatus {
    enum class State { Off, Waiting, Running } state = State::Off;
    bool visible = false;     // Bild wird gerade in der Brille angezeigt
    bool captureFailed = false;  // Windows liefert kein Bild vom Fenster oder Bildschirm
    std::string message;      // Grund, falls es nicht klappt
    std::string runtime;      // z. B. "Pimax OpenXR"
    std::string headset;
};

class MenuSession {
public:
    MenuSession(LeapSource& leap, const HandMesh& mesh);
    ~MenuSession();

    void setWanted(bool wanted);
    void setConfig(const Config& config);
    void setTarget(const CaptureTarget& target);
    void recenter() { m_recenter = true; }
    MenuStatus status() const;

private:
    struct Xr;

    void threadMain();
    std::string runOnce();  // leerer Text = regulär beendet, sonst Fehlermeldung
    std::string connect(Xr& xr);
    std::string frameLoop(Xr& xr);
    void setStatus(MenuStatus::State state, const std::string& message);

    LeapSource& m_leap;
    const HandMesh& m_mesh;
    std::thread m_thread;
    mutable std::mutex m_mutex;  // schützt m_status, m_config, m_target
    std::condition_variable m_wake;
    MenuStatus m_status;
    std::string m_offered;  // Erweiterungen der Laufzeit, fürs Protokoll
    Config m_config;
    CaptureTarget m_target;
    std::atomic<bool> m_quit{false};
    std::atomic<bool> m_wanted{false};
    std::atomic<bool> m_recenter{false};
};

}  // namespace vra
