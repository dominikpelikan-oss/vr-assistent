// Fragt einen Knopf am Lenkrad oder an einem anderen Spielgerät ab, auch während iRacing im Vordergrund ist.
// Nur lesend (DirectInput, nicht exklusiv): iRacing bekommt den Knopf ebenso.
#pragma once

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "win/common.h"

namespace vra {

struct WheelKnob {
    std::string device;  // Kennung, siehe VoiceConfig
    std::string name;
    int button = 0;
    bool operator==(const WheelKnob&) const = default;
};

class WheelButton {
public:
    ~WheelButton() { stop(); }
    // pressed läuft im Thread dieser Klasse, einmal je Änderung.
    void start(HWND window, std::function<void(bool)> pressed);
    void stop();
    void watch(const std::optional<WheelKnob>& knob);
    void learn(bool on);                 // wartet auf irgendeinen Knopf
    std::optional<WheelKnob> learned();  // einmalig, danach ist das Lernen beendet
    bool learning() const;
    bool found() const;                  // das gewählte Gerät ist angeschlossen

private:
    void run(std::stop_token stop);

    HWND m_window = nullptr;
    std::function<void(bool)> m_pressed;
    std::jthread m_thread;
    mutable std::mutex m_mutex;  // schützt alles darunter
    std::optional<WheelKnob> m_knob, m_learned;
    bool m_learn = false, m_found = false;
};

}  // namespace vra
