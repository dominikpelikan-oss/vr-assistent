// Eine Hand des Fahrers, wie sie im Spiel erscheinen soll, auch wenn der Sensor sie nicht sieht.
//
// Gemessen: Die Hand ist dort, wo der Sensor sie sieht, und greift am Lenkrad sauber zu (grip.h).
// Verloren: Sie kehrt ans Lenkrad zurück und hält es fest, bis sie wieder gesehen wird.
// Beim Schalten zieht sie die Wippe ihrer Seite, ob sie gerade gemessen wird oder nicht.
#pragma once

#include <cstdint>

#include "core/grip.h"

namespace vra {

// Erkennt am Gang aus der Telemetrie, dass geschaltet wurde.
class ShiftWatch {
public:
    int update(bool driving, int gear, float dt);  // 1: hochgeschaltet, -1: herunter, 0: nichts
private:
    bool m_known = false;
    int m_gear = 0;
    float m_neutral = 0;  // so lange steht der Leerlauf schon an
};

// Bewegung eines Fingers zur Schaltwippe und zurück.
class PaddlePull {
public:
    void pull() { m_waiting = std::min(m_waiting + 1, 2); }  // mehr staut sich nicht an
    // hand und wheel im selben Bezugssystem. atWheel: nur dort erreicht die Hand die Wippe.
    Hand apply(const Hand& hand, const WheelShape& shape, const Pose& wheel, float scale, bool atWheel, float dt);

private:
    int m_waiting = 0;
    int m_first = 1;     // oberster der beiden ziehenden Finger
    float m_reach = 0;   // 0 = am Griff, 1 = Finger liegt hinter der Wippe
    float m_stroke = 0;  // Rest des laufenden Zugs in Sekunden
    float m_linger = 0;  // so lange bleibt der Finger noch liegen
};

// Merkt sich, zu welcher Taste der Buttonbox eine Hand gerade unterwegs ist.
class KeyReach {
public:
    int update(uint32_t pressed, float dt);  // ein Bit je Taste; Ergebnis: Nummer der Taste oder -1
private:
    uint32_t m_before = ~0u;
    int m_key = -1;
    float m_since = 0, m_loose = 0;
};

// Eine gedrückte Taste im Raum.
struct KeyPress {
    int key = 0;
    Vec3 tip;        // dort liegt die Spitze des Zeigefingers
    Vec3 out, up;    // aus der Taste heraus und zur oberen Tastenreihe
    bool down = true;
};

// Lenkrad, an dem die Hände halten können.
struct WheelHold {
    const WheelShape* shape;
    Pose wheel;    // samt Lenkeinschlag
    Pose column;   // ohne Lenkeinschlag: dreht sich nicht mit
    float scale = 1;
};

class DriverHand {
public:
    struct Options {
        bool keep = false;    // verlorene Hand am Lenkrad halten
        bool shift = false;   // Schaltbewegung zeigen
    };
    // measured: nullptr, solange der Sensor die Hand nicht sieht. hold: nullptr ohne bekanntes Lenkrad.
    // Ergebnis: ob die Hand da ist. Sonst bleibt sie, wo sie war, und darf verschwinden.
    // press: diese Taste soll die Hand drücken, solange der Sensor sie nicht sieht.
    bool update(bool left, const Hand* measured, const WheelHold* hold, Options options, float dt, const KeyPress* press = nullptr);
    void pullPaddle() { m_paddle.pull(); }
    void reset() { *this = {}; }

    const Hand& shown() const { return m_shown; }
    const Hand& live() const { return m_live; }        // zuletzt gemessen, am Griff zurechtgerückt
    bool holding() const { return m_grip.holding(); }  // gemessene Hand hält das Lenkrad
    bool parked() const { return m_parked; }           // nicht gemessen, am Lenkrad abgelegt
    bool pressing() const { return m_key >= 0; }       // nicht gemessen, an der Buttonbox

private:
    void startBlend(const WheelHold* hold, bool turns, float seconds);

    WheelGrip m_grip;
    PaddlePull m_paddle;
    Hand m_live, m_base, m_shown;  // im Raum; base: noch ohne Schaltbewegung
    Hand m_rest;                   // abgelegte Hand, im Bezugssystem des Lenkrads
    const WheelShape* m_restShape = nullptr;  // und für welches Lenkrad sie gilt
    float m_restScale = 0;
    Vec3 m_elbow;                  // dazu der Ellbogen, der nicht mitlenkt, im Bezugssystem der Lenksäule
    Hand m_from;                   // Beginn eines weichen Übergangs, am Lenkrad oder im Raum
    bool m_fromTurns = false;
    float m_blend = 1, m_blendSeconds = 1;
    bool m_known = false, m_parked = false;
    int m_key = -1;    // Taste, die sie gerade drückt
    float m_lift = 0;  // so hoch schwebt der Finger darüber
    float m_lost = 0;  // so lange fehlt die Messung
};

// Hand, die das Lenkrad auf ihrer Seite hält, im Bezugssystem des Lenkrads. own: Maße der echten Hand,
// at: Griffstelle als Lage der Hand (handFrame); fehlt sie, gilt die Viertel-vor- bzw. -nach-Position.
Hand restingHand(const WheelShape& shape, float scale, bool left, const Hand* own, const Pose* at);

// Hand, die mit dem Zeigefinger eine Taste drückt. own: Maße der echten Hand, elbow: von dort kommt der Arm.
Hand pressingHand(bool left, const Hand* own, const KeyPress& press, Vec3 elbow);

// Übergang zwischen zwei Haltungen, bei dem die Hand ihre Maße behält.
Hand blendHands(const Hand& a, const Hand& b, float t);

// Hand mit gebeugten Fingern (Winkel je Gelenk, Radiant, negativ = zur Handfläche) und ihr Spiegelbild.
Hand curledHand(float fingers, float thumb);
Hand mirroredHand(Hand h);
// Rechte Hand (oder ihr Spiegelbild) auf Viertel-nach- bzw. Viertel-vor-Position, um error neben dem Griff.
Hand handAtWheel(const Hand& right, bool left, const WheelShape& shape, float scale, Vec3 error);

}  // namespace vra
