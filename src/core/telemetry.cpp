#include "core/telemetry.h"

#include <charconv>
#include <cmath>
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
enum Variable : size_t { kType = 0, kOffset = 4, kName = 16, kNameLength = 32, kVariableSize = 144 };
constexpr int32_t kTypeBool = 1, kTypeInt = 2, kTypeBits = 3, kTypeFloat = 4, kMaxBuffers = 4;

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

int playerCar(std::string_view info) {
    const std::string_view index = valueAfter(info, "DriverCarIdx:", 0);
    int player = -1;
    if (std::from_chars(index.data(), index.data() + index.size(), player).ec != std::errc{}) return -1;
    // Die Fahrerliste beginnt jeden Eintrag mit "- CarIdx: <Nummer>".
    const std::string entry = "- CarIdx: " + std::to_string(player) + "\n";
    size_t begin = info.find(entry);
    if (begin == std::string_view::npos) return -1;
    begin += entry.size();
    return carFromPath(valueAfter(info.substr(begin, info.find("- CarIdx:", begin) - begin), "CarPath:", 0));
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
    const int64_t infoOffset = number(memory, kInfoOffset), infoLength = number(memory, kInfoLength);
    if (infoOffset > 0 && infoLength > 0 && static_cast<uint64_t>(infoOffset + infoLength) <= memory.size()) {
        std::string_view info(reinterpret_cast<const char*>(memory.data()) + infoOffset, static_cast<size_t>(infoLength));
        layout.car = playerCar(info.substr(0, info.find('\0')));
    }
    const int64_t variables = number(memory, kVarOffset);
    const int32_t count = number(memory, kVarCount);
    for (int32_t i = 0; i < count; ++i) {
        const int64_t at = variables + int64_t{i} * static_cast<int64_t>(kVariableSize);
        char name[kNameLength + 1] = {};
        if (at < 0 || static_cast<uint64_t>(at) + kVariableSize > memory.size()) break;
        std::memcpy(name, memory.data() + at + kName, kNameLength);
        const int32_t type = number(memory, at + kType), offset = number(memory, at + kOffset);
        if (type == kTypeFloat && !std::strcmp(name, "SteeringWheelAngle")) layout.steering = offset;
        if (type == kTypeBool && !std::strcmp(name, "IsOnTrack")) layout.onTrack = offset;
        if (type == kTypeInt && !std::strcmp(name, "Gear")) layout.gear = offset;
        if (type == kTypeBits && !std::strcmp(name, "PitSvFlags")) layout.pitServices = offset;
        if (type == kTypeFloat && !std::strcmp(name, "PitSvFuel")) layout.pitFuel = offset;
    }
    return layout;
}

CarState readCarState(std::span<const uint8_t> memory, const TelemetryLayout& layout) {
    CarState state;
    const int64_t base = newestRecord(memory);
    if (layout.steering < 0 || layout.onTrack < 0) return state;
    uint8_t onTrack = 0;
    float steering = 0;
    if (base <= 0 || !get(memory, base + layout.onTrack, onTrack) || !get(memory, base + layout.steering, steering)) return state;
    state.car = layout.car;
    state.driving = onTrack != 0;
    state.steering = std::isfinite(steering) ? clampf(steering, -30, 30) : 0;
    if (layout.gear >= 0) state.gear = number(memory, base + layout.gear);
    return state;
}

PitState readPitState(std::span<const uint8_t> memory, const TelemetryLayout& layout) {
    PitState state;
    const int64_t base = newestRecord(memory);
    if (base <= 0) return state;
    float fuel = 0;
    if (layout.pitServices >= 0) state.services = number(memory, base + layout.pitServices);
    if (layout.pitFuel >= 0 && get(memory, base + layout.pitFuel, fuel) && std::isfinite(fuel)) state.fuelLiters = fuel;
    return state;
}

}  // namespace vra
