#include "win/hint_image.h"

#include <algorithm>
#include <cmath>

#include "win/lettering.h"

namespace vra {

namespace {

constexpr int kColors[3][3] = {{70, 150, 255}, {70, 220, 110}, {255, 110, 80}};  // läuft, gut, Fehler

// Abgerundetes Rechteck mit farbigem Rand, innen dunkel und leicht durchscheinend.
// solid(x, y): Farbe, die dort deckend gemalt wird, oder nullptr.
template <class Solid>
PadImage drawPlate(int width, int height, int round, const int (&accent)[3], const Lettering& letters, Solid&& solid) {
    PadImage image{static_cast<UINT>(width), static_cast<UINT>(height), {}, {}};
    image.normal.resize(static_cast<size_t>(width) * height);
    const float edgeSize = static_cast<float>(round);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float dx = std::fabs(x + 0.5f - width / 2.0f) - width / 2.0f + edgeSize, dy = std::fabs(y + 0.5f - height / 2.0f) - height / 2.0f + edgeSize;
            const float edge = std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - edgeSize;
            const float cover = clampf(0.5f - edge, 0, 1), rim = clampf(edge + 5.5f, 0, 1), ink = letters.coverage(x, y);
            const int* const paint = solid(x, y);
            const float alpha = cover * std::max({0.86f, rim, ink, paint ? 1.0f : 0.0f});
            uint32_t pixel = static_cast<uint32_t>(alpha * 255 + 0.5f) << 24;
            for (int c = 0; c < 3; ++c) {
                float v = paint ? static_cast<float>(paint[c]) : 18.0f + 3 * c;
                v += (accent[c] - v) * rim;
                v += (244 - v) * ink;
                pixel |= static_cast<uint32_t>(v * alpha + 0.5f) << (8 * c);
            }
            image.normal[static_cast<size_t>(y) * width + x] = pixel;
        }
    }
    return image;
}

}  // namespace

PadImage drawHint(Hint hint, int progress) {
    constexpr int kWidth = 1120, kHeight = 320, kEdge = 28, kBar = 14;
    static constexpr int kEmpty[3] = {52, 52, 52};
    const HintText text = hintText(hint);
    Lettering letters(kWidth, kHeight);
    letters.write(text.title, {kEdge * 2, 24, kWidth - kEdge * 2, 130}, 78, DT_VCENTER);
    letters.write(text.details, {kEdge * 2, 134, kWidth - kEdge * 2, 262}, 46, DT_VCENTER);
    letters.finish();

    const bool measuring = hint == Hint::Grab || hint == Hint::Steer || hint == Hint::Look;
    const int barEnd = kEdge * 2 + (kWidth - kEdge * 4) * std::clamp(progress, 0, 100) / 100;
    const auto& accent = kColors[hint == Hint::Done || hint == Hint::Outline ? 1 : hint == Hint::Failed ? 2 : 0];
    return drawPlate(kWidth, kHeight, kEdge, accent, letters, [&](int x, int y) -> const int* {
        const bool onBar = measuring && y >= kHeight - 44 && y < kHeight - 44 + kBar && x >= kEdge * 2 && x < kWidth - kEdge * 2;
        return !onBar ? nullptr : x < barEnd ? accent : kEmpty;
    });
}

PadImage drawNotice(VoiceNotice kind, std::string_view text) {
    constexpr int kWidth = 1050, kHeight = 165, kDot = kHeight / 2, kRadius = 26;
    Lettering letters(kWidth, kHeight);
    letters.write(text, {kHeight, 12, kWidth - kHeight / 2, kHeight - 12}, 66, DT_VCENTER);
    letters.finish();
    const auto& accent = kColors[kind == VoiceNotice::Done ? 1 : kind == VoiceNotice::Failed ? 2 : 0];
    return drawPlate(kWidth, kHeight, kHeight / 2 - 1, accent, letters,
                     [&](int x, int y) -> const int* { return std::hypot(x - kDot, y - kDot) < kRadius ? accent : nullptr; });
}

}  // namespace vra
