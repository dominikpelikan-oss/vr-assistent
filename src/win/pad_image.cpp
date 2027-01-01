#include "win/pad_image.h"

#include <cmath>

namespace vra {
namespace {

constexpr float kScale = 6;  // Pixel je mm
constexpr int kWidth = static_cast<int>(kPadWidth * kScale + 0.5f), kHeight = static_cast<int>(kPadHeight * kScale + 0.5f);

struct Color {
    float r, g, b;
};
Color operator*(Color c, float s) { return {c.r * s, c.g * s, c.b * s}; }
Color mix(Color a, Color b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

struct Paint {
    const char* name;
    Color color, glow;
    bool darkText;
};
constexpr Paint kPaints[kPadColors] = {
    {"Schwarz", {46, 48, 53}, {70, 150, 255}, false}, {"Rot", {170, 30, 30}, {255, 84, 70}, false},
    {"Grün", {26, 120, 58}, {70, 230, 120}, false},   {"Blau", {26, 80, 172}, {80, 160, 255}, false},
    {"Gelb", {216, 172, 26}, {255, 226, 90}, true},   {"Orange", {206, 94, 18}, {255, 160, 60}, false},
    {"Weiß", {200, 202, 206}, {255, 255, 255}, true}};
const Paint& paint(int color) { return kPaints[std::clamp(color, 0, kPadColors - 1)]; }

// Abstand zum Rand eines abgerundeten Rechtecks in mm, innen negativ.
float box(float x, float y, float halfWidth, float halfHeight, float radius) {
    const float dx = std::fabs(x) - halfWidth + radius, dy = std::fabs(y) - halfHeight + radius;
    return std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - radius;
}
float inside(float distance) { return clampf(0.5f - distance * kScale, 0, 1); }

// Gehäuse an der Stelle x, y (mm ab Mitte, y nach oben).
Color housing(float x, float y, bool align) {
    // Köpergewebe wie Kohlefaser
    const float u = (x + y) * 0.45f, v = (x - y) * 0.45f;
    const bool over = (static_cast<int>(std::floor(u)) + static_cast<int>(std::floor(v))) % 2 == 0;
    const float thread = over ? u - std::floor(u) : v - std::floor(v);
    Color c = Color{30, 32, 36} * ((over ? 1.12f : 0.82f) + 0.30f * thread * (1 - thread) * 4 - 0.15f + 0.10f * y / kPadHeight);
    const float edge = box(x, y, kPadWidth / 2, kPadHeight / 2, 5);
    c = mix(c, align ? Color{60, 220, 90} : Color{96, 100, 108}, clampf((edge + (align ? 2.0f : 0.9f)) * 1.5f, 0, 1) * (align ? 1.0f : 0.55f));
    for (const float side : {-1.0f, 1.0f}) {
        for (const float end : {-1.0f, 1.0f}) {
            const float sx = x - side * (kPadWidth / 2 - 4), sy = y - end * (kPadHeight / 2 - 4), d = std::hypot(sx, sy);
            c = c * (1 - 0.6f * clampf(1 - (d - 2.0f) / 0.7f, 0, 1));
            Color head = Color{122, 126, 133} * (1 + 0.16f * sy);
            if (box(sx * 0.8f + sy * 0.6f, sy * 0.8f - sx * 0.6f, 1.4f, 0.28f, 0.1f) < 0) head = head * 0.3f;
            c = mix(c, head, inside(d - 2.0f));
        }
    }
    return c;
}

// Taste über dem Untergrund c, x und y ab ihrer Mitte.
Color button(const PadKey& key, const Paint& p, bool pressed, float x, float y, Color c) {
    const float halfWidth = key.width / 2 - 0.9f, halfHeight = key.height / 2 - 0.9f;
    const float outer = box(x, y, halfWidth, halfHeight, 2.6f);
    c = c * (0.35f + 0.65f * clampf(outer / 1.2f, 0, 1));  // Schatten in der Fuge
    if (pressed) c = mix(c, p.glow, 0.9f * clampf(1 - outer / 0.9f, 0, 1));
    // Flanken: oben Licht, unten Schatten
    const float slope = clampf(y / halfHeight, -1, 1);
    c = mix(c, p.color * (0.58f + 0.22f * slope), inside(outer));
    // Oberseite, leicht gewölbt
    const float top = box(x, y - 0.5f, halfWidth - 1.5f, halfHeight - 1.7f, 2.0f);
    Color face = p.color * (1.0f + 0.14f * slope - 0.10f * (x * x) / (halfWidth * halfWidth));
    if (pressed) face = mix(face, p.glow, 0.62f);
    face = mix(face, {255, 255, 255}, 0.20f * clampf(1 + top / 0.35f, 0, 1) * clampf(0.3f + slope, 0, 1));
    return mix(c, face, inside(top));
}

// Schrift über GDI, das gibt es in jedem Windows ohne weitere DLLs im Spiel. Liefert die Deckung je Pixel.
class Lettering {
public:
    Lettering() {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), kWidth, -kHeight, 1, 32, BI_RGB};
        m_dc = CreateCompatibleDC(nullptr);
        m_bitmap = CreateDIBSection(m_dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&m_pixels), nullptr, 0);
        if (!m_bitmap) return;
        m_oldBitmap = SelectObject(m_dc, m_bitmap);
        SetTextColor(m_dc, RGB(255, 255, 255));
        SetBkMode(m_dc, TRANSPARENT);
    }
    ~Lettering() {
        if (m_bitmap) {
            SelectObject(m_dc, m_oldBitmap);
            DeleteObject(m_bitmap);
        }
        DeleteDC(m_dc);
    }
    Lettering(const Lettering&) = delete;
    Lettering& operator=(const Lettering&) = delete;

    // So groß, wie es in das Feld passt, höchstens largest Pixel hoch.
    void write(const std::string& text, RECT area, int largest, UINT vertical) {
        wchar_t wide[kPadLabelBytes + 1] = {};
        const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide, kPadLabelBytes);
        if (!m_bitmap || count <= 0) return;
        constexpr int kSmallest = 11;
        for (int size = largest;; size -= 1) {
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
    float coverage(int x, int y) const { return m_bitmap ? static_cast<float>(m_pixels[y * kWidth + x] & 255) / 255 : 0; }
    void finish() { GdiFlush(); }

private:
    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;
    uint32_t* m_pixels = nullptr;
};

uint32_t pack(Color c, float alpha) {
    const auto byte = [](float v) { return static_cast<uint32_t>(clampf(v, 0, 255) + 0.5f); };
    return byte(c.r * alpha) | byte(c.g * alpha) << 8 | byte(c.b * alpha) << 16 | byte(alpha * 255) << 24;
}

}  // namespace

uint32_t padColor(int color) { return pack(paint(color).color, 1) & 0xFFFFFF; }
const char* padColorName(int color) { return paint(color).name; }

RECT padKeyRect(int index) {
    const PadKey& k = padKeys()[static_cast<size_t>(index)];
    const auto pixel = [](float mm) { return static_cast<LONG>(std::lround(mm * kScale)); };
    return {pixel(kPadWidth / 2 + k.x - k.width / 2), pixel(kPadHeight / 2 - k.y - k.height / 2),
            pixel(kPadWidth / 2 + k.x + k.width / 2), pixel(kPadHeight / 2 - k.y + k.height / 2)};
}

PadImage drawPad(const PadConfig& config) {
    PadImage image{static_cast<UINT>(kWidth), static_cast<UINT>(kHeight), {}, {}};
    image.normal.resize(static_cast<size_t>(kWidth) * kHeight);

    const auto keys = padKeys();
    Lettering letters;
    for (int i = 0; i < kPadKeys; ++i) {
        RECT area = padKeyRect(i);
        InflateRect(&area, -static_cast<int>(3.3f * kScale), -static_cast<int>(2.7f * kScale));
        OffsetRect(&area, 0, -static_cast<int>(0.5f * kScale));
        const std::string& label = config.buttons[i].label;
        const std::string name = keys[static_cast<size_t>(i)].name;
        if (label.empty()) {
            letters.write(name, area, static_cast<int>(8 * kScale), DT_VCENTER);
        } else {
            // Klein darunter, welche Taste das ist.
            constexpr int kNameHeight = static_cast<int>(3.2f * kScale);
            letters.write(label, {area.left, area.top, area.right, area.bottom - kNameHeight}, static_cast<int>(5 * kScale), DT_VCENTER);
            letters.write(name, {area.left, area.bottom - kNameHeight, area.right, area.bottom}, static_cast<int>(2.4f * kScale), DT_TOP);
        }
    }
    letters.finish();

    const auto position = [](int x, int y) {
        return std::pair((static_cast<float>(x) + 0.5f) / kScale - kPadWidth / 2, kPadHeight / 2 - (static_cast<float>(y) + 0.5f) / kScale);
    };
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const auto [mx, my] = position(x, y);
            const float alpha = inside(box(mx, my, kPadWidth / 2 - 0.1f, kPadHeight / 2 - 0.1f, 5));
            image.normal[static_cast<size_t>(y) * kWidth + x] = pack(housing(mx, my, config.align) * config.brightness, alpha);
        }
    }
    image.pressed = image.normal;
    for (int i = 0; i < kPadKeys; ++i) {
        const PadKey& key = keys[static_cast<size_t>(i)];
        const Paint& p = paint(config.buttons[i].color);
        const RECT r = padKeyRect(i);
        for (int y = r.top; y < r.bottom; ++y) {
            for (int x = r.left; x < r.right; ++x) {
                const auto [mx, my] = position(x, y);
                const Color ground = housing(mx, my, config.align), ink = p.darkText ? Color{20, 20, 22} : Color{244, 246, 248};
                for (const bool pressed : {false, true}) {
                    const Color c = mix(button(key, p, pressed, mx - key.x, my - key.y, ground), ink, letters.coverage(x, y));
                    (pressed ? image.pressed : image.normal)[static_cast<size_t>(y) * kWidth + x] = pack(c * config.brightness, 1);
                }
            }
        }
    }
    return image;
}

bool samePadImage(const PadConfig& a, const PadConfig& b) {
    return a.align == b.align && a.brightness == b.brightness &&
           std::equal(std::begin(a.buttons), std::end(a.buttons), std::begin(b.buttons),
                      [](const PadButton& x, const PadButton& y) { return x.label == y.label && x.color == y.color; });
}

uint32_t pressedPadKeys() {
    // Ohne Num melden die Tasten sich als Pfeile, Pos1 und so weiter.
    static constexpr int kDigits[kPadKeys] = {VK_NUMPAD0, VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD4, VK_NUMPAD5,
                                              VK_NUMPAD6, VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9, VK_DECIMAL, VK_RETURN,
                                              VK_ADD, VK_SUBTRACT, VK_MULTIPLY, VK_DIVIDE, VK_NUMLOCK};
    static constexpr int kArrows[kPadComma + 1] = {VK_INSERT, VK_END, VK_DOWN, VK_NEXT, VK_LEFT, VK_CLEAR,
                                                   VK_RIGHT, VK_HOME, VK_UP, VK_PRIOR, VK_DELETE};
    const bool numLock = GetKeyState(VK_NUMLOCK) & 1;
    uint32_t mask = 0;
    for (int i = 0; i < kPadKeys; ++i) {
        bool down = GetAsyncKeyState(kDigits[i]) & 0x8000;
        if (!numLock && i <= kPadComma) down = down || (GetAsyncKeyState(kArrows[i]) & 0x8000);
        if (down) mask |= 1u << i;
    }
    return mask;
}

}  // namespace vra
