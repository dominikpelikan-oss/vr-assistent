// "Fenster" in der Luft, durch das eine Hand zu sehen ist.
//
// Statt ganze Augenbilder zu übertragen, wird je Hand ein kleines, im Raum feststehendes
// Rechteck an die OpenXR-Laufzeit übergeben. Für jedes Auge wird die Hand so gerendert, wie
// sie durch dieses Rechteck erscheint. Weil es an der Position der Hand steht, bleibt das Bild
// auch bei der Kopfbewegungs-Korrektur der Laufzeit an der richtigen Stelle.
#pragma once

#include <optional>
#include <span>

#include "core/hand.h"
#include "core/math.h"

namespace vra {

constexpr float kShadowAspect = 1.5f;  // siehe core/shadow.h

struct HoloPoint {
    Vec3 p;
    float margin = 0;      // Abstand bis zur Oberfläche
    float mayCut = 0;      // Liegt der Punkt näher am Auge, darf er fehlen. 0: nie
};

struct HoloWindow {
    Pose pose;             // Mitte; +z zeigt zum Betrachter (wie XrCompositionLayerQuad)
    float halfSize = 0;    // halbe Höhe, 0 = noch nicht gesetzt
    float aspect = 1;      // Breite zu Höhe
    float halfWidth() const { return halfSize * aspect; }

    // Setzt das Fenster nur dann neu, wenn die Hand nicht mehr gut hineinpasst. Mit Unterarm ist es
    // doppelt so breit wie hoch und liegt längs des Arms. Rückgabe: true, wenn es versetzt wurde.
    bool update(const Hand& hand, const Vec3 (&eyes)[2], bool forearm = false);
    // Dasselbe für beliebige Punkte. focus: in dieser Tiefe steht das Fenster. along: Richtung der langen Seite.
    bool cover(std::span<const HoloPoint> points, const Vec3 (&eyes)[2], float aspect, Vec3 focus, std::optional<Vec3> along);

    // Sichtfeld-Projektion eines Auges durch das Fenster (Bezugssystem -> Clip-Raum).
    // false, wenn das Auge hinter dem Fenster liegt.
    bool projection(Vec3 eye, Mat44& out) const;

private:
    bool fits(std::span<const HoloPoint> points, const Vec3 (&eyes)[2], float aspect, Vec3 focus) const;
    bool project(Vec3 eye, Vec3 point, float& u, float& v, float& scale, float nearest) const;
};

}  // namespace vra
