#include "win/pad_input.h"

namespace vra {

uint32_t pressedPadKeys() {
    // Ohne Num melden die Tasten sich als Pfeile, Pos1 und so weiter.
    static constexpr int kArrows[kPadComma + 1] = {VK_INSERT, VK_END, VK_DOWN, VK_NEXT, VK_LEFT, VK_CLEAR,
                                                   VK_RIGHT, VK_HOME, VK_UP, VK_PRIOR, VK_DELETE};
    const bool numLock = GetKeyState(VK_NUMLOCK) & 1;
    uint32_t mask = 0;
    for (int i = 0; i < kPadKeys; ++i) {
        if (!padOwnSignal(i)) continue;
        bool down = GetAsyncKeyState(padOwnSignal(i)) & 0x8000;
        if (!numLock && i <= kPadComma) down = down || (GetAsyncKeyState(kArrows[i]) & 0x8000);
        if (down) mask |= 1u << i;
    }
    return mask;
}

uint32_t pressedPadKeys(const PadConfig& pad, uint32_t replaced) {
    uint32_t mine = 0;
    for (int i = 0; i < kPadKeys; ++i) {
        if (padReplaced(pad, i)) mine |= 1u << i;
    }
    return (pressedPadKeys() & ~mine) | (replaced & mine);
}

int padKeyOf(DWORD virtualKey, DWORD scanCode, bool extended) {
    if (virtualKey == VK_RETURN) return extended ? kPadEnter : -1;
    for (int i = 0; i < kPadKeys; ++i) {
        if (static_cast<DWORD>(padOwnSignal(i)) == virtualKey) return i;
    }
    // Ohne Num: Die Pfeiltasten daneben haben dieselbe Nummer, sind aber als "erweitert" gekennzeichnet.
    static constexpr DWORD kScan[kPadComma + 1] = {0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49, 0x53};
    for (int i = 0; i <= kPadComma && !extended; ++i) {
        if (kScan[i] == scanCode) return i;
    }
    return -1;
}

}  // namespace vra
