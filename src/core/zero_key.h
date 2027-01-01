// Unterscheidet die Tasten 0 und 00 eines Nummernpads.
//
// 00 hat keinen eigenen Tastencode: Das Pad schickt zweimal kurz hintereinander die 0, viel schneller, als ein
// Finger tippen kann. Ob es 0 oder 00 war, steht deshalb erst nach kDouble fest.
#pragma once

#include <array>
#include <optional>

namespace vra {

class ZeroKey {
public:
    static constexpr double kDouble = 0.05;    // so dicht folgen die beiden Nullen höchstens aufeinander, Sekunden
    static constexpr double kShortest = 0.06;  // so lange gilt eine Taste mindestens als gedrückt, sonst übersieht iRacing sie

    struct Change {
        int key;  // 0 oder kPadDoubleZero
        bool down;
    };
    // Die 0 wurde gedrückt oder losgelassen. Wiederholungen beim Halten zählen nicht.
    void event(bool down, double now);
    // Der nächste feststehende Druck, der Reihe nach. Aufrufen, bis nichts mehr kommt, und solange busy() gilt.
    std::optional<Change> next(double now);
    bool busy() const { return m_waiting || m_key >= 0 || m_count > 0; }

private:
    void advance(double now);
    void press(int key, double now);
    void release();
    void push(Change change);

    bool m_down = false;     // wie die Taste gerade wirklich steht
    bool m_waiting = false;  // gedrückt, aber noch unklar, ob 0 oder 00
    int m_key = -1;          // gilt gerade als gedrückt
    double m_first = 0, m_pressed = 0;
    std::array<Change, 8> m_queue{};
    size_t m_count = 0;
};

}  // namespace vra
