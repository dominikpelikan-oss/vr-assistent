#include "win/lettering.h"

#include <algorithm>

namespace vra {

Lettering::Lettering(int width, int height) : m_width(static_cast<size_t>(width)) {
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    m_dc = CreateCompatibleDC(nullptr);
    m_bitmap = CreateDIBSection(m_dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&m_pixels), nullptr, 0);
    if (!m_bitmap) return;
    m_oldBitmap = SelectObject(m_dc, m_bitmap);
    SetTextColor(m_dc, RGB(255, 255, 255));
    SetBkMode(m_dc, TRANSPARENT);
}

Lettering::~Lettering() {
    if (m_bitmap) {
        SelectObject(m_dc, m_oldBitmap);
        DeleteObject(m_bitmap);
    }
    DeleteDC(m_dc);
}

void Lettering::write(std::string_view text, RECT area, int largest, UINT vertical) {
    constexpr int kLongest = 256;
    wchar_t wide[kLongest] = {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide, kLongest);
    if (!m_bitmap || count <= 0) return;
    constexpr int kSmallest = 11;
    for (int size = largest;; --size) {
        const HFONT font = CreateFontW(-size, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        const HGDIOBJ old = SelectObject(m_dc, font);
        RECT needed{0, 0, area.right - area.left, 0};
        DrawTextW(m_dc, wide, count, &needed, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
        const bool fits = needed.right <= area.right - area.left && needed.bottom <= area.bottom - area.top;
        if (fits || size <= kSmallest) {
            RECT place = area;
            if (vertical == DT_VCENTER) place.top += std::max(0L, (area.bottom - area.top - needed.bottom) / 2);
            DrawTextW(m_dc, wide, count, &place, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        }
        SelectObject(m_dc, old);
        DeleteObject(font);
        if (fits || size <= kSmallest) return;
    }
}

}  // namespace vra
