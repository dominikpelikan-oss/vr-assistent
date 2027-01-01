#include "core/telemetry.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

#include "core/wheel.h"

namespace vra {
namespace {

// Aufbau laut irsdk_defines.h; alle Zahlen 32 Bit, Little Endian.
enum Header : size_t {
    kStatus = 4, kInfoLength = 16, kInfoOffset = 20, kVarCount = 24, kVarOffset = 28, kBufferCount = 32,
    kBufferLength = 36, kBuffers = 48, kBufferSize = 16
};
enum Variable : size_t {
    kType = 0, kOffset = 4, kItems = 8, kName = 16, kNameLength = 32, kText = 48, kTextLength = 64, kUnit = 112, kVariableSize = 144
};
constexpr int32_t kTypeBool = 1, kTypeInt = 2, kTypeBits = 3, kTypeFloat = 4, kTypeDouble = 5, kMaxBuffers = 4;

// Wie die Werte in iRacing heißen. Reihenfolge wie Field.
constexpr const char* kFieldNames[] = {"SteeringWheelAngle", "IsOnTrack", "Gear", "PitSvFlags", "PitSvFuel", "Speed",
                                       "SolarAltitude", "SolarAzimuth", "YawNorth", "Skies", "Precipitation"};
static_assert(std::size(kFieldNames) == static_cast<size_t>(Field::Count));

// Der Speicher gehört dem Spiel: Jede Angabe darin wird vor Gebrauch gegen seine Größe geprüft.
template <class T>
bool get(std::span<const uint8_t> memory, int64_t at, T& out) {
    if (at < 0 || static_cast<uint64_t>(at) + sizeof(T) > memory.size()) return false;
    std::memcpy(&out, memory.data() + at, sizeof(T));
    return true;
}
int32_t number(std::span<const uint8_t> memory, int64_t at) {
    int32_t value = 0;
    return get(memory, at, value) ? value : 0;
}

// Wert hinter "schlüssel:" ab der Stelle from, bis zum Zeilenende.
std::string_view valueAfter(std::string_view text, std::string_view key, size_t from) {
    const size_t at = text.find(key, from);
    if (at == std::string_view::npos) return {};
    std::string_view value = text.substr(at + key.size());
    value = value.substr(0, value.find_first_of("\r\n"));
    while (!value.empty() && (value.front() == ' ' || value.front() == '"')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '"')) value.remove_suffix(1);
    return value;
}

std::string_view sessionInfo(std::span<const uint8_t> memory) {
    const int64_t offset = number(memory, kInfoOffset), size = number(memory, kInfoLength);
    if (offset <= 0 || size <= 0 || static_cast<uint64_t>(offset + size) > memory.size()) return {};
    const std::string_view info(reinterpret_cast<const char*>(memory.data()) + offset, static_cast<size_t>(size));
    return info.substr(0, info.find('\0'));
}

// Eintrag des Spielers in der Fahrerliste.
std::string_view playerEntry(std::string_view info) {
    const std::string_view index = valueAfter(info, "DriverCarIdx:", 0);
    int player = -1;
    if (std::from_chars(index.data(), index.data() + index.size(), player).ec != std::errc{}) return {};
    // Die Fahrerliste beginnt jeden Eintrag mit "- CarIdx: <Nummer>".
    const std::string entry = "- CarIdx: " + std::to_string(player) + "\n";
    size_t begin = info.find(entry);
    if (begin == std::string_view::npos) return {};
    begin += entry.size();
    return info.substr(begin, info.find("- CarIdx:", begin) - begin);
}

// Liest einen Wert, gleich in welcher Form iRacing ihn ablegt. false: gibt es nicht oder ist unbrauchbar.
bool value(std::span<const uint8_t> memory, int64_t base, int32_t type, int32_t offset, double& out) {
    if (base <= 0 || offset < 0) return false;
    const int64_t at = base + offset;
    uint8_t byte = 0;
    int32_t whole = 0;
    float single = 0;
    double wide = 0;
    bool ok = false;
    switch (type) {
        case kTypeBool: ok = get(memory, at, byte), wide = byte != 0; break;
        case kTypeInt:
        case kTypeBits: ok = get(memory, at, whole), wide = whole; break;
        case kTypeFloat: ok = get(memory, at, single), wide = single; break;
        case kTypeDouble: ok = get(memory, at, wide); break;
        default: break;
    }
    if (!ok || !std::isfinite(wide)) return false;
    out = wide;
    return true;
}

// Ein Datensatz und wo darin etwas steht.
struct Record {
    std::span<const uint8_t> memory;
    const TelemetryLayout& layout;
    int64_t base;

    bool get(Field field, double& out) const {
        const TelemetryLayout::Place& place = layout.fields[static_cast<size_t>(field)];
        return value(memory, base, place.type, place.offset, out);
    }
    float number(Field field, float lo, float hi, float fallback = 0) const {
        double v = 0;
        return get(field, v) ? clampf(static_cast<float>(v), lo, hi) : fallback;
    }
    int32_t whole(Field field) const {
        double v = 0;
        return get(field, v) && std::fabs(v) < 2147483648.0 ? static_cast<int32_t>(v) : 0;
    }
};

// Ruft fn(Name, Typ, Lage, Anfang der Beschreibung) für jeden Wert auf, den iRacing anbietet.
template <class Fn>
void forEachVariable(std::span<const uint8_t> memory, Fn&& fn) {
    const int64_t variables = number(memory, kVarOffset);
    const int32_t count = number(memory, kVarCount);
    for (int32_t i = 0; i < count; ++i) {
        const int64_t at = variables + int64_t{i} * static_cast<int64_t>(kVariableSize);
        char name[kNameLength + 1] = {};
        if (at < 0 || static_cast<uint64_t>(at) + kVariableSize > memory.size()) break;
        std::memcpy(name, memory.data() + at + kName, kNameLength);
        fn(name, number(memory, at + kType), number(memory, at + kOffset), at);
    }
}

// iRacing schreibt reihum in mehrere Datensätze; der mit dem höchsten Takt ist fertig. 0: keiner.
int64_t newestRecord(std::span<const uint8_t> memory) {
    if (!(number(memory, kStatus) & 1)) return 0;
    int32_t newest = -1;
    int64_t base = 0;
    for (int32_t i = 0; i < std::min(number(memory, kBufferCount), kMaxBuffers); ++i) {
        const int64_t at = static_cast<int64_t>(kBuffers + i * kBufferSize);
        const int32_t tick = number(memory, at);
        if (tick > newest) {
            newest = tick;
            base = number(memory, at + 4);
        }
    }
    return base;
}

}  // namespace

TelemetryLayout readTelemetryLayout(std::span<const uint8_t> memory) {
    TelemetryLayout layout;
    layout.car = carFromPath(valueAfter(playerEntry(sessionInfo(memory)), "CarPath:", 0));
    forEachVariable(memory, [&layout](const char* name, int32_t type, int32_t offset, int64_t) {
        for (size_t i = 0; i < std::size(kFieldNames); ++i) {
            if (!std::strcmp(name, kFieldNames[i])) layout.fields[i] = {offset, type};
        }
    });
    return layout;
}

CarState readCarState(std::span<const uint8_t> memory, const TelemetryLayout& layout) {
    const Record record{memory, layout, newestRecord(memory)};
    CarState state;
    double steering = 0, onTrack = 0;
    if (!record.get(Field::Steering, steering) || !record.get(Field::OnTrack, onTrack)) return state;
    state.car = layout.car;
    state.driving = onTrack != 0;
    state.steering = record.number(Field::Steering, -30, 30);
    state.gear = record.whole(Field::Gear);
    state.speed = record.number(Field::Speed, 0, 200);
    double sun = 0;
    if (record.get(Field::SunAltitude, sun)) {
        state.scene.known = true;
        state.scene.sunAltitude = record.number(Field::SunAltitude, -kPi / 2, kPi / 2);
        state.scene.sunAzimuth = record.number(Field::SunAzimuth, -100, 100);
        state.scene.heading = record.number(Field::Heading, -100, 100);
        state.scene.skies = record.whole(Field::Skies);
        state.scene.rain = record.number(Field::Rain, 0, 1);
    }
    return state;
}

PitState readPitState(std::span<const uint8_t> memory, const TelemetryLayout& layout) {
    const Record record{memory, layout, newestRecord(memory)};
    PitState state;
    state.services = record.whole(Field::PitServices);
    state.fuelLiters = record.number(Field::PitFuel, 0, 1000);
    return state;
}

std::string describeTelemetry(std::span<const uint8_t> memory) {
    std::string out;
    const std::string_view info = sessionInfo(memory), player = playerEntry(info);
    for (const char* key : {"TrackName:", "TrackConfigName:", "TrackSkies:", "DriverHeadPosX:", "DriverHeadPosY:", "DriverHeadPosZ:"}) {
        out += std::string(key) + " " + std::string(valueAfter(info, key, 0)) + "\n";
    }
    for (const char* key : {"CarPath:", "CarScreenName:", "CarDesignStr:", "HelmetDesignStr:", "SuitDesignStr:"}) {
        out += std::string(key) + " " + std::string(valueAfter(player, key, 0)) + "\n";
    }
    const int64_t base = newestRecord(memory);
    forEachVariable(memory, [&](const char* name, int32_t type, int32_t offset, int64_t at) {
        const auto text = [&](size_t from, size_t size) {
            std::string s(reinterpret_cast<const char*>(memory.data()) + at + from, size);
            return s.substr(0, s.find('\0'));
        };
        double v = 0;
        char line[64];
        std::snprintf(line, sizeof(line), value(memory, base, type, offset, v) ? "%.6g" : "-", v);
        out += std::string(name) + " | Typ " + std::to_string(type) + " x " + std::to_string(number(memory, at + kItems)) + " | " +
               text(kUnit, 32) + " | " + text(kText, kTextLength) + " | " + line + "\n";
    });
    return out;
}

}  // namespace vra
