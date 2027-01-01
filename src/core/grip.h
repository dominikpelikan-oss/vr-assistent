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

class WheelGrip {
public:
    // wheel: Lage im selben Bezugssystem wie die Hand, samt Lenkeinschlag.
    Hand apply(const Hand& measured, const WheelShape& shape, const Pose& wheel, float scale, float dt);
    void reset() { *this = {}; }
    bool holding() const { return m_holding; }

private:
    bool m_holding = false;
    float m_amount = 0;  // 0 = wie gemessen, 1 = fest am Griff
    Pose m_rest;         // Hand am Griff, im Bezugssystem des Lenkrads
};

}  // namespace vra
