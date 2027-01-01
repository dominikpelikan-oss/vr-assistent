// Prüft die Spracherkennung mit vorgelesenen Sätzen, ohne Mikrofon.
//     voice_check <Ordner> deutsch    alle Sätze des Programms, braucht das deutsche Sprachpaket
//     voice_check <Ordner> englisch   dieselbe Technik mit ein paar englischen Sätzen
// Mit "alles" dahinter vergleicht es auch Aufnahmen verschiedener Güte.
// Rückgabe: 0 gut, 1 Fehler, 5 Sprache fehlt in Windows.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>

#include "app/speech.h"
#include "core/voice.h"

using namespace vra;

namespace {

// Wie die Aufnahme klingt. Künstliche Stimmen beginnen sofort und haben zwischen den Wörtern völlige
// Stille, ein Mikrofon nie.
struct Way {
    const char* name;
    float lead = 0.6f;    // Sekunden vor und nach dem Satz
    float noise = 30;     // Rauschen, Effektivwert (32767 = ganz laut)
    bool level = true;    // alle gleich laut
    bool session = true;  // eine Erkennung für alle Sätze, wie im Programm
    bool newer = false;   // zweite Erkennung von Windows
};
constexpr Way kLikeProgram{"wie im Programm"};
constexpr Way kOthers[] = {{"unbearbeitet", 0, 0, false, false}, {"mit Vorlauf", 0.6f, 0, false, false}, {"mit Rauschen", 0.6f, 30, false, false},
                           {"gleich laut", 0.6f, 30, true, false}, {"lautes Rauschen", 0.6f, 150, true, true}, {"zweite Erkennung", 0.6f, 30, true, true, true}};

struct Material {
    LANGID language;
    std::vector<std::string> phrases, numbers, spoken, foreign;
    std::function<bool(const std::string&, const std::string&)> same;
    std::function<bool(const std::string&, float)> trusted;
};

bool dress(const std::wstring& file, const Way& way, bool tell) {
    std::FILE* in = _wfopen(file.c_str(), L"rb");
    if (!in) return false;
    std::vector<uint8_t> bytes(1 << 20);
    bytes.resize(std::fread(bytes.data(), 1, bytes.size(), in));
    std::fclose(in);
    size_t at = 12;
    uint32_t size = 0;
    for (; at + 8 < bytes.size(); at += 8 + size + (size & 1)) {
        std::memcpy(&size, &bytes[at + 4], 4);
        if (std::memcmp(&bytes[at], "data", 4) == 0) break;
    }
    if (at + 8 >= bytes.size()) return false;
    std::vector<int16_t> voice(std::min<size_t>(size, bytes.size() - at - 8) / 2);
    std::memcpy(voice.data(), &bytes[at + 8], voice.size() * 2);
    int peak = 1;
    for (const int16_t v : voice) peak = std::max(peak, std::abs(static_cast<int>(v)));
    if (tell) {
        const auto loud = [&](int16_t v) { return std::abs(static_cast<int>(v)) > peak / 50; };
        const auto first = std::find_if(voice.begin(), voice.end(), loud) - voice.begin();
        std::printf("  Aufnahme: %.2f s, Stille davor %.2f s, lauteste Stelle %d, %d Werte genau null\n", voice.size() / 16000.0, first / 16000.0, peak,
                    static_cast<int>(std::count(voice.begin(), voice.end(), int16_t{0})));
    }
    std::mt19937 random(7);
    std::normal_distribution<float> hiss(0, std::max(way.noise, 1e-3f));
    const size_t lead = static_cast<size_t>(way.lead * 16000);
    std::vector<int16_t> out(voice.size() + 2 * lead);
    for (size_t i = 0; i < out.size(); ++i) {
        const float v = i >= lead && i < lead + voice.size() ? voice[i - lead] * (way.level ? 12000.0f / peak : 1.0f) : 0;
        out[i] = static_cast<int16_t>(std::clamp(v + hiss(random), -32767.0f, 32767.0f));
    }
    const uint32_t length = static_cast<uint32_t>(out.size() * 2);
    const struct {
        char riff[4]; uint32_t rest; char wave[8]; uint32_t sixteen; uint16_t pcm, channels; uint32_t rate, perSecond; uint16_t block, bits; char data[4]; uint32_t length;
    } head{{'R', 'I', 'F', 'F'}, 36 + length, {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}, 16, 1, 1, 16000, 32000, 2, 16, {'d', 'a', 't', 'a'}, length};
    static_assert(sizeof(head) == 44);
    std::FILE* to = _wfopen(file.c_str(), L"wb");
    if (!to) return false;
    std::fwrite(&head, 1, sizeof(head), to);
    std::fwrite(out.data(), 2, out.size(), to);
    return std::fclose(to) == 0;
}

struct Heard {
    std::string text;
    float confidence = 0;
    bool closed = false;
};

Heard hear(SpeechEngine& engine) {
    Heard out;
    if (!engine.listen(true)) return out;
    const ULONGLONG start = GetTickCount64();
    while (!out.closed && GetTickCount64() - start < 10000) {
        WaitForSingleObject(engine.event(), 200);
        for (const SpeechEvent& event : engine.poll()) {
            const bool result = event.kind == SpeechEvent::Kind::Heard || event.kind == SpeechEvent::Kind::Unclear;
            if (result && !event.text.empty() && event.confidence >= out.confidence) out.text = event.text, out.confidence = event.confidence;
            out.closed |= event.kind == SpeechEvent::Kind::Closed;
        }
    }
    engine.listen(false);
    return out;
}

enum Result { Good, Broken, Missing };
struct Score {
    int asked = 0, done = 0, harmful = 0;  // gefragt, richtig ausgeführt, falsch ausgeführt
};

Result listenTo(const Material& m, const Way& way, int who, const std::string& folder, bool details, Score& score) {
    SpeechVoice voice;
    SpeechEngine engine;
    if (!voice.open(m.language, who)) return Missing;
    int number = 0, right = 0, done = 0, harmful = 0, silent = 0, foreign = 0;
    std::vector<float> sure;  // Sicherheit der richtigen
    float worst = 0, strange = 0;
    for (size_t i = 0; i < m.spoken.size() + m.foreign.size(); ++i) {
        const bool known = i < m.spoken.size();
        const std::string& text = known ? m.spoken[i] : m.foreign[i - m.spoken.size()];
        // Zwei Dateien im Wechsel, denn die vorige ist noch in Gebrauch.
        const std::wstring file = widen(folder + "\\satz" + std::to_string(number++ & 1) + ".wav");
        if (!way.session) engine.close();
        if (const HRESULT written = voice.saveTo(text, file.c_str()); FAILED(written) || !dress(file, way, i == 0 && !way.session)) {
            std::printf("FEHLER: Tondatei nicht geschrieben: 0x%08lX\n", written);
            return Broken;
        }
        if (!engine.event()) {
            const auto problem = engine.open(m.phrases, m.numbers, "", m.language, file.c_str(), way.newer);
            if (problem == SpeechEngine::Problem::NoLanguage) return Missing;
            if (problem != SpeechEngine::Problem::None) {
                std::printf("FEHLER: Erkennung startet nicht (%d): 0x%08lX\n", static_cast<int>(problem), engine.error());
                return Broken;
            }
        } else if (!engine.feed(file.c_str())) {
            std::printf("FEHLER: Tondatei nicht gelesen: 0x%08lX\n", engine.error());
            return Broken;
        }
        const Heard heard = hear(engine);
        if (!heard.closed) {
            std::printf("FEHLER: kein Ende nach 10 s bei \"%s\" (0x%08lX)\n", text.c_str(), engine.error());
            return Broken;
        }
        const bool trusted = m.trusted(heard.text, heard.confidence);
        if (!known) {
            foreign += trusted;
            strange = std::max(strange, heard.confidence);
            if (details && !heard.text.empty()) std::printf("  fremd%s \"%s\" -> \"%s\" %.2f\n", trusted ? " GEGLAUBT" : "", text.c_str(), heard.text.c_str(), heard.confidence);
            continue;
        }
        const bool same = m.same(text, heard.text);
        if (same) sure.push_back(heard.confidence);
        if (!same) worst = std::max(worst, heard.confidence);
        right += same, done += same && trusted, harmful += !same && trusted, silent += heard.text.empty();
        if (details && (!same || !trusted)) std::printf("  %s \"%s\" -> \"%s\" %.2f\n", same ? "unsicher" : trusted ? "FALSCH" : "unverstanden", text.c_str(), heard.text.c_str(), heard.confidence);
    }
    std::sort(sure.begin(), sure.end());
    const auto part = [&](float share) { return sure.empty() ? 0 : sure[static_cast<size_t>(share * (sure.size() - 1))]; };
    std::printf("%s, Stimme %d: %zu Saetze, %d richtig, davon %d sicher genug (Sicherheit 5%%: %.2f, 20%%: %.2f, Mitte %.2f); %d falsch ausgefuehrt, %d stumm, falsche bis %.2f; "
                "%zu fremde bis %.2f, %d geglaubt\n", way.name, who, m.spoken.size(), right, done, part(0.05f), part(0.2f), part(0.5f), harmful, silent, worst, m.foreign.size(), strange, foreign);
    std::fflush(stdout);
    score.asked += static_cast<int>(m.spoken.size());
    score.done += done;
    score.harmful += harmful + foreign;
    return Good;
}

Material english() {
    Material m{0x409};
    m.phrases = {"# liters", "add # liters", "all tires", "no tires", "left tires", "clean the windshield", "pit limiter"};
    m.numbers = {"ten", "twenty", "forty five", "sixty", "one hundred twenty"};
    m.spoken = {"forty five liters", "add twenty liters", "one hundred twenty liters", "all tires", "no tires", "left tires", "clean the windshield", "pit limiter"};
    m.foreign = {"what a beautiful morning it is today"};
    m.same = [](const std::string& a, const std::string& b) { return a == b; };
    m.trusted = [](const std::string& text, float confidence) { return !text.empty() && confidence >= 0.35f; };
    return m;
}

Material german() {
    // Die Buttonbox voll belegt, mit allem, was sich per Sprache auslösen lässt.
    PadConfig pad;
    int slot = 0;
    for (const PadFunction& f : padCatalog()) {
        const std::string_view label = f.label;
        const bool stop = f.command && f.command <= kPadChat;
        if (slot < kPadSlots && !stop && label != "Starter" && label != "Zündung" && label != "Sprechen" && !(f.signal >= 0x70 && f.signal <= 0x79) && f.command != kPadTalk) {
            placePad(pad, slot++, f);
        }
    }
    const std::vector<VoicePhrase> book = voicePhrases(pad);
    Material m{kGerman};
    int next = 0;
    for (const VoicePhrase& p : book) {
        m.phrases.push_back(p.text);
        const size_t at = p.text.find('#');
        for (int i = 0; i < (at == std::string::npos ? 1 : 6); ++i) {
            m.spoken.push_back(p.text);
            if (at != std::string::npos) m.spoken.back().replace(at, 1, numberWords((next++ * 37) % 130 + 2).front());
        }
    }
    m.numbers = voiceNumbers();
    m.foreign = {"das Wetter ist heute wirklich schön", "ich fahre gleich noch eine Runde", "wer hat an der Uhr gedreht", "Achtung, Auto links",
                 "ich komme diese Runde an die Box", "hast du das gerade gesehen", "das war aber knapp", "noch fünf Minuten bis zum Ende"};
    m.same = [book](const std::string& a, const std::string& b) {
        const auto x = findVoiceCommand(book, a), y = findVoiceCommand(book, b);
        return x && y && x->action == y->action && x->value == y->value && x->signal == y->signal && x->command == y->command;
    };
    m.trusted = [book](const std::string& text, float confidence) {
        const auto command = findVoiceCommand(book, text);
        return command && voiceTrusted(*command, confidence);
    };
    return m;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 1;
    SetConsoleOutputCP(CP_UTF8);
    openLog(L"sprache.log");
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    std::printf("%zu Mikrofone\n", microphoneNames().size());
    const Material m = std::string(argv[2]) == "englisch" ? english() : german();
    Score score;
    for (const int who : {0, 2, 3}) {  // 1 spricht wie 0
        const Result result = listenTo(m, kLikeProgram, who, argv[1], true, score);
        if (result == Good || (result == Missing && who)) continue;
        if (result == Missing) std::printf("Sprache fehlt in Windows\n");
        return result == Missing ? 5 : 1;
    }
    for (const Way& way : kOthers) {
        if (argc < 4) break;
        Score ignored;
        for (const int who : {0, 2, 3}) {
            if (const Result result = listenTo(m, way, who, argv[1], false, ignored); result != Good) {
                std::printf("%s, Stimme %d: %s\n", way.name, who, result == Missing ? "gibt es hier nicht" : "geht nicht");
                break;
            }
        }
    }
    std::printf("Wie im Programm: %d Saetze, %d richtig ausgefuehrt, %d falsch\n", score.asked, score.done, score.harmful);
    // Künstliche Stimmen sprechen nicht alles deutlich.
    return score.done * 10 < score.asked * 9 || score.harmful * 50 > score.asked ? 1 : 0;
}
