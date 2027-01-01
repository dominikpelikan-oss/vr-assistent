// Prüft die Spracherkennung mit vorgelesenen Sätzen, ohne Mikrofon.
//     voice_check <Ordner> deutsch    alle Sätze des Programms, braucht das deutsche Sprachpaket
//     voice_check <Ordner> englisch   dieselbe Technik mit ein paar englischen Sätzen
// Rückgabe: 0 gut, 1 Fehler, 5 Sprache fehlt in Windows.
#include <algorithm>
#include <cstdio>
#include <string>

#include "app/speech.h"
#include "core/voice.h"

using namespace vra;

namespace {

struct Heard {
    std::string text;
    float confidence = 0;
};

Heard hear(SpeechEngine& engine) {
    Heard out;
    if (!engine.listen(true)) return out;
    const ULONGLONG start = GetTickCount64();
    for (bool closed = false; !closed && GetTickCount64() - start < 15000;) {
        WaitForSingleObject(engine.event(), 200);
        for (const SpeechEvent& event : engine.poll()) {
            if (event.kind == SpeechEvent::Kind::Heard && event.confidence >= out.confidence) out = {event.text, event.confidence};
            closed |= event.kind == SpeechEvent::Kind::Closed;
        }
    }
    return out;
}

enum Result { Good, Broken, Missing };

// Liest text vor und lässt die Erkennung zuhören.
Result hearSpoken(SpeechVoice& voice, SpeechEngine& engine, const std::string& folder, LANGID language, const std::vector<std::string>& phrases,
                  const std::vector<std::string>& numbers, const std::string& text, Heard& heard) {
    const std::wstring file = widen(folder + "\\satz.wav");
    engine.close();  // gibt die vorige Tondatei frei
    if (const HRESULT written = voice.saveTo(text, file.c_str()); FAILED(written)) {
        std::printf("FEHLER: Tondatei nicht geschrieben: 0x%08lX\n", written);
        return Broken;
    }
    const auto problem = engine.open(phrases, numbers, "", language, file.c_str());
    if (problem == SpeechEngine::Problem::NoLanguage) return Missing;
    if (problem != SpeechEngine::Problem::None) {
        std::printf("FEHLER: Erkennung startet nicht (%d): 0x%08lX, siehe sprache.log\n", static_cast<int>(problem), engine.error());
        return Broken;
    }
    heard = hear(engine);
    return Good;
}

int english(const std::string& folder) {
    SpeechVoice voice;
    SpeechEngine engine;
    if (!voice.open(0x409)) return 5;
    int wrong = 0;
    for (const char* text : {"forty five liters", "add twenty liters", "one hundred twenty liters", "all tires", "no tires", "left tires", "clean the windshield",
                             "pit limiter", "what a beautiful morning it is today"}) {
        Heard heard;
        const Result result = hearSpoken(voice, engine, folder, 0x409, {"# liters", "add # liters", "all tires", "no tires", "left tires", "clean the windshield", "pit limiter"},
                                         {"ten", "twenty", "forty five", "sixty", "one hundred twenty"}, text, heard);
        if (result != Good) return result == Missing ? 5 : 1;
        const std::string wanted = std::string_view(text).starts_with("what") ? "" : text;
        const bool right = heard.confidence < 0.35f ? wanted.empty() : heard.text == wanted;
        wrong += !right;
        std::printf("%s: \"%s\" -> \"%s\" %.2f\n", right ? "ok" : "FALSCH", text, heard.text.c_str(), heard.confidence);
    }
    return wrong ? 1 : 0;
}

int german(const std::string& folder) {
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
    std::vector<std::string> phrases, spoken, together, apart;
    int next = 0;
    for (const VoicePhrase& p : book) {
        phrases.push_back(p.text);
        const size_t at = p.text.find('#');
        for (int i = 0; i < (at == std::string::npos ? 1 : 6); ++i) {
            spoken.push_back(p.text);
            if (at != std::string::npos) spoken.back().replace(at, 1, numberWords((next++ * 37) % 130 + 2).front());
        }
    }
    const std::vector<std::string> both = voiceNumbers();
    for (const std::string& n : both) (n.find(' ') == std::string::npos ? together : apart).push_back(n);
    for (const std::string& n : together) {  // kurze Zahlen gibt es nur an einem Stück
        const int value = findVoiceCommand(book, n + " liter")->value;
        if (std::none_of(apart.begin(), apart.end(), [&](const std::string& a) { return findVoiceCommand(book, a + " liter")->value == value; })) apart.push_back(n);
    }
    const std::vector<std::string> foreign = {"das Wetter ist heute wirklich schön", "ich fahre gleich noch eine Runde", "wer hat an der Uhr gedreht", "Achtung, Auto links",
                                              "ich komme diese Runde an die Box", "hast du das gerade gesehen", "das war aber knapp", "noch fünf Minuten bis zum Ende"};

    struct Way {
        const char* name;
        const std::vector<std::string>* numbers;
    };
    const Way ways[] = {{"beides", &both}, {"zusammen", &together}, {"getrennt", &apart}};
    int asked = 0, failed = 0, harmful = 0;
    for (const Way& way : ways) {
        for (int who = 0; who < 4; ++who) {
            SpeechVoice voice;
            SpeechEngine engine;
            if (!voice.open(kGerman, who)) {
                std::printf("Stimme %d fehlt\n", who);
                if (who == 0) return 5;
                continue;
            }
            if (who == 1) continue;  // dieselbe Sprecherin wie 0
            int good = 0, unsure = 0, wrong = 0, believed = 0, trusted = 0;
            float worst = 0;
            for (const std::string& text : spoken) {
                Heard heard;
                if (const Result result = hearSpoken(voice, engine, folder, kGerman, phrases, *way.numbers, text, heard); result != Good) return result == Missing ? 5 : 1;
                const auto x = findVoiceCommand(book, text), y = findVoiceCommand(book, heard.text);
                const bool right = x && y && x->action == y->action && x->value == y->value && x->signal == y->signal && x->command == y->command;
                const bool sure = y && voiceTrusted(*y, heard.confidence);
                good += right && sure, unsure += right && !sure, wrong += !right, believed += !right && sure;
                if (!right) worst = std::max(worst, heard.confidence);
                if (!right || !sure) std::printf("  %s \"%s\" -> \"%s\" %.2f\n", right ? "unsicher" : sure ? "FALSCH" : "unverstanden", text.c_str(), heard.text.c_str(), heard.confidence);
            }
            for (const std::string& text : foreign) {
                Heard heard;
                if (hearSpoken(voice, engine, folder, kGerman, phrases, *way.numbers, text, heard) != Good) return 1;
                const auto y = findVoiceCommand(book, heard.text);
                const bool sure = y && voiceTrusted(*y, heard.confidence);
                trusted += sure;
                if (y) std::printf("  fremd%s \"%s\" -> \"%s\" %.2f\n", sure ? " GEGLAUBT" : "", text.c_str(), heard.text.c_str(), heard.confidence);
            }
            std::printf("Zahlen %s, Stimme %d: %zu Saetze, %d gut, %d unsicher, %d falsch (davon %d geglaubt, hoechste Sicherheit %.2f); %zu fremde, %d geglaubt\n", way.name, who,
                        spoken.size(), good, unsure, wrong, believed, worst, foreign.size(), trusted);
            std::fflush(stdout);
            if (&way == ways) {  // so arbeitet das Programm
                asked += static_cast<int>(spoken.size());
                failed += unsure + wrong - believed;
                harmful += believed + trusted;
            }
        }
    }
    std::printf("Im Programm: %d Saetze, %d nicht verstanden, %d falsch ausgefuehrt\n", asked, failed, harmful);
    return failed * 12 > asked || harmful * 50 > asked ? 1 : 0;  // künstliche Stimmen sprechen nicht alles deutlich
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 1;
    SetConsoleOutputCP(CP_UTF8);
    openLog(L"sprache.log");
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    std::printf("%zu Mikrofone\n", microphoneNames().size());
    const int result = std::string(argv[2]) == "englisch" ? english(argv[1]) : german(argv[1]);
    if (result == 5) std::printf("Sprache fehlt in Windows\n");
    return result;
}
