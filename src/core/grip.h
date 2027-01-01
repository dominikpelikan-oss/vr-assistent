// Lässt eine gemessene Hand das Lenkrad im Spiel sauber greifen.
//
// Der Sensor sieht beim Greifen meist nur den Handrücken und schätzt die Finger, und das echte
// Lenkrad steht nie genau dort, wo das virtuelle steht. Hält der Fahrer fest, rückt die Hand
// deshalb auf den Griff, und jeder Finger schließt sich so weit, bis er aufliegt. Eine offene
// oder entfernte Hand bleibt genau so, wie sie gemessen wurde.
#pragma once

#include "core/hand.h"
#include "core/wheel.h"

namespace vra {

// Handfestes Bezugssystem: Ursprung zwischen den Knöcheln, x = quer zur Hand, y = aus dem
// Handrücken heraus, -z = zu den Fingern.
Pose handFrame(const Hand& h);
// Wie weit Mittel-, Ring- und kleiner Finger gebeugt sind (Radiant). Gestreckt etwa 0, Faust über 1.
float handCurl(const Hand& h);

class WheelGrip {
public:
    // wheel: Lage im selben Bezugssystem wie die Hand, samt Lenkeinschlag.
    Hand apply(const Hand& measured, const WheelShape& shape, const Pose& wheel, float scale, float dt);
    void reset() { *this = {}; }
    bool holding() const { return m_holding; }
    bool inReach() const { return m_near; }      // am Griff, auch wenn die Finger offen gemessen werden
    const Pose& rest() const { return m_rest; }  // nur gültig, solange holding()

private:
    bool m_holding = false, m_near = false;
    float m_amount = 0;  // 0 = wie gemessen, 1 = fest am Griff
    Pose m_rest;         // Hand am Griff, im Bezugssystem des Lenkrads
};

}  // namespace vra
