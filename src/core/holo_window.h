// "Fenster" in der Luft, durch das eine Hand zu sehen ist.
//
// Statt ganze Augenbilder zu übertragen, wird je Hand ein kleines, im Raum feststehendes
// Rechteck an die OpenXR-Laufzeit übergeben. Für jedes Auge wird die Hand so gerendert, wie
// sie durch dieses Rechteck erscheint. Weil es an der Position der Hand steht, bleibt das Bild
// auch bei der Kopfbewegungs-Korrektur der Laufzeit an der richtigen Stelle.
#pragma once

#include "core/hand.h"
#include "core/math.h"

namespace vra {

struct HoloWindow {
    Pose pose;             // Mitte; +z zeigt zum Betrachter (wie XrCompositionLayerQuad)
    float halfSize = 0;    // quadratisch, 0 = noch nicht gesetzt

    // Setzt das Fenster nur dann neu, wenn die Hand nicht mehr gut hineinpasst.
    // Rückgabe: true, wenn es versetzt wurde.
    bool update(const Hand& hand, const Vec3 (&eyes)[2]);

    // Sichtfeld-Projektion eines Auges durch das Fenster (Bezugssystem -> Clip-Raum).
    // false, wenn das Auge hinter dem Fenster liegt.
    bool projection(Vec3 eye, Mat44& out) const;

private:
    bool fits(const Hand& hand, const Vec3 (&eyes)[2]) const;
    bool project(Vec3 eye, Vec3 point, float& u, float& v, float& scale) const;
};

}  // namespace vra
