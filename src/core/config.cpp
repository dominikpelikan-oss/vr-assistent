#include "core/config.h"

#include <charconv>
#include <cmath>
#include <sstream>
#include <type_traits>

#include "core/pad.h"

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
    v("hands_opacity", c.hands.opacity, 0.1f, 1.f);
    v("hands_brightness", c.hands.brightness, 0.05f, 2.f);
    v("hands_color_r", c.hands.color[0], 0.f, 1.f);
    v("hands_color_g", c.hands.color[1], 0.f, 1.f);
    v("hands_color_b", c.hands.color[2], 0.f, 1.f);
    v("hands_prediction_ms", c.hands.predictionMs, 0.f, 50.f);

    v("hands_game_light", c.hands.gameLight);
    v("calibration_offer", c.offerCalibration);
    v("drive_report", c.report);
    v("iracing_arms_hidden", c.armsHidden);

    v("wheel_outline", c.wheel.outline);
    v("wheel_follow", c.wheel.follow);
    v("steering_reversed", c.wheel.steeringReversed);
    v("real_wheel_known", c.wheel.real.known);
    v("real_wheel_x_mm", c.wheel.real.xMm, -700.f, 700.f);
    v("real_wheel_y_mm", c.wheel.real.yMm, -1000.f, 400.f);
    v("real_wheel_z_mm", c.wheel.real.zMm, -1300.f, 100.f);
    v("real_wheel_tilt_deg", c.wheel.real.tiltDeg, -40.f, 85.f);
    v("real_wheel_yaw_deg", c.wheel.real.yawDeg, -60.f, 60.f);
    const char* const wheelKeys[kCars][6] = {
        {"wheel_bmwm4gt3_enabled", "wheel_bmwm4gt3_x_mm", "wheel_bmwm4gt3_y_mm", "wheel_bmwm4gt3_z_mm",
         "wheel_bmwm4gt3_tilt_deg", "wheel_bmwm4gt3_size_percent"},
        {"wheel_dallarap217_enabled", "wheel_dallarap217_x_mm", "wheel_dallarap217_y_mm", "wheel_dallarap217_z_mm",
         "wheel_dallarap217_tilt_deg", "wheel_dallarap217_size_percent"}};
    for (int i = 0; i < kCars; ++i) {
        WheelPlacement& w = c.wheel.cars[i];
        v(wheelKeys[i][0], w.enabled);
        v(wheelKeys[i][1], w.xMm, -400.f, 400.f);
        v(wheelKeys[i][2], w.yMm, -700.f, 200.f);
        v(wheelKeys[i][3], w.zMm, -1000.f, -200.f);
        v(wheelKeys[i][4], w.tiltDeg, -20.f, 70.f);
        v(wheelKeys[i][5], w.sizePercent, 70.f, 130.f);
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
    const char* const padNames[kPadKeys] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "comma", "enter",
                                            "plus", "minus", "times", "divide", "numlock"};
    for (int i = 0; i < kPadSlots; ++i) {
        const std::string name = "pad_" + (i < kPadKeys ? padNames[i] : "shelf" + std::to_string(i - kPadKeys + 1));
        v((name + "_label").c_str(), c.pad.buttons[i].label);
        v((name + "_color").c_str(), c.pad.buttons[i].color, 0, kPadColors - 1);
        v((name + "_signal").c_str(), c.pad.buttons[i].signal, 0, 254);
        v((name + "_command").c_str(), c.pad.buttons[i].command, 0, int{kPadCommandMax});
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
};

}  // namespace

Config Config::parse(const std::string& text) {
    Config c;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        visit(c, Reader{key, value});
    }
    normalizePad(c.pad);
    return c;
}

std::string Config::serialize() const {
    std::string out = "# VR-Assistent. Wird vom Programm geschrieben und von der Layer in iRacing gelesen.\n";
    Config copy = *this;
    visit(copy, Writer{out});
    return out;
}

}  // namespace vra
