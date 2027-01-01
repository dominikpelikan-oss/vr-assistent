// Welche Tasten des Nummernpads gerade gedrückt sind. Fragt nur diese Tasten ab.
#pragma once

#include "core/pad.h"
#include "win/common.h"

namespace vra {

// Ein Bit je Taste, wie Windows sie meldet.
uint32_t pressedPadKeys();
// Dasselbe im Rennen: Ersetzte Tasten kennt nur das Programm, es meldet sie in replaced.
uint32_t pressedPadKeys(const PadConfig& pad, uint32_t replaced);

// Zu welcher Taste des Nummernpads gehört dieser Tastendruck? -1: zu keiner.
int padKeyOf(DWORD virtualKey, DWORD scanCode, bool extended);

}  // namespace vra
