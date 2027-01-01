// Externes Nummernpad, das im Spiel als Buttonbox erscheint: Tastenfeld und Lage im Raum.
//
// Bezugssystem des Pads: Ursprung in der Mitte der Tastenfläche, x = rechts, y = zur Num-Reihe,
// z = aus den Tasten heraus zum Betrachter.
#pragma once

#include <span>

#include "core/config.h"
#include "core/math.h"

namespace vra {

struct PadKey {
    const char* name;  // Beschriftung auf der echten Taste
    float x, y;        // Mitte in mm
    float width, height;
};
// Reihenfolge wie PadConfig::buttons.
std::span<const PadKey, kPadKeys> padKeys();
constexpr int kPadComma = 10, kPadEnter = 11, kPadPlus = 12, kPadMinus = 13, kPadTimes = 14, kPadDivide = 15, kPadNumLock = 16;

constexpr float kPadPitch = 19.05f;  // genormter Tastenabstand in mm
constexpr float kPadMargin = 7;      // Rand des Gehäuses
constexpr float kPadWidth = 4 * kPadPitch + 2 * kPadMargin, kPadHeight = 5 * kPadPitch + 2 * kPadMargin;

Pose padPose(const PadPlacement& placement);
// Mitte einer Taste im Raum.
Vec3 padKeyPoint(const PadPlacement& placement, int key);

// Eine Taste wurde gedrückt, während die gemessene Fingerspitze an dieser Stelle war.
struct PadTap {
    int key = 0;
    Vec3 tip;
};
// Legt das Pad so, dass die Tasten unter den Fingerspitzen liegen. Ein Druck verschiebt es nur,
// mehrere verteilte Tasten richten es auch aus.
PadPlacement fitPad(const PadPlacement& current, std::span<const PadTap> taps);

}  // namespace vra
