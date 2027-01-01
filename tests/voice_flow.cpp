// Ablauf der Sprachsteuerung (app/voice_control.h) gegen die iRacing-Attrappe. An die Stelle von Windows
// tritt eine Erkennung, die der Reihe nach vorgegebene Sätze "hört".
//     voice_flow <Ausgabedatei> <Datei für Fotos> <Datei, die das Rennen beendet>
#include <atomic>
#include <cstdio>
#include <mutex>

#include "app/sim_commands.h"
#include "app/speech.h"
#include "app/voice_control.h"

using namespace vra;

namespace {

std::string g_sentence;      // wird als Nächstes gehört
float g_confidence = 0.8f;
int g_step = 0;
std::atomic<bool> g_wait = false;
HANDLE g_event = nullptr;
std::FILE* g_out = nullptr;
std::mutex g_mutex;

void note(const char* what, const std::string& text) {
    const std::lock_guard lock(g_mutex);
    std::fprintf(g_out, "%s%s\n", what, text.c_str());
    std::fflush(g_out);
}

}  // namespace

// --- Nachgebildete Erkennung und Stimme ----------------------------------------------------------
namespace vra {

std::vector<std::string> microphoneNames() { return {"Testmikrofon"}; }
SpeechEngine::Problem SpeechEngine::open(const std::vector<std::string>& phrases, const std::vector<std::string>& numbers, const std::string&, LANGID, const wchar_t*, bool) {
    m_event = g_event;
    return phrases.size() > 40 && numbers.size() > 200 ? Problem::None : Problem::Failed;
}
void SpeechEngine::close() { m_event = nullptr; }
bool SpeechEngine::listen(bool on) {
    g_step = on ? 1 : 0;
    if (on) SetEvent(m_event);
    return true;
}
std::vector<SpeechEvent> SpeechEngine::poll() {
    if (g_step == 0 || (g_step == 8 && g_wait)) return {};
    ++g_step;
    if (g_step == 2) return {{SpeechEvent::Kind::Opened}};
    if (g_step == 5) return {{SpeechEvent::Kind::Noise}, {SpeechEvent::Kind::Level, {}, 0, 40}};
    if (g_step == 12) return {{SpeechEvent::Kind::Heard, g_sentence, g_confidence}};
    return {};
}
bool SpeechVoice::open(LANGID, int) { return true; }
void SpeechVoice::say(const std::string& text, int) { note("vorgelesen: ", text); }
void SpeechVoice::hush() {}

}  // namespace vra

namespace {

bool waitFor(auto&& condition, int seconds) {
    for (int i = 0; i < seconds * 100; ++i) {
        if (condition()) return true;
        Sleep(10);
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string photos = argc > 3 ? argv[2] : "", finish = argc > 3 ? argv[3] : "";
    // Wartet, bis das Bild gemacht ist (siehe mock_runtime.cpp).
    const auto photo = [&](const char* tag) {
        std::FILE* const file = std::fopen(photos.c_str(), "w");
        if (!file) return;
        std::fputs(tag, file);
        std::fclose(file);
        waitFor([&] { return GetFileAttributesA(photos.c_str()) == INVALID_FILE_ATTRIBUTES; }, 10);
    };
    g_out = argc > 3 ? std::fopen(argv[1], "w") : nullptr;
    if (!g_out) return 1;
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    LayerLink layer;
    HWND window = nullptr;
    const auto ready = [&] {
        window = FindWindowW(L"iRacingAttrappe", nullptr);
        const LayerStatus* const status = layer.get();
        return window && status && status->state == static_cast<int32_t>(LayerState::Running) && status->driving && GetForegroundWindow() == window;
    };
    if (!waitFor(ready, 40)) return 2;
    DWORD simulation = 0;
    GetWindowThreadProcessId(window, &simulation);
    Sleep(500);

    Config config;
    config.pad.buttons[kPadPlus] = {"TC +", 3, VK_ADD};
    VoiceControl control;
    control.start([](VoiceAction what, bool on) { note(what == VoiceAction::Hands ? "Hände: " : "Buttonbox: ", on ? "an" : "aus"); });
    control.update(config, simulation, true);
    if (!waitFor([&] { return control.status().state == VoiceStatus::State::Ready; }, 10)) return 3;
    for (const char* said : {"fünfundvierzig Liter", "fünf Liter mehr", "volltanken", "linke Reifen", "was ist gewählt", "wie viel Sprit", "TC plus", "genuscheltes Reifen", "Hände aus"}) {
        const bool mumbled = std::string_view(said).starts_with("genuschelt");
        g_sentence = mumbled ? "alle Reifen" : said;  // ähnlich klingend, aber unsicher
        g_confidence = mumbled ? 0.1f : 0.8f;
        control.hold(VoiceControl::Pad, true);
        if (!waitFor([&] { return control.status().listening; }, 5)) return 4;
        const bool first = g_sentence == "fünfundvierzig Liter";
        g_wait = first;  // erst ein Bild vom Zuhören
        Sleep(first ? 500 : 900);
        if (first) photo("hoert");
        g_wait = false;
        if (first) Sleep(500);
        control.hold(VoiceControl::Pad, false);
        if (!waitFor([&] { return !control.status().listening; }, 8)) return 5;
        note((std::string(said) + " -> ").c_str(), control.status().answer);
        if (first) {
            Sleep(400);  // die Layer sieht alle 0,1 s nach
            photo("antwort");
        }
    }
    Sleep(3500);
    photo("danach");
    control.stop();
    std::fclose(g_out);
    std::fclose(std::fopen(finish.c_str(), "w"));
    return 0;
}
