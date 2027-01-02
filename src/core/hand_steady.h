// Macht aus den Messungen des Sensors einen gleichmäßigen Strom von Händen.
//
// Der Sensor zittert, verliert Hände für Sekundenbruchteile und verwechselt sie manchmal. Hier wird
// geglättet, ohne dass schnelle Bewegungen nachhängen, und Lücken werden überbrückt:
//  - Halten beide Hände dasselbe, etwa das Lenkrad, bewegen sie sich wie ein starrer Körper. Fehlt eine,
//    verrät die andere, wo sie ist, auch wenn sich dabei Kopf und Lenkrad bewegen.
//  - Sind Finger oder Handfläche falsch erkannt, der Unterarm aber nicht, folgt die Hand dem Unterarm.
//  - Sonst läuft die Bewegung noch kurz aus.
// Alles in Sensorkoordinaten: Mehr als der Sensor weiß dieses Verfahren nicht.
#pragma once

#include "core/hand.h"

namespace vra {

enum class HandSource : int {
    None,      // fehlt
    Measured,  // gemessen
    Arm,       // nur der Unterarm ist glaubwürdig, der Rest stammt aus früheren Messungen
    Bridged,   // nicht gemessen
};

struct SteadyHand {
    HandSource source = HandSource::None;
    Hand hand;
    Vec3 velocity, spin;  // m/s und rad/s, Drehung um hand.palm
};

class HandSteady {
public:
    // Eine Messung des Sensors. dt: Sekunden seit der vorigen.
    void update(const HandFrame& measured, float dt);
    const SteadyHand& hand(int side) const { return m_tracks[side].out; }  // 0 links, 1 rechts
    void reset() { *this = {}; }

private:
    struct Track {
        bool known = false;
        Pose frame;        // geglättete Lage (handFrame)
        Vec3 velocity, spin;
        Hand shape;        // Haltung im Bezugssystem der Hand
        bool led = false;  // die andere Hand führt sie gerade
        float gap = 0;     // so lange fehlt schon eine brauchbare Messung
        float seen = 0;    // so lange ist die Hand nach dem Verschwinden wieder da
        float odd = 0;     // so lange widerspricht die Messung schon dem, was zu erwarten war
        Hand strange;      // und das war sie zuletzt
        Pose lag;          // Rest eines Sprungs, der noch ausgeglichen wird
        SteadyHand out;
    };

    Pose expected(const Track& t, float dt) const;
    void begin(Track& t, const Hand& measured);
    void follow(Track& t, const Pose& place, const Hand* shape, float dt);
    void bridge(Track& t, const Track& other, bool left, float dt);
    void publish(Track& t, HandSource source, float dt);
    void couple(float dt);

    Track m_tracks[2];
    Pose m_between;          // rechte Hand, von der linken aus gesehen
    float m_together = 0;    // so lange halten beide schon dasselbe
    float m_curls[2] = {};   // und so fest
    float m_swapped = 0;     // so lange erscheint eine Hand schon an der Stelle der anderen
};

}  // namespace vra
