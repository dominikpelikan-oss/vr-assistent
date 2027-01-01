#include "core/config.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <sstream>
#include <type_traits>

#include "core/pad.h"
#include "core/wheel.h"

namespace vra {
namespace {

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

// Beschreibt jedes Feld genau einmal; Lesen und Schreiben laufen über dieselbe Liste.
// Zahlen gehen über from_chars/to_chars, damit ein deutsches Gebietsschema (Komma)
// im Prozess von iRacing die Datei nicht verfälschen kann.
template <class Visitor>
void visit(Config& c, Visitor&& v) {
    const auto choice = [&v](const char* name, auto& field) {
        int value = static_cast<int>(field);
        v(name, value, 0, 1);
        field = static_cast<std::decay_t<decltype(field)>>(value);
    };

    int layerMode = static_cast<int>(c.layerMode);
    v("layer_mode", layerMode, 0, 2);
    c.layerMode = static_cast<LayerMode>(layerMode);
    choice("sensor_position", c.mount.type);
    v("sensor_x_mm", c.mount.xMm, -1000.f, 1000.f);
    v("sensor_y_mm", c.mount.yMm, -1500.f, 1000.f);
    v("sensor_z_mm", c.mount.zMm, -1500.f, 1000.f);
    v("sensor_tilt_down_deg", c.mount.tiltDownDeg, -90.f, 90.f);
    v("sensor_yaw_deg", c.mount.yawDeg, -180.f, 180.f);
    v("sensor_roll_deg", c.mount.rollDeg, -180.f, 180.f);
    v("sensor_flipped", c.mount.flipped);

    v("hands_enabled", c.hands.enabled);
    v("hands_keep_on_wheel", c.hands.keepOnWheel);
    v("hands_shift_paddles", c.hands.shiftPaddles);
    choice("hands_mode", c.hands.mode);
    v("hands_resolution", c.hands.resolution, 256, 2048);
    v("hands_auto_resolution", c.hands.autoResolution);
    v("hands_opacity", c.hands.opacity, 0.1f, 1.f);
    v("hands_brightness", c.hands.brightness, 0.05f, 2.f);
    v("hands_color_r", c.hands.color[0], 0.f, 1.f);
    v("hands_color_g", c.hands.color[1], 0.f, 1.f);
    v("hands_color_b", c.hands.color[2], 0.f, 1.f);
    v("hands_suit_color", c.hands.suitColor);
    v("hands_shake", c.hands.shake, 0.f, 2.f);
    v("hands_forearms", c.hands.forearms);
    v("hands_shadows", c.hands.shadows, 0.f, 1.f);
    v("hands_prediction_ms", c.hands.predictionMs, 0.f, 50.f);

    v("hands_game_light", c.hands.gameLight);
    v("hands_game_depth", c.hands.gameDepth);
    v("calibration_offer", c.offerCalibration);
    v("drive_report", c.report);
    v("iracing_arms_hidden", c.armsHidden);

    v("wheel_outline", c.wheel.outline);
    v("wheel_follow", c.wheel.follow);
    v("wheel_find", c.wheel.find);
    v("steering_reversed", c.wheel.steeringReversed);
    v("real_wheel_known", c.wheel.real.known);
    v("real_wheel_x_mm", c.wheel.real.xMm, -700.f, 700.f);
    v("real_wheel_y_mm", c.wheel.real.yMm, -1000.f, 400.f);
    v("real_wheel_z_mm", c.wheel.real.zMm, -1300.f, 100.f);
    v("real_wheel_tilt_deg", c.wheel.real.tiltDeg, -40.f, 85.f);
    v("real_wheel_yaw_deg", c.wheel.real.yawDeg, -60.f, 60.f);
    for (int i = 0; i < static_cast<int>(c.wheel.cars.size()); ++i) {
        WheelPlacement& w = c.wheel.cars[i];
        const std::string name = "wheel_" + (i < kKnownCars ? w.car : "other" + std::to_string(i - kKnownCars + 1));
        const auto key = [&name](const char* end) { return name + end; };
        if (i >= kKnownCars) v(key("_car").c_str(), w.car);
        v(key("_enabled").c_str(), w.enabled);
        v(key("_x_mm").c_str(), w.xMm, -400.f, 400.f);
        v(key("_y_mm").c_str(), w.yMm, -700.f, 200.f);
        v(key("_z_mm").c_str(), w.zMm, -1000.f, -200.f);
        v(key("_tilt_deg").c_str(), w.tiltDeg, -20.f, 75.f);
        v(key("_yaw_deg").c_str(), w.yawDeg, -30.f, 30.f);
        v(key("_size_percent").c_str(), w.sizePercent, 70.f, 130.f);
        v(key("_found").c_str(), w.found);
        v(key("_grip_radius_mm").c_str(), w.gripRadiusMm, 0.f, 40.f);
        v(key("_grip_left").c_str(), w.grips[0]);
        v(key("_grip_right").c_str(), w.grips[1]);
    }

    v("pad_enabled", c.pad.enabled);
    v("pad_align", c.pad.align);
    v("pad_x_mm", c.pad.place.xMm, -1200.f, 1200.f);
    v("pad_y_mm", c.pad.place.yMm, -1200.f, 600.f);
    v("pad_z_mm", c.pad.place.zMm, -1200.f, 600.f);
    v("pad_tilt_deg", c.pad.place.tiltDeg, -180.f, 180.f);
    v("pad_lean_deg", c.pad.place.leanDeg, -90.f, 90.f);
    v("pad_turn_deg", c.pad.place.turnDeg, -180.f, 180.f);
    v("pad_size_percent", c.pad.place.sizePercent, 70.f, 200.f);
    v("pad_brightness", c.pad.brightness, 0.1f, 1.5f);
    v("pad_values", c.pad.values);
    v("pad_reach", c.pad.reach);
    const char* const padNames[kPadKeys] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "comma", "enter",
                                            "plus", "minus", "times", "divide", "numlock", "doublezero", "backspace"};
    for (int i = 0; i < kPadSlots; ++i) {
        const std::string name = "pad_" + (i < kPadKeys ? padNames[i] : "shelf" + std::to_string(i - kPadKeys + 1));
        v((name + "_label").c_str(), c.pad.buttons[i].label);
        v((name + "_color").c_str(), c.pad.buttons[i].color, 0, kPadColors - 1);
        v((name + "_signal").c_str(), c.pad.buttons[i].signal, 0, 254);
        v((name + "_command").c_str(), c.pad.buttons[i].command, 0, int{kPadCommandMax});
        v((name + "_value").c_str(), c.pad.buttons[i].value, -1, kPadValues - 1);
    }

    v("menu_automatic", c.panel.automatic);
    choice("menu_source", c.panel.source);
    v("menu_distance_m", c.panel.distanceM, 0.5f, 5.f);
    v("menu_width_m", c.panel.widthM, 0.4f, 6.f);
    v("menu_height_m", c.panel.heightM, -1.5f, 1.5f);
    v("menu_keep_mouse_inside", c.panel.keepMouseInside);
}

// Macht aus beliebigem Text eine Beschriftung: eine Zeile, begrenzte Länge, keine halben Zeichen.
std::string cleanLabel(const std::string& text) {
    std::string out;
    for (const char c : text) out += static_cast<unsigned char>(c) < 32 ? ' ' : c;
    if (out.size() > kPadLabelBytes) {
        size_t end = kPadLabelBytes;
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
        out.resize(end);
    }
    return trim(out);
}

struct Reader {
    const std::string& key;
    const std::string& value;

    template <class T>
    void operator()(const char* name, T& field, T lo, T hi) const {
        if (key != name) return;
        T parsed{};
        const char* end = value.data() + value.size();
        const auto [ptr, ec] = std::from_chars(value.data(), end, parsed);
        if (ec != std::errc{} || ptr != end || !std::isfinite(static_cast<double>(parsed))) return;
        field = parsed < lo ? lo : (parsed > hi ? hi : parsed);
    }
    void operator()(const char* name, bool& field) const {
        if (key != name) return;
        if (value == "1") field = true;
        if (value == "0") field = false;
    }
    void operator()(const char* name, std::string& field) const {
        if (key == name) field = cleanLabel(value);
    }
    // Punkte als Folge von Zahlen. Ist eine davon ungültig, zählt die ganze Zeile nicht.
    void operator()(const char* name, std::vector<Vec3>& field) const {
        if (key != name) return;
        std::vector<float> numbers;
        const char* at = value.data();
        const char* const end = at + value.size();
        while (at < end && numbers.size() < 3 * 64) {
            if (*at == ' ') {
                ++at;
                continue;
            }
            float number = 0;
            const auto [ptr, ec] = std::from_chars(at, end, number);
            if (ec != std::errc{} || !(std::fabs(number) < 1000)) return;
            numbers.push_back(number);
            at = ptr;
        }
        if (numbers.size() % 3) return;
        field.clear();
        for (size_t i = 0; i < numbers.size(); i += 3) field.push_back({numbers[i], numbers[i + 1], numbers[i + 2]});
    }
};

struct Writer {
    std::string& out;

    template <class T>
    void operator()(const char* name, T& field, T, T) const {
        char buf[64];
        const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), field);
        out += std::string(name) + " = " + std::string(buf, ptr) + "\n";
    }
    void operator()(const char* name, bool& field) const {
        out += std::string(name) + " = " + (field ? "1" : "0") + "\n";
    }
    void operator()(const char* name, std::string& field) const {
        out += std::string(name) + " = " + cleanLabel(field) + "\n";
    }
    void operator()(const char* name, std::vector<Vec3>& field) const {
        if (field.empty()) return;
        out += std::string(name) + " =";
        for (const Vec3& p : field) {
            for (const float number : {p.x, p.y, p.z}) {
                char buf[32];
                const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), number, std::chars_format::fixed, 1);
                out += " " + std::string(buf, ptr);
            }
        }
        out += "\n";
    }
};

}  // namespace

WheelConfig::WheelConfig() : cars(kKnownCars) {
    for (int i = 0; i < kKnownCars; ++i) {
        cars[i].car = wheelShape(i).carPath;
        completeShape(cars[i]);
    }
}

int WheelConfig::indexOf(std::string_view carPath) const {
    if (const int known = carFromPath(carPath); known >= 0) return known;
    for (size_t i = kKnownCars; i < cars.size() && !carPath.empty(); ++i) {
        if (cars[i].car == carPath) return static_cast<int>(i);
    }
    return -1;
}

Config Config::parse(const std::string& text) {
    Config c;
    c.wheel.cars.resize(kMaxCars);
    // Fehlen diese Angaben, stammt die Datei aus einer älteren Version: Dann gilt, was dort von Hand eingestellt war.
    bool knowsSuit = false, knowsAuto = false;
    for (PadButton& b : c.pad.buttons) b.value = -1;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        knowsSuit |= key == "hands_suit_color";
        knowsAuto |= key == "hands_auto_resolution";
        visit(c, Reader{key, value});
    }
    const HandConfig usual;
    if (!knowsSuit) c.hands.suitColor = std::equal(std::begin(usual.color), std::end(usual.color), c.hands.color);
    if (!knowsAuto) c.hands.autoResolution = c.hands.resolution == usual.resolution;
    for (PadButton& b : c.pad.buttons) {
        // Funktionen, die es nicht mehr gibt, machen ihren Platz frei.
        if (b.command > kPadClearPit && b.command <= kPadChat) b = {};
        if (b.value < 0) b.value = padValueOf(b.label);
    }
    normalizePad(c.pad);
    // Über den Augen steht kein Lenkrad. Solche Werte stammen aus Versionen, die gekippte Achsen des Spiels nicht kannten.
    if (c.wheel.real.yMm > 0) c.wheel.real = {};
    for (WheelPlacement& w : c.wheel.cars) {
        if (w.yMm > 0) w.enabled = w.found = false;
    }
    // Nur Lenkräder mit Namen und Form sind zu gebrauchen.
    const auto useless = [](const WheelPlacement& w) { return w.car.empty() || w.grips[0].size() < 2 || w.grips[1].size() < 2; };
    c.wheel.cars.erase(std::remove_if(c.wheel.cars.begin() + kKnownCars, c.wheel.cars.end(), useless), c.wheel.cars.end());
    for (WheelPlacement& w : c.wheel.cars) completeShape(w);
    return c;
}

std::string Config::serialize() const {
    std::string out = "# VR-Assistent. Wird vom Programm geschrieben und von der Layer in iRacing gelesen.\n";
    Config copy = *this;
    visit(copy, Writer{out});
    return out;
}

}  // namespace vra
