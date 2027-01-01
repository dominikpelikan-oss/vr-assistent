#include "core/pad.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>

#include "core/telemetry.h"

namespace vra {
namespace {

constexpr float kMm = 0.001f;

constexpr PadKey key(const char* name, float column, float row, float columns = 1, float rows = 1) {
    return {name, (column + columns * 0.5f - 2) * kPadPitch, (2.5f - row - rows * 0.5f) * kPadPitch, columns * kPadPitch, rows * kPadPitch};
}
constexpr std::array<PadKey, kPadKeys> kKeys{
    key("0", 0, 4), key("1", 0, 3), key("2", 1, 3), key("3", 2, 3), key("4", 0, 2), key("5", 1, 2),
    key("6", 2, 2), key("7", 0, 1), key("8", 1, 1), key("9", 2, 1), key(".", 2, 4), key("Enter", 3, 3, 1, 2),
    key("+", 3, 2), key("-", 3, 1), key("*", 2, 0), key("/", 1, 0), key("Num", 0, 0), key("00", 1, 4), key("Back space", 3, 0)};

Vec3 keyOffset(int index, float scale) {
    const PadKey& k = kKeys[static_cast<size_t>(std::clamp(index, 0, kPadKeys - 1))];
    return {k.x * kMm * scale, k.y * kMm * scale, 0};
}

// Kleine Drehung w, die die Summe |w x q - r|^2 am kleinsten macht; A ist symmetrisch.
struct Normal {
    float a[3][3] = {};
    Vec3 b;
    void add(Vec3 q, Vec3 r) {
        const float v[3] = {q.x, q.y, q.z}, square = dot(q, q);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) a[i][j] += (i == j ? square : 0) - v[i] * v[j];
        b = b + cross(q, r);
    }
    Vec3 solve() const {
        const Vec3 x{a[0][0], a[0][1], a[0][2]}, y{a[1][0], a[1][1], a[1][2]}, z{a[2][0], a[2][1], a[2][2]};
        const float det = dot(x, cross(y, z));
        if (!(std::fabs(det) > 1e-20f)) return {};
        return (cross(y, z) * b.x + cross(z, x) * b.y + cross(x, y) * b.z) * (1 / det);
    }
};

float degrees(float rad) { return rad * 180 / kPi; }

// Windows-Tastencodes
constexpr int kBackspace = 0x08, kNumLock = 0x90, kSpace = 0x20, kLeft = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28, kF1 = 0x70, kF13 = 0x7C;
// F13 bis F24 gibt es auf kaum einer Tastatur, also sind sie frei. Ob iRacing sie annimmt, ist
// ungeklärt, deshalb kommen sie erst dran, wenn alle Tasten des Pads vergeben sind.
constexpr int kExtraSignals = 12;
// Reihenfolge, in der Tasten ohne Funktion ihr Signal abgeben: zuerst die, mit denen iRacing ab Werk
// nicht das Replay steuert, Enter zuletzt.
constexpr int kSpare[] = {kPadDivide, kPadTimes, kPadMinus, kPadPlus, 9, 2, 0, kPadComma, 8, 7, 6, 5, 4, 3, 1, kPadEnter};
static_assert(std::size(kSpare) == kPadNumLock);
constexpr std::array<int, kPadKeys> kOwn{0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6E, 0x0D, 0x6B, 0x6D, 0x6A, 0x6F, kNumLock, 0, kBackspace};
// Jede Funktion, ob auf dem Pad oder in der Ablage, muss ein eigenes Signal finden.
static_assert(kPadNumLock + kExtraSignals >= kPadSlots);

// Gehört das Signal zu denen, die das Programm selbst verteilt?
bool pooled(int signal) {
    return (signal >= kF13 && signal < kF13 + kExtraSignals) || std::find(kOwn.begin(), kOwn.begin() + kPadNumLock, signal) != kOwn.begin() + kPadNumLock;
}
// Num schaltet die Num-Lampe um, und mit Backspace löscht man in iRacing Text. Das darf weder eine andere Taste
// auslösen noch eine Funktion, die auf ihnen liegt.
bool reserved(int signal) { return signal == kNumLock || signal == kBackspace; }
int holder(const PadConfig& pad, int signal) {
    for (int i = 0; i < kPadSlots; ++i) {
        if (pad.buttons[i].signal == signal) return i;
    }
    return -1;
}

enum Broadcast { kChatCommand = 8, kPitCommand = 9 };
enum Pit { kPitClear = 0, kPitWindshield, kPitFuel, kPitLeftFront, kPitRightFront, kPitLeftRear, kPitRightRear,
           kPitClearTires, kPitFastRepair, kPitClearWindshield, kPitClearFastRepair, kPitClearFuel };
enum PitFlag { kLeftTires = 0x01 | 0x04, kRightTires = 0x02 | 0x08, kAllTires = 0x0F, kFuelFill = 0x10, kWindshieldFlag = 0x20, kFastRepairFlag = 0x40 };

constexpr char kPit[] = "Boxenstopp (wirkt sofort)", kViews[] = "Anzeigen und Auto (Werkstasten von iRacing)",
               kCar[] = "Einmal in iRacing festlegen", kChats[] = "Chat-Makros (wirkt sofort)";
constexpr PadFunction kCatalog[] = {
    {kPit, "Tanken", "an- und abwählen", 2, 0, kPadFuel, kPadPitFuel},
    {kPit, "Tanken +5 L", "5 Liter mehr", 2, 0, kPadFuelMore, kPadPitFuel},
    {kPit, "Tanken −5 L", "5 Liter weniger", 2, 0, kPadFuelLess, kPadPitFuel},
    {kPit, "Alle Reifen", "an- und abwählen", 6, 0, kPadTires, kPadPitTires},
    {kPit, "Reifen links", "an- und abwählen", 6, 0, kPadTiresLeft, kPadPitTiresLeft},
    {kPit, "Reifen rechts", "an- und abwählen", 6, 0, kPadTiresRight, kPadPitTiresRight},
    {kPit, "Scheibe", "Scheibe reinigen an- und abwählen", 3, 0, kPadWindshield, kPadPitWindshield},
    {kPit, "Fast Repair", "Schnellreparatur an- und abwählen", 1, 0, kPadFastRepair, kPadPitRepair},
    {kPit, "Kein Service", "alles abwählen", 0, 0, kPadClearPit, 0},

    {kViews, "Zeiten", "Lap Timing, F1", 0, kF1, 0, 0},
    {kViews, "Platz", "Standings, F2", 0, kF1 + 1, 0, 0},
    {kViews, "Abstand", "Relative, F3", 0, kF1 + 2, 0, 0},
    {kViews, "Sprit", "Fuel, F4", 0, kF1 + 3, 0, kPadFuelLevel},
    {kViews, "Reifen", "Tires, F5", 0, kF1 + 4, 0, 0},
    {kViews, "Reifen Info", "Tire Info, F6", 0, kF1 + 5, 0, 0},
    {kViews, "Box", "Pit-stop Adjustments, F7", 0, kF1 + 6, 0, 0},
    {kViews, "Auto", "In-car Adjustments, F8", 0, kF1 + 7, 0, 0},
    {kViews, "Spiegel", "Mirror Adjustments, F9", 0, kF1 + 8, 0, 0},
    {kViews, "Funk", "Radio Adjustments, F10", 0, kF1 + 9, 0, 0},
    {kViews, "Hoch", "Auswahl in der Anzeige, Pfeil hoch", 3, kUp, 0, 0},
    {kViews, "Runter", "Auswahl in der Anzeige, Pfeil runter", 3, kDown, 0, 0},
    {kViews, "Mehr", "Gewählten Wert erhöhen, Pfeil rechts", 3, kRight, 0, 0},
    {kViews, "Weniger", "Gewählten Wert senken, Pfeil links", 3, kLeft, 0, 0},
    {kViews, "An/Aus", "Gewählten Wert umschalten, Leertaste", 3, kSpace, 0, 0},
    {kViews, "Starter", "Starter, S", 2, 'S', 0, 0},
    {kViews, "Zündung", "Ignition, I", 1, 'I', 0, 0},

    {kCar, "Pit Limiter", "Pit Speed Limiter", 5, 0, 0, kPadLimiter},
    {kCar, "TC +", "Traction Control", 3, 0, 0, kPadTraction},
    {kCar, "TC −", "Traction Control", 3, 0, 0, kPadTraction},
    {kCar, "ABS +", "ABS", 4, 0, 0, kPadAbs},
    {kCar, "ABS −", "ABS", 4, 0, 0, kPadAbs},
    {kCar, "Bremse vorne", "Brake Bias +", 1, 0, 0, kPadBrakeBias},
    {kCar, "Bremse hinten", "Brake Bias −", 1, 0, 0, kPadBrakeBias},
    {kCar, "Motor +", "Motorkennfeld", 5, 0, 0, kPadEngineMap},
    {kCar, "Motor −", "Motorkennfeld", 5, 0, 0, kPadEngineMap},
    {kCar, "TC 2 +", "Traction Control 2", 3, 0, 0, kPadTraction2},
    {kCar, "TC 2 −", "Traction Control 2", 3, 0, 0, kPadTraction2},
    {kCar, "Stabi vorn +", "Anti-Roll Front", 4, 0, 0, kPadRollFront},
    {kCar, "Stabi vorn −", "Anti-Roll Front", 4, 0, 0, kPadRollFront},
    {kCar, "Stabi hinten +", "Anti-Roll Rear", 4, 0, 0, kPadRollRear},
    {kCar, "Stabi hinten −", "Anti-Roll Rear", 4, 0, 0, kPadRollRear},
    {kCar, "Lichthupe", "Headlight Flash", 0, 0, 0, 0},
    {kCar, "Wischer", "Scheibenwischer", 0, 0, 0, 0},
    {kCar, "Dash", "Seite im Display des Autos", 0, 0, 0, 0},
    {kCar, "Sprechen", "Push to Talk", 2, 0, 0, 0},
    {kCar, "Blick links", "Look Left", 0, 0, 0, 0},
    {kCar, "Blick rechts", "Look Right", 0, 0, 0, 0},
    {kCar, "VR Mitte", "Recenter Head Mounted Display", 6, 0, 0, 0},

    {kChats, "Chat 1", "Auto Chat 1", 0, 0, kPadChat + 1, 0}, {kChats, "Chat 2", "Auto Chat 2", 0, 0, kPadChat + 2, 0},
    {kChats, "Chat 3", "Auto Chat 3", 0, 0, kPadChat + 3, 0}, {kChats, "Chat 4", "Auto Chat 4", 0, 0, kPadChat + 4, 0},
    {kChats, "Chat 5", "Auto Chat 5", 0, 0, kPadChat + 5, 0}, {kChats, "Chat 6", "Auto Chat 6", 0, 0, kPadChat + 6, 0},
    {kChats, "Chat 7", "Auto Chat 7", 0, 0, kPadChat + 7, 0}, {kChats, "Chat 8", "Auto Chat 8", 0, 0, kPadChat + 8, 0},
    {kChats, "Chat 9", "Auto Chat 9", 0, 0, kPadChat + 9, 0}, {kChats, "Chat 10", "Auto Chat 10", 0, 0, kPadChat + 10, 0},
    {kChats, "Chat 11", "Auto Chat 11", 0, 0, kPadChat + 11, 0}, {kChats, "Chat 12", "Auto Chat 12", 0, 0, kPadChat + 12, 0},
    {kChats, "Chat 13", "Auto Chat 13", 0, 0, kPadChat + 13, 0}, {kChats, "Chat 14", "Auto Chat 14", 0, 0, kPadChat + 14, 0},
    {kChats, "Chat 15", "Auto Chat 15", 0, 0, kPadChat + 15, 0},
};

}  // namespace

std::span<const PadKey, kPadKeys> padKeys() { return kKeys; }

Pose padPose(const PadPlacement& p) {
    return {axisAngle({1, 0, 0}, radians(-p.tiltDeg)) * axisAngle({0, 1, 0}, radians(p.leanDeg)) * axisAngle({0, 0, 1}, radians(p.turnDeg)),
            {p.xMm * kMm, p.yMm * kMm, p.zMm * kMm}};
}

Vec3 padKeyPoint(const PadPlacement& p, int index) { return transform(padPose(p), keyOffset(index, p.sizePercent * 0.01f)); }

PadPlacement fitPad(const PadPlacement& current, std::span<const PadTap> taps) {
    if (taps.empty()) return current;
    const float scale = current.sizePercent * 0.01f, share = 1.0f / static_cast<float>(taps.size());
    Vec3 keys, tips;
    for (const PadTap& tap : taps) {
        keys = keys + keyOffset(tap.key, scale) * share;
        tips = tips + tap.tip * share;
    }
    // Die bisherige Ausrichtung zählt schwach mit. So bleibt sie erhalten, solange zu wenige Tasten
    // gedrückt wurden, um sie zu bestimmen.
    constexpr float kKeep = 8 * kMm;
    const Quat before = padPose(current).q;
    Quat q = before;
    for (int pass = 0; pass < 40; ++pass) {
        Normal normal;
        for (const PadTap& tap : taps) {
            const Vec3 turned = rotate(q, keyOffset(tap.key, scale) - keys);
            normal.add(turned, tap.tip - tips - turned);
        }
        for (const Vec3 axis : {Vec3{kKeep, 0, 0}, Vec3{0, kKeep, 0}, Vec3{0, 0, kKeep}}) {
            const Vec3 turned = rotate(q, axis);
            normal.add(turned, rotate(before, axis) - turned);
        }
        const Vec3 step = normal.solve();
        const float angle = length(step);
        if (!(angle > 1e-6f)) break;
        q = axisAngle(step, std::min(angle, 1.0f)) * q;
    }

    return padPlacement({q, tips - rotate(q, keys) - rotate(q, {0, 0, 1}) * kFingerDepth}, current);
}

PadPlacement padPlacement(const Pose& pose, const PadPlacement& like) {
    PadPlacement out = like;
    const Quat q = pose.q;
    const Vec3 z = rotate(q, {0, 0, 1});
    const float lean = std::asin(clampf(z.x, -1, 1)), tilt = std::atan2(z.y, z.z);
    const Quat turn = conjugate(axisAngle({1, 0, 0}, -tilt) * axisAngle({0, 1, 0}, lean)) * q;
    out.leanDeg = degrees(lean);
    out.tiltDeg = degrees(tilt);
    out.turnDeg = degrees(std::remainder(2 * std::atan2(turn.z, turn.w), 2 * kPi));
    out.xMm = pose.p.x / kMm;
    out.yMm = pose.p.y / kMm;
    out.zMm = pose.p.z / kMm;
    return out;
}

PadConfig::PadConfig() {
    for (int i = 0; i < kPadKeys; ++i) buttons[i].signal = kOwn[static_cast<size_t>(i)];
}

int padOwnSignal(int key) { return key >= 0 && key < kPadKeys ? kOwn[static_cast<size_t>(key)] : 0; }

std::span<const PadFunction> padCatalog() { return kCatalog; }

const char* padValueName(int value) {
    static constexpr const char* kNames[kPadValues] = {
        "keiner", "Traktionskontrolle", "Traktionskontrolle 2", "ABS", "Bremsbalance", "Motorkennfeld", "Stabilisator vorne", "Stabilisator hinten",
        "Pit Limiter", "Sprit im Tank", "Box: Sprit", "Box: alle Reifen", "Box: Reifen links", "Box: Reifen rechts", "Box: Scheibe", "Box: Schnellreparatur"};
    return kNames[value > 0 && value < kPadValues ? value : 0];
}

std::string padValueText(int value, const DashState& dash) {
    const auto number = [](float v, int digits, const char* unit) -> std::string {
        if (!std::isfinite(v)) return {};
        if (digits == 0 && std::fabs(v - std::round(v)) > 0.05f) digits = 1;
        char text[32];  // to_chars schreibt überall einen Punkt, gleich was das Spiel für die Sprache einstellt
        const auto [end, error] = std::to_chars(text, text + sizeof(text), v, std::chars_format::fixed, digits);
        return error == std::errc{} ? std::string(text, end) + unit : std::string{};
    };
    const auto flag = [&dash](int bits) -> std::string {
        return !dash.pitKnown ? "" : (dash.pit.services & bits) == bits ? "an" : "aus";
    };
    switch (value) {
        case kPadTraction: return number(dash.traction, 0, "");
        case kPadTraction2: return number(dash.traction2, 0, "");
        case kPadAbs: return number(dash.abs, 0, "");
        case kPadBrakeBias: return number(dash.brakeBias, 1, " %");
        case kPadEngineMap: return number(dash.engineMap, 0, "");
        case kPadRollFront: return number(dash.rollFront, 0, "");
        case kPadRollRear: return number(dash.rollRear, 0, "");
        case kPadLimiter: return !std::isfinite(dash.limiter) ? "" : dash.limiter != 0 ? "an" : "aus";
        case kPadFuelLevel: return std::isfinite(dash.fuelLiters) ? number(std::round(dash.fuelLiters), 0, " L") : "";
        case kPadPitFuel: return flag(kFuelFill) == "an" ? number(std::round(dash.pit.fuelLiters), 0, " L") : flag(kFuelFill);
        case kPadPitTires: return flag(kAllTires);
        case kPadPitTiresLeft: return flag(kLeftTires);
        case kPadPitTiresRight: return flag(kRightTires);
        case kPadPitWindshield: return flag(kWindshieldFlag);
        case kPadPitRepair: return flag(kFastRepairFlag);
        default: return {};
    }
}

int padValueOf(const std::string& label) {
    for (const PadFunction& f : kCatalog) {
        if (label == f.label) return f.value;
    }
    return kPadNoValue;
}

PadTexts padTexts(const PadConfig& pad, const DashState& dash) {
    PadTexts texts;
    for (int i = 0; i < kPadKeys && pad.values; ++i) texts[i] = padValueText(pad.buttons[i].value, dash);
    return texts;
}

bool padUsed(const PadConfig& pad, int slot) {
    const PadButton& b = pad.buttons[slot];
    return !b.label.empty() || b.command != 0 || (b.signal != 0 && !reserved(b.signal) && !pooled(b.signal));
}

bool padReplaced(const PadConfig& pad, int key) {
    // Trägt 00 eine Funktion, muss das Programm auch die 0 selbst schicken: Erst mit Verzögerung steht fest, welche es war.
    return pad.buttons[key].command != 0 || pad.buttons[key].signal != padOwnSignal(key) || (key == 0 && padUsed(pad, kPadDoubleZero));
}

bool padNeedsBinding(const PadButton& button) { return button.command == 0 && pooled(button.signal); }

void normalizePad(PadConfig& pad) {
    PadButton* const all = pad.buttons;
    for (int i = 0; i < kPadSlots; ++i) {
        // Befehle brauchen kein Signal, freie Plätze in der Ablage und die freie 00 haben keins.
        const bool unused = !padUsed(pad, i);
        if (unused && i < kPadKeys && reserved(padOwnSignal(i))) {
            all[i].signal = padOwnSignal(i);
        } else if (all[i].command != 0 || reserved(all[i].signal) || (unused && (i >= kPadKeys || i == kPadDoubleZero))) {
            all[i].signal = 0;
        }
    }
    // Doppelte Signale: Eine Funktion geht vor, sonst der frühere Platz.
    for (int i = 0; i < kPadSlots; ++i) {
        for (int j = 0; j < kPadSlots; ++j) {
            if (i == j || !pooled(all[i].signal) || all[i].signal != all[j].signal) continue;
            const bool first = padUsed(pad, i) != padUsed(pad, j) ? padUsed(pad, i) : i < j;
            all[first ? j : i].signal = 0;
        }
    }
    // Funktionen ohne Signal bekommen ein freies, am liebsten das der eigenen Taste.
    const auto free = [&](int signal) {
        const int by = holder(pad, signal);
        return by < 0 || !padUsed(pad, by);
    };
    for (int i = 0; i < kPadSlots; ++i) {
        if (!padUsed(pad, i) || all[i].command != 0 || all[i].signal != 0) continue;
        int chosen = i < kPadNumLock && free(kOwn[static_cast<size_t>(i)]) ? kOwn[static_cast<size_t>(i)] : 0;
        for (const int key : kSpare) {
            if (!chosen && free(kOwn[static_cast<size_t>(key)])) chosen = kOwn[static_cast<size_t>(key)];
        }
        for (int k = 0; k < kExtraSignals && !chosen; ++k) {
            if (holder(pad, kF13 + k) < 0) chosen = kF13 + k;
        }
        if (const int by = holder(pad, chosen); chosen && by >= 0) all[by].signal = 0;
        all[i].signal = chosen;
    }
    // Tasten ohne Funktion wirken möglichst wie aufgedruckt.
    for (int i = 0; i < kPadNumLock; ++i) {
        const int own = kOwn[static_cast<size_t>(i)];
        if (padUsed(pad, i) || all[i].signal == own || !free(own)) continue;
        if (const int by = holder(pad, own); by >= 0) all[by].signal = all[i].signal;
        all[i].signal = own;
    }
}

void swapPad(PadConfig& pad, int a, int b) {
    std::swap(pad.buttons[a], pad.buttons[b]);
    normalizePad(pad);
}

bool placePad(PadConfig& pad, int slot, const PadFunction& function) {
    for (int i = 0; i < kPadSlots; ++i) {
        const PadButton& b = pad.buttons[i];
        if (!padUsed(pad, i) || b.label != function.label || b.command != function.command) continue;
        if (i != slot) swapPad(pad, i, slot);
        return true;
    }
    if (padUsed(pad, slot)) {
        int shelf = kPadKeys;
        while (shelf < kPadSlots && (shelf == slot || padUsed(pad, shelf))) ++shelf;
        if (shelf == kPadSlots) return false;
        pad.buttons[shelf] = pad.buttons[slot];
        pad.buttons[slot].signal = 0;
    }
    PadButton& button = pad.buttons[slot];
    const int keep = function.signal == 0 && pooled(button.signal) ? button.signal : 0;
    button = {function.label, function.color, function.signal ? function.signal : keep, function.command, function.value};
    normalizePad(pad);
    return true;
}

void clearPad(PadConfig& pad, int slot) {
    pad.buttons[slot] = {};
    normalizePad(pad);
}

std::vector<SimMessage> padMessages(int command, const PitState& pit) {
    const auto toggle = [&](int flag, int on, int off) {
        return std::vector<SimMessage>{{kPitCommand, pit.services & flag ? off : on, 0}};
    };
    // Abwählen geht in iRacing nur für alle Reifen auf einmal; die andere Seite wird danach neu gewählt.
    const auto tires = [&](int side) {
        const bool off = (pit.services & side) == side;
        const int wanted = off ? pit.services & kAllTires & ~side : side;
        std::vector<SimMessage> out;
        if (off) out.push_back({kPitCommand, kPitClearTires, 0});
        for (int i = 0; i < 4; ++i) {
            if (wanted >> i & 1) out.push_back({kPitCommand, kPitLeftFront + i, 0});
        }
        return out;
    };
    const auto fuel = [&](int liters) {
        const int amount = std::clamp(static_cast<int>(std::lround(clampf(pit.fuelLiters, 0, 500))) + liters, 1, 500);
        return std::vector<SimMessage>{{kPitCommand, kPitFuel, amount}};
    };
    switch (command) {
        case kPadFuel: return toggle(kFuelFill, kPitFuel, kPitClearFuel);
        case kPadFuelMore: return fuel(5);
        case kPadFuelLess: return fuel(-5);
        case kPadTires: return tires(kAllTires);
        case kPadTiresLeft: return tires(kLeftTires);
        case kPadTiresRight: return tires(kRightTires);
        case kPadWindshield: return toggle(kWindshieldFlag, kPitWindshield, kPitClearWindshield);
        case kPadFastRepair: return toggle(kFastRepairFlag, kPitFastRepair, kPitClearFastRepair);
        case kPadClearPit: return {{kPitCommand, kPitClear, 0}};
        default:
            if (command > kPadChat && command <= kPadCommandMax) return {{kChatCommand, 0, command - kPadChat}};
            return {};
    }
}

}  // namespace vra
