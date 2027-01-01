// Zeichnet das Nummernpad als Buttonbox in den Hauptspeicher: Tasten mit Farbe und Beschriftung.
// Dauert einige Millisekunden und gehört deshalb nicht in den Bildtakt des Spiels.
#pragma once

#include <cstdint>
#include <vector>

#include "core/pad.h"
#include "win/common.h"

namespace vra {

struct PadImage {
    UINT width = 0, height = 0;
    // RGBA, sRGB, Farbe mit Deckkraft vormultipliziert. In pressed leuchten alle Tasten.
    std::vector<uint32_t> normal, pressed;
};
PadImage drawPad(const PadConfig& config);
// Ergeben beide Einstellungen dasselbe Bild?
bool samePadImage(const PadConfig& a, const PadConfig& b);

// Bildausschnitt einer Taste.
RECT padKeyRect(int key);

// Grundfarbe für Oberflächen, 0xBBGGRR.
uint32_t padColor(int color);
const char* padColorName(int color);

// Gerade gedrückte Tasten des Nummernpads, ein Bit je Taste. Fragt nur diese Tasten ab.
uint32_t pressedPadKeys();

}  // namespace vra
