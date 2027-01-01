#include "core/voice.h"

#include <algorithm>
#include <cmath>

#include "core/pit.h"

namespace vra {
namespace {

// Kleinbuchstaben samt Umlauten; alles außer Buchstaben, Ziffern und # trennt Wörter.
std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> out(1);
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == 0xC3 && i + 1 < text.size()) {
            auto next = static_cast<unsigned char>(text[++i]);
            if (next >= 0x84 && next <= 0x9C) next += 0x20;  // Ä, Ö, Ü
            out.back() += {static_cast<char>(c), static_cast<char>(next)};
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '#') {
            out.back() += static_cast<char>(c);
        } else if (c >= 'A' && c <= 'Z') {
            out.back() += static_cast<char>(c - 'A' + 'a');
        } else if (!out.back().empty()) {
            out.emplace_back();
        }
    }
    if (out.back().empty()) out.pop_back();
    return out;
}

std::string below100(int n) {
    static constexpr const char* kSmall[] = {"", "ein", "zwei", "drei", "vier", "fünf", "sechs", "sieben", "acht", "neun", "zehn", "elf", "zwölf",
                                             "dreizehn", "vierzehn", "fünfzehn", "sechzehn", "siebzehn", "achtzehn", "neunzehn"};
    static constexpr const char* kTens[] = {"", "", "zwanzig", "dreißig", "vierzig", "fünfzig", "sechzig", "siebzig", "achtzig", "neunzig"};
    if (n < 20) return kSmall[n];
    return (n % 10 ? std::string(kSmall[n % 10]) + "und" : "") + kTens[n / 10];
}

int numberOf(const std::string& word) {  // 0: keine Zahl
    if (!word.empty() && word.size() <= 3 && word.find_first_not_of("0123456789") == std::string::npos) {
        const int n = std::stoi(word);
        return n <= kVoiceLargest ? n : 0;
    }
    for (int n = 1; n <= kVoiceLargest; ++n) {
        for (const std::string& form : numberWords(n)) {
            if (form == word) return n;
        }
    }
    return 0;
}

// Abkürzungen und englische Wörter, wie sie klingen. Die deutsche Erkennung liest sie sonst falsch.
struct Sound {
    const char* word;
    const char* ways[2];
};
constexpr Sound kSounds[] = {{"tc", {"t c", "te ce"}}, {"abs", {"a b s", "a be es"}}, {"vr", {"v r", "vau er"}}, {"pit", {"pitt", "pitt"}},
                             {"limiter", {"limitter", "limitter"}}, {"dash", {"däsch", "desch"}}, {"chat", {"tschätt", "tschett"}},
                             {"buttonbox", {"button box", "batten box"}}, {"lichthupe", {"licht hupe", "licht hupe"}}, {"vorne", {"vorn", "vorn"}},
                             {"wischer", {"scheibenwischer", "scheiben wischer"}}};

// Fügt getrennt gehörte Zahlen zusammen: "vier und neunzig" wird zu "vierundneunzig".
std::vector<std::string> joinNumbers(const std::vector<std::string>& in) {
    std::vector<std::string> out;
    for (size_t i = 0; i < in.size(); ++i) {
        std::string best = in[i], text = in[i];
        size_t end = i;
        for (size_t j = i + 1; j < in.size() && j < i + 5; ++j) {
            text += in[j];
            if (numberOf(in[i]) && numberOf(text)) best = text, end = j;
        }
        out.push_back(best);
        i = end;
    }
    return out;
}

// Beschriftung einer Taste, so wie man sie ausspricht.
std::string spoken(const std::string& label) {
    std::string text;
    for (size_t i = 0; i < label.size(); ++i) {
        if (label[i] == '+') {
            text += " plus ";
        } else if (label[i] == '-') {
            text += " minus ";
        } else if (label.compare(i, 3, "\u2212") == 0) {
            text += " minus ";
            i += 2;
        } else if (label[i] == '#') {
            text += ' ';  // steht in den Sätzen für eine Zahl
        } else {
            text += label[i];
        }
    }
    std::string out;
    for (const std::string& word : words(text)) {
        const int number = word.find_first_not_of("0123456789") == std::string::npos ? numberOf(word) : 0;
        out += (out.empty() ? "" : " ") + (number == 1 ? "eins" : number ? numberWords(number).front() : word);
    }
    return out;
}

std::string tiresText(int tires) {
    switch (tires & kAllTires) {
        case 0: return "Keine Reifen";
        case kAllTires: return "Alle Reifen";
        case kLeftTires: return "Linke Reifen";
        case kRightTires: return "Rechte Reifen";
        case kFrontTires: return "Vordere Reifen";
        case kRearTires: return "Hintere Reifen";
        default: break;
    }
    static constexpr const char* kNames[] = {"vorne links", "vorne rechts", "hinten links", "hinten rechts"};
    std::string out = "Reifen ";
    for (int i = 0, n = 0; i < 4; ++i) {
        if (tires >> i & 1) out += (n++ ? " und " : "") + std::string(kNames[i]);
    }
    return out;
}

std::string liters(float amount) { return std::to_string(std::lround(amount)) + " Liter"; }

// Was in den Tank des Autos passt; 0: unbekannt.
int tankSize(const DashState& dash) {
    if (!(dash.fuelLiters > 0.5f) || !(dash.fuelShare > 0.02f) || dash.fuelShare > 1.01f) return 0;
    return std::min(static_cast<int>(std::ceil(dash.fuelLiters / dash.fuelShare - 0.05f)), kMostFuel);
}

int wantedFuel(const VoiceCommand& c, const DashState& dash) {
    const int now = static_cast<int>(std::lround(clampf(dash.pit.fuelLiters, 0, kMostFuel)));
    switch (c.action) {
        case VoiceAction::Fuel: return std::clamp(c.value, 1, kMostFuel);
        case VoiceAction::FuelMore: return std::clamp(now + c.value, 1, kMostFuel);
        case VoiceAction::FuelLess: return std::clamp(now - c.value, 1, kMostFuel);
        case VoiceAction::FuelFull: return tankSize(dash);
        default: return 0;
    }
}

std::string pitText(const PitState& pit) {
    std::string out;
    const auto add = [&out](const std::string& text) { out += (out.empty() ? "" : ", ") + text; };
    if (pit.services & kFuelFill) add(liters(pit.fuelLiters));
    if (pit.services & kAllTires) add(tiresText(pit.services));
    if (pit.services & kWindshieldFlag) add("Scheibe");
    if (pit.services & kFastRepairFlag) add("Schnellreparatur");
    return out.empty() ? "Nichts gewählt" : "Gewählt: " + out;
}

}  // namespace

std::vector<std::string> numberWords(int n) {
    if (n < 1 || n > kVoiceLargest) return {};
    if (n == 1) return {"ein", "einen", "eins"};
    if (n < 100) return {below100(n)};
    const int hundreds = n / 100, rest = n % 100;
    const std::string tail = rest == 1 ? "eins" : below100(rest);
    if (hundreds == 1) return {"hundert" + tail, "einhundert" + tail};
    return {below100(hundreds) + "hundert" + tail};
}

std::vector<std::string> voiceNumbers() {
    std::vector<std::string> out;
    for (int n = 1; n <= kVoiceLargest; ++n) {
        for (const std::string& word : numberWords(n)) {
            out.push_back(word);
            // Nach "hundert" und um "und" herum trennen. "hundert" selbst enthält kein "und" als Wort.
            std::string apart = word;
            const size_t hundred = apart.find("hundert");
            const size_t rest = hundred == std::string::npos ? 0 : hundred + 7;
            if (const size_t at = apart.find("und", rest); at != std::string::npos) apart.replace(at, 3, " und ");
            if (rest && rest < word.size()) apart.insert(rest, " ");
            if (apart != word) out.push_back(apart);
        }
    }
    return out;
}

bool voiceTrusted(const VoiceCommand& c, float confidence) {
    const bool number = c.action == VoiceAction::Fuel || c.action == VoiceAction::FuelMore || c.action == VoiceAction::FuelLess;
    // Gemessen mit voice_check: Richtiges liegt meist über 0,3, Hörfehler unter 0,2, fremde Sätze bei 0.
    return confidence >= (number ? 0.3f : 0.15f);
}

std::vector<VoicePhrase> voicePhrases(const PadConfig& pad) {
    using enum VoiceAction;
    std::vector<VoicePhrase> out;
    const auto add = [&out](std::initializer_list<const char*> texts, VoiceCommand command) {
        for (const char* text : texts) out.push_back({text, command});
    };
    add({"# liter", "# liter tanken", "tanke # liter", "tanken # liter"}, {Fuel});
    add({"# liter mehr", "# liter mehr tanken"}, {FuelMore});
    add({"# liter weniger", "# liter weniger tanken"}, {FuelLess});
    add({"volltanken", "voll tanken", "tank voll", "tank voll machen"}, {FuelFull});
    add({"nicht tanken", "kein sprit", "kein benzin"}, {FuelOff});
    add({"alle reifen", "alle vier reifen", "alle reifen wechseln", "vier neue reifen", "neue reifen", "reifen wechseln"}, {Tires, kAllTires});
    add({"keine reifen", "keine neuen reifen", "reifen nicht wechseln"}, {Tires, 0});
    add({"linke reifen", "reifen links"}, {Tires, kLeftTires});
    add({"rechte reifen", "reifen rechts"}, {Tires, kRightTires});
    add({"vordere reifen", "reifen vorne", "vorderreifen"}, {Tires, kFrontTires});
    add({"hintere reifen", "reifen hinten", "hinterreifen"}, {Tires, kRearTires});
    add({"reifen vorne links", "nur vorne links"}, {Tires, 1});
    add({"reifen vorne rechts", "nur vorne rechts"}, {Tires, 2});
    add({"reifen hinten links", "nur hinten links"}, {Tires, 4});
    add({"reifen hinten rechts", "nur hinten rechts"}, {Tires, 8});
    add({"scheibe", "scheibe reinigen", "scheibe putzen"}, {Windshield, 1});
    add({"keine scheibe", "scheibe nicht reinigen", "scheibe nicht putzen"}, {Windshield, 0});
    add({"schnellreparatur", "schnelle reparatur"}, {Repair, 1});
    add({"keine schnellreparatur", "keine schnelle reparatur"}, {Repair, 0});
    add({"kein service", "alles abwählen"}, {ClearPit});
    add({"was ist gewählt", "was ist eingestellt", "was machen wir"}, {AskPit});
    add({"wie viel sprit", "wie viel sprit ist im tank", "wie viel benzin"}, {AskFuel});
    add({"hände an", "hände zeigen"}, {Hands, 1});
    add({"hände aus", "hände ausblenden"}, {Hands, 0});
    add({"buttonbox an", "buttonbox zeigen"}, {Pad, 1});
    add({"buttonbox aus", "buttonbox ausblenden"}, {Pad, 0});

    constexpr int kF1 = 0x70, kF10 = 0x79;
    for (const PadFunction& f : padCatalog()) {
        if (f.signal >= kF1 && f.signal <= kF10) out.push_back({"zeige " + spoken(f.label), {Press, 0, f.signal, 0, f.label}});
    }
    for (int i = 0; i < kPadSlots; ++i) {
        const PadButton& b = pad.buttons[i];
        // Boxenbefehle gibt es oben genauer. "Sprechen" müsste gehalten werden.
        const bool macro = b.command > kPadChat;
        if (b.label.empty() || (b.command && !macro) || (!b.command && !b.signal)) continue;
        if (b.signal == 'S' || b.signal == 'I' || b.label == "Starter" || b.label == "Zündung" || b.label == "Sprechen") continue;
        const std::string text = spoken(b.label);
        const auto offer = [&](const std::string& said) {
            const bool known = said.empty() || std::any_of(out.begin(), out.end(), [&](const VoicePhrase& p) { return p.text == said; });
            if (!known) out.push_back({said, {Press, 0, b.command ? 0 : b.signal, b.command, b.label}});
        };
        offer(text);
        if (text == "pit limiter") {  // Englisch versteht die deutsche Erkennung schlecht
            for (const char* other : {"limiter", "boxenlimiter", "boxentempo"}) offer(other);
        }
    }
    for (size_t i = 0, count = out.size(); i < count; ++i) {
        for (int way = 0; way < 2; ++way) {
            std::string text;
            for (const std::string& word : words(out[i].text)) {
                const auto sound = std::find_if(std::begin(kSounds), std::end(kSounds), [&](const Sound& s) { return word == s.word; });
                text += (text.empty() ? "" : " ") + (sound == std::end(kSounds) ? word : sound->ways[way]);
            }
            if (std::none_of(out.begin(), out.end(), [&](const VoicePhrase& p) { return p.text == text; })) out.push_back({text, out[i].command, out[i].text});
        }
    }
    return out;
}

std::optional<VoiceCommand> findVoiceCommand(std::span<const VoicePhrase> phrases, std::string_view heard) {
    const std::vector<std::string> said = joinNumbers(words(heard));
    for (const VoicePhrase& phrase : phrases) {
        const std::vector<std::string> wanted = words(phrase.text);
        if (wanted.size() != said.size()) continue;
        VoiceCommand command = phrase.command;
        bool same = true;
        for (size_t i = 0; i < said.size() && same; ++i) {
            if (wanted[i] == "#") {
                command.value = numberOf(said[i]);
                same = command.value > 0;
            } else {
                same = wanted[i] == said[i];
            }
        }
        if (same) return command;
    }
    return std::nullopt;
}

std::vector<SimMessage> voiceMessages(const VoiceCommand& c, const DashState& dash) {
    using enum VoiceAction;
    const auto pit = [](int mode, int value = 0) { return SimMessage{kPitCommand, mode, value}; };
    switch (c.action) {
        case Fuel:
        case FuelMore:
        case FuelLess:
        case FuelFull: {
            const int amount = wantedFuel(c, dash);
            return amount > 0 ? std::vector{pit(kPitFuel, amount)} : std::vector<SimMessage>{};
        }
        case FuelOff: return {pit(kPitClearFuel)};
        case Tires: {
            // Einzeln abwählen kann iRacing nicht.
            std::vector<SimMessage> out{pit(kPitClearTires)};
            for (int i = 0; i < 4; ++i) {
                if (c.value >> i & 1) out.push_back(pit(kPitLeftFront + i));
            }
            return out;
        }
        case Windshield: return {pit(c.value ? kPitWindshield : kPitClearWindshield)};
        case Repair: return {pit(c.value ? kPitFastRepair : kPitClearFastRepair)};
        case ClearPit: return {pit(kPitClear)};
        case Press: return padMessages(c.command, dash.pit);
        default: return {};
    }
}

bool voiceDone(const VoiceCommand& c, const DashState& before, const DashState& after) {
    using enum VoiceAction;
    const int now = after.pit.services;
    switch (c.action) {
        // iRacing darf die Menge begrenzen, etwa auf die Größe des Tanks.
        case Fuel:
        case FuelMore:
        case FuelLess:
        case FuelFull: {
            const auto wanted = static_cast<float>(wantedFuel(c, before));
            return (now & kFuelFill) && (std::fabs(after.pit.fuelLiters - wanted) < 1.5f || after.pit.fuelLiters != before.pit.fuelLiters ||
                                         (wanted > before.pit.fuelLiters && (before.pit.services & kFuelFill)));
        }
        case FuelOff: return !(now & kFuelFill);
        case Tires: return (now & kAllTires) == c.value;
        case Windshield: return ((now & kWindshieldFlag) != 0) == (c.value != 0);
        case Repair: return ((now & kFastRepairFlag) != 0) == (c.value != 0);
        case ClearPit: return !(now & (kAllTires | kFuelFill | kWindshieldFlag | kFastRepairFlag));
        default: return true;
    }
}

std::string voiceAnswer(const VoiceCommand& c, const DashState& before, const DashState& after) {
    using enum VoiceAction;
    if (c.action == Press || c.action == Hands || c.action == Pad) return voiceMeaning(c);
    if (c.action == AskFuel) return std::isfinite(after.fuelLiters) ? "Im Tank: " + liters(after.fuelLiters) : "Das geht nur im Auto";
    if (!after.pitKnown) return "Das geht nur im Auto";
    if (c.action == AskPit) return pitText(after.pit);
    if (c.action == FuelFull && !tankSize(before)) return "Die Größe des Tanks ist nicht bekannt";
    if (!voiceDone(c, before, after)) return "iRacing hat das nicht übernommen";
    if (c.action <= FuelFull) return "Tanken: " + liters(after.pit.fuelLiters);
    return voiceMeaning(c);
}

std::string voiceMeaning(const VoiceCommand& c) {
    using enum VoiceAction;
    switch (c.action) {
        case Fuel: return "Tanken: " + std::to_string(c.value) + " Liter";
        case FuelMore: return std::to_string(c.value) + " Liter mehr tanken";
        case FuelLess: return std::to_string(c.value) + " Liter weniger tanken";
        case FuelFull: return "Volltanken";
        case FuelOff: return "Nicht tanken";
        case Tires: return tiresText(c.value);
        case Windshield: return c.value ? "Scheibe reinigen" : "Scheibe nicht reinigen";
        case Repair: return c.value ? "Schnellreparatur" : "Keine Schnellreparatur";
        case ClearPit: return "Kein Service";
        case AskPit: return "Was ist gewählt?";
        case AskFuel: return "Wie viel Sprit?";
        case Press: return c.name;
        case Hands: return c.value ? "Hände an" : "Hände aus";
        case Pad: return c.value ? "Buttonbox an" : "Buttonbox aus";
    }
    return {};
}

}  // namespace vra
