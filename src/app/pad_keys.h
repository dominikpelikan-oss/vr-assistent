// Ersetzt im Rennen Tasten des Nummernpads, auf denen getauschte Funktionen oder Befehle liegen.
// iRacing bekommt dann die Taste, die zur Funktion gehört, oder den Befehl.
//
// Dafür sieht das Programm Tastendrücke, bevor Windows sie weitergibt. Es greift nur ein, wenn die
// Simulation im Vordergrund ist und eine Taste wirklich ersetzt werden muss; alles andere läuft
// unverändert durch. Ein Druck bleibt ein Druck: Es gibt keine Abfolgen und keine Wiederholungen.
#pragma once

#include <array>
#include <functional>
#include <future>
#include <mutex>
#include <thread>

#include "app/sim_commands.h"
#include "core/pad.h"
#include "win/common.h"

namespace vra {

class PadKeys {
public:
    ~PadKeys() { stop(); }
    // Wird beim Drücken und Loslassen der Sprechtaste gerufen, im eigenen Thread. Vor dem ersten update() setzen.
    void onTalk(std::function<void(bool)> talk) { m_talk = std::move(talk); }
    // simulation: Prozess von iRacing oder 0, solange kein Rennen läuft.
    void update(const PadConfig& pad, DWORD simulation);

private:
    struct Key {
        bool replace = false;
        int signal = 0, command = 0;
    };
    struct Table {
        DWORD simulation = 0;
        std::array<Key, kPadKeys> keys;
    };

    static LRESULT CALLBACK hook(int code, WPARAM wparam, LPARAM lparam);
    bool intercept(const KBDLLHOOKSTRUCT& event);
    void run(std::promise<DWORD> ready);
    void stop();
    void act(const Key& key, int index, bool down);
    void showPressed(int index, bool down);

    std::function<void(bool)> m_talk;
    std::thread m_thread;
    DWORD m_threadId = 0;
    std::mutex m_mutex;
    Table m_table;  // geschützt durch m_mutex

    // Nur im eigenen Thread:
    std::array<Key, kPadKeys> m_held;     // womit die gerade gedrückten Tasten ersetzt wurden
    std::array<bool, kPadKeys> m_passed{};  // unverändert durchgelassen, das Loslassen folgt ebenso
    LayerLink m_layer;
};

}  // namespace vra
