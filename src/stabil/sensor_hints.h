// Sagt dem Ultraleap-Dienst, wofür die Hände gebraucht werden, damit er das passende Verfahren wählt.
//
// Der Dienst wertet die Wünsche aller verbundenen Programme aus. Deshalb hilft das auch Programmen, die
// selbst nichts davon wissen. Eine eigene Verbindung dafür lässt die zum Auslesen der Hände unberührt.
#pragma once

#include <atomic>
#include <thread>

namespace vra {

enum class HintState : int {
    Waiting,      // kein Dienst oder kein Sensor
    Unsupported,  // die installierte Ultraleap-Software kennt keine Wünsche
    Active,       // angenommen
    Refused,      // abgelehnt
};

class SensorHints {
public:
    ~SensorHints() { stop(); }
    void start();
    void stop();
    // holding: Hände halten etwas, hier das Lenkrad. bright: viel Infrarotlicht, etwa von der Sonne.
    void want(bool holding, bool bright) { m_wanted = (holding ? 1 : 0) | (bright ? 2 : 0); }
    HintState state() const { return m_state; }
    // Das Verfahren für haltende Hände gibt es nur mit Hyperion. -1: noch unbekannt
    int hyperion() const { return m_hyperion; }

private:
    void run();

    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::atomic<int> m_wanted{0}, m_hyperion{-1};
    std::atomic<HintState> m_state{HintState::Waiting};
};

}  // namespace vra
