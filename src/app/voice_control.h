// Sprachsteuerung: hört zu, solange die Sprechtaste gehalten wird, führt den Befehl aus und antwortet
// in der Brille und mit Stimme. Das Mikrofon ist nur offen, solange die Taste gedrückt ist.
#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/voice.h"
#include "win/common.h"

namespace vra {

struct VoiceStatus {
    enum class State { Off, Starting, Ready, NoLanguage, NoMicrophone, Failed } state = State::Off;
    bool listening = false;
    bool voice = true;    // Windows hat eine deutsche Stimme
    int level = 0;        // Lautstärke am Mikrofon, 0 bis 100
    std::string heard;    // zuletzt erkannter Satz
    std::string answer;
    std::vector<std::string> microphones;
};

class VoiceControl {
public:
    enum Source { Pad = 1, Wheel = 2, Window = 4 };  // wer die Sprechtaste hält

    ~VoiceControl() { stop(); }
    // show: soll Hände oder Buttonbox zeigen oder ausblenden; läuft im Thread dieser Klasse.
    void start(std::function<void(VoiceAction, bool)> show);
    void stop();
    // ready: Erkennung bereithalten. simulation: Prozess von iRacing oder 0, dann wird nichts ausgeführt.
    void update(const Config& config, DWORD simulation, bool ready);
    void hold(Source source, bool down);  // aus jedem Thread, kehrt sofort zurück
    VoiceStatus status() const;

private:
    struct Wanted {
        bool ready = false;
        VoiceConfig config;
        std::vector<VoicePhrase> phrases;
        DWORD simulation = 0;
    };
    void run();

    std::function<void(VoiceAction, bool)> m_show;
    std::thread m_thread;
    HANDLE m_wake = nullptr;
    mutable std::mutex m_mutex;  // schützt alles darunter
    Wanted m_wanted;
    VoiceStatus m_status;
    int m_held = 0;
    unsigned m_presses = 0;
    bool m_stop = false;
};

}  // namespace vra
