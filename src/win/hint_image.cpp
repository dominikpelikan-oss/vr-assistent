#include "win/hint_image.h"

#include <cmath>

#include "win/lettering.h"

namespace vra {

PadImage drawHint(Hint hint, int progress) {
    constexpr int kWidth = 1120, kHeight = 320, kEdge = 28, kBar = 14;
    PadImage image{kWidth, kHeight, {}, {}};
    image.normal.resize(size_t{kWidth} * kHeight);
    const HintText text = hintText(hint);
    Lettering letters(kWidth, kHeight);
    letters.write(text.title, {kEdge * 2, 24, kWidth - kEdge * 2, 130}, 78, DT_VCENTER);
    letters.write(text.details, {kEdge * 2, 134, kWidth - kEdge * 2, 262}, 46, DT_VCENTER);
    letters.finish();

    const bool measuring = hint == Hint::Grab || hint == Hint::Steer || hint == Hint::Look;
    const int barEnd = kEdge * 2 + (kWidth - kEdge * 4) * std::clamp(progress, 0, 100) / 100;
    const auto accent = [hint](int c) {
        constexpr int kColors[3][3] = {{70, 150, 255}, {70, 220, 110}, {255, 110, 80}};
        return kColors[hint == Hint::Done || hint == Hint::Outline ? 1 : hint == Hint::Failed ? 2 : 0][c];
    };
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            // Abgerundetes Rechteck mit farbigem Rand, innen dunkel und leicht durchscheinend
            const float dx = std::fabs(x + 0.5f - kWidth / 2.0f) - kWidth / 2.0f + kEdge, dy = std::fabs(y + 0.5f - kHeight / 2.0f) - kHeight / 2.0f + kEdge;
            const float edge = std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - kEdge;
            const float cover = clampf(0.5f - edge, 0, 1), rim = clampf(edge + 5.5f, 0, 1), ink = letters.coverage(x, y);
            const bool onBar = measuring && y >= kHeight - 44 && y < kHeight - 44 + kBar && x >= kEdge * 2 && x < kWidth - kEdge * 2;
            const float alpha = cover * std::max({0.86f, rim, ink, onBar ? 1.0f : 0.0f});
            uint32_t pixel = static_cast<uint32_t>(alpha * 255 + 0.5f) << 24;
            for (int c = 0; c < 3; ++c) {
                float v = 18.0f + 3 * c;
                if (onBar) v = x < barEnd ? static_cast<float>(accent(c)) : 52.0f;
                v += (accent(c) - v) * rim;
                v += (244 - v) * ink;
                pixel |= static_cast<uint32_t>(v * alpha + 0.5f) << (8 * c);
            }
            image.normal[static_cast<size_t>(y) * kWidth + x] = pixel;
        }
    }
    return image;
}

}  // namespace vra
