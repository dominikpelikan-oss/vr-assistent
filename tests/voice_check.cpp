// Prüft die Spracherkennung mit vorgelesenen Sätzen, ohne Mikrofon.
//     voice_check <Ordner> deutsch    alle Sätze des Programms, braucht das deutsche Sprachpaket
//     voice_check <Ordner> englisch   dieselbe Technik mit ein paar englischen Sätzen
// Rückgabe: 0 gut, 1 Fehler, 5 Sprache fehlt in Windows.
#include <cstdio>
#include <string>

#include "app/speech.h"
#include "core/voice.h"

using namespace vra;

namespace {

struct Heard {
    std::string text;
    float confidence = 0;
    bool closed = false;
};

Heard hear(SpeechEngine& engine) {
    Heard out;
    if (!engine.listen(true)) return out;
    const ULONGLONG start = GetTickCount64();
    while (!out.closed && GetTickCount64() - start < 15000) {
        WaitForSingleObject(engine.event(), 200);
        for (const SpeechEvent& event : engine.poll()) {
            if (event.kind == SpeechEvent::Kind::Heard && event.confidence >= out.confidence) out.text = event.text, out.confidence = event.confidence;
            if (event.kind == SpeechEvent::Kind::Closed) out.closed = true;
        }
    }
    return out;
}

int check(const std::string& folder, LANGID language, const std::vector<std::string>& phrases, const std::vector<std::string>& numbers,
          const std::vector<std::string>& spoken, const std::vector<std::string>& foreign, auto&& same) {
    SpeechVoice voice;
    SpeechEngine engine;
    const bool hasVoice = voice.open(language);
    int wrong = 0, trusted = 0;
    float least = 1;
    for (size_t i = 0; i < spoken.size() + foreign.size(); ++i) {
        const bool known = i < spoken.size();
        const std::string& text = known ? spoken[i] : foreign[i - spoken.size()];
        const std::wstring file = widen(folder + "\\satz.wav");
        engine.close();  // gibt die vorige Tondatei frei
        const HRESULT written = hasVoice ? voice.saveTo(text, file.c_str()) : S_OK;
        if (FAILED(written)) {
            std::printf("FEHLER: Tondatei nicht geschrieben: 0x%08lX\n", written);
            return 1;
        }
        const auto problem = engine.open(phrases, numbers, "", language, hasVoice ? file.c_str() : nullptr);
        if (problem == SpeechEngine::Problem::NoLanguage || !hasVoice) {
            std::printf("Sprache fehlt (Erkennung %s, Stimme %s)\n", problem == SpeechEngine::Problem::NoLanguage ? "nein" : "ja", hasVoice ? "ja" : "nein");
            return 5;
        }
        if (problem != SpeechEngine::Problem::None) {
            std::printf("FEHLER: Erkennung startet nicht (%d): 0x%08lX, siehe sprache.log\n", static_cast<int>(problem), engine.error());
            return 1;
        }
        const Heard heard = hear(engine);
        if (!known) {
            std::printf("fremd: \"%s\" -> \"%s\" %.2f\n", text.c_str(), heard.text.c_str(), heard.confidence);
            trusted += heard.confidence >= 0.35f;
            continue;
        }
        const bool right = same(text, heard.text);
        wrong += !right;
        if (right) least = std::min(least, heard.confidence);
        if (!right || spoken.size() < 20) std::printf("%s: \"%s\" -> \"%s\" %.2f\n", right ? "ok" : "FALSCH", text.c_str(), heard.text.c_str(), heard.confidence);
    }
    std::printf("%zu Saetze, %d falsch, geringste Sicherheit %.2f; %zu fremde, %d davon geglaubt\n", spoken.size(), wrong, least, foreign.size(), trusted);
    return wrong * 20 > static_cast<int>(spoken.size()) ? 1 : 0;  // künstliche Stimmen sprechen nicht alles deutlich
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 1;
    SetConsoleOutputCP(CP_UTF8);
    openLog(L"sprache.log");
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    std::printf("%zu Mikrofone\n", microphoneNames().size());
    if (std::string(argv[2]) == "englisch") {
        return check(argv[1], 0x409, {"# liters", "add # liters", "all tires", "no tires", "left tires", "clean the windshield", "pit limiter"},
                     {"ten", "twenty", "forty five", "sixty", "one hundred twenty"},
                     {"forty five liters", "add twenty liters", "one hundred twenty liters", "all tires", "no tires", "left tires", "clean the windshield", "pit limiter"},
                     {"what a beautiful morning it is today"}, [](const std::string& a, const std::string& b) { return a == b; });
    }
    PadConfig pad;
    int slot = 0;
    for (const PadFunction& f : padCatalog()) {
        const std::string_view label = f.label;
        if (slot < kPadSlots && (label.starts_with("TC") || label.starts_with("ABS") || label.starts_with("Bremse") || label == "Pit Limiter" || label == "Chat 1" ||
                                 label == "Lichthupe" || label == "Wischer")) {
            placePad(pad, slot++, f);
        }
    }
    const std::vector<VoicePhrase> book = voicePhrases(pad);
    std::vector<std::string> phrases, numbers, spoken;
    int next = 0;
    for (const VoicePhrase& p : book) {
        phrases.push_back(p.text);
        const size_t at = p.text.find('#');
        if (at == std::string::npos) {
            spoken.push_back(p.text);
            continue;
        }
        for (int i = 0; i < 6; ++i) spoken.push_back(std::string(p.text).replace(at, 1, numberWords((next++ * 37) % 130 + 2).front()));
    }
    for (int n = 1; n <= kVoiceLargest; ++n) {
        for (const std::string& word : numberWords(n)) numbers.push_back(word);
    }
    return check(argv[1], kGerman, phrases, numbers, spoken,
                 {"das Wetter ist heute wirklich schön", "ich fahre gleich noch eine Runde", "wer hat an der Uhr gedreht", "Achtung, Auto links"},
                 [&](const std::string& a, const std::string& b) {
                     const auto x = findVoiceCommand(book, a), y = findVoiceCommand(book, b);
                     return x && y && x->action == y->action && x->value == y->value && x->signal == y->signal && x->command == y->command;
                 });
}
