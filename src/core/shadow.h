// Schatten der Hände und Unterarme: woher das Licht kommt und wohin sie fallen können.
#pragma once

#include <span>

#include "core/hand.h"
#include "core/holo_window.h"
#include "core/light.h"

namespace vra {

// Das Licht, das die Hände abhalten. Im geschlossenen Auto und bei Wolken kommt es aus einem großen Teil
// des Himmels, der Schatten wird dann mit dem Abstand schnell weich und schwach.
struct ShadowLight {
    Vec3 direction;       // zum Licht
    float strength = 0;   // 0 bis 1: so viel dunkler wird es höchstens
    float spread = 0;     // Breite des weichen Rands je Meter Abstand
    float reach = 0;      // ab diesem Abstand ist nichts mehr zu sehen, Meter
};
ShadowLight shadowLight(const SceneLight& light);

// Blick der Sonne auf die Hände: quadratischer Ausschnitt, ohne Perspektive.
struct LightView {
    Vec3 x, y, toLight, center;
    float half = 0;   // halbe Kantenlänge, Meter
    float depth = 0;  // erfasste Tiefe insgesamt, Meter
    Mat44 projection() const;  // Tiefe 0 = der Sonne am nächsten, 1 = am weitesten weg
};
LightView lightView(std::span<const Hand> hands, Vec3 toLight, bool forearms);

// Fenster, durch das alle Stellen zu sehen sind, auf die ein Schatten fallen kann.
bool updateShadowWindow(HoloWindow& window, std::span<const Hand> hands, const ShadowLight& light, bool forearms, const Vec3 (&eyes)[2]);

}  // namespace vra
