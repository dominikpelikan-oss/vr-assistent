// Schrift über GDI, das gibt es in jedem Windows ohne weitere DLLs im Spiel. Liefert die Deckung je Pixel.
#pragma once

#include <string_view>

#include "win/common.h"

namespace vra {

class Lettering {
public:
    Lettering(int width, int height);
    ~Lettering();
    Lettering(const Lettering&) = delete;
    Lettering& operator=(const Lettering&) = delete;

    // So groß, wie es in das Feld passt, höchstens largest Pixel hoch. vertical: DT_TOP oder DT_VCENTER
    void write(std::string_view text, RECT area, int largest, UINT vertical);
    void finish() { GdiFlush(); }  // vor dem ersten coverage()
    float coverage(int x, int y) const {
        return m_bitmap ? static_cast<float>(m_pixels[static_cast<size_t>(y) * m_width + x] & 255) / 255 : 0;
    }

private:
    size_t m_width;
    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;
    uint32_t* m_pixels = nullptr;
};

}  // namespace vra
