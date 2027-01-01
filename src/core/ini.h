// Liest und ändert einzelne Zahlen in einer fremden INI-Datei, ohne sonst etwas daran zu verändern.
#pragma once

#include <charconv>
#include <optional>
#include <string>
#include <string_view>

namespace vra {

// Stelle der Zahl hinter "key=" im Abschnitt [section]; Länge 0, wenn es sie nicht gibt.
inline std::pair<size_t, size_t> findIniNumber(std::string_view text, std::string_view section, std::string_view key) {
    const auto trimmed = [](std::string_view s) {
        const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
        return a == std::string_view::npos ? std::string_view{} : s.substr(a, b - a + 1);
    };
    bool inside = false;
    for (size_t begin = 0; begin < text.size();) {
        const size_t end = std::min(text.find('\n', begin), text.size());
        const std::string_view line = text.substr(begin, end - begin), plain = trimmed(line);
        if (!plain.empty() && plain.front() == '[') inside = plain.substr(1, plain.find(']') - 1) == section;
        const size_t equals = line.find('=');
        if (inside && equals != std::string_view::npos && trimmed(line.substr(0, equals)) == key) {
            const size_t at = line.find_first_not_of(" \t", equals + 1);
            if (at == std::string_view::npos) return {0, 0};
            size_t stop = at;
            while (stop < line.size() && (line[stop] == '-' || (line[stop] >= '0' && line[stop] <= '9'))) ++stop;
            return {begin + at, stop - at};
        }
        begin = end + 1;
    }
    return {0, 0};
}

inline std::optional<int> iniNumber(std::string_view text, std::string_view section, std::string_view key) {
    const auto [at, length] = findIniNumber(text, section, key);
    int value = 0;
    if (!length || std::from_chars(text.data() + at, text.data() + at + length, value).ec != std::errc{}) return std::nullopt;
    return value;
}

// false: Den Eintrag gibt es nicht, text bleibt unverändert.
inline bool setIniNumber(std::string& text, std::string_view section, std::string_view key, int value) {
    const auto [at, length] = findIniNumber(text, section, key);
    if (!length) return false;
    text.replace(at, length, std::to_string(value));
    return true;
}

}  // namespace vra
