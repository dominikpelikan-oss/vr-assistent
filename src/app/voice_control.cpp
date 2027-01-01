#include "app/voice_control.h"

#include <algorithm>

#include "app/sim_commands.h"
#include "app/speech.h"
#include "win/telemetry_source.h"

namespace vra {
namespace {

constexpr ULONGLONG kTail = 700;         // so lange hört es nach dem Loslassen noch zu, ms
constexpr ULONGLONG kLongestTail = 2500; // höchstens, wenn noch gesprochen wird

bool samePhrases(const std::vector<VoicePhrase>& a, const std::vector<VoicePhrase>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const VoicePhrase& p, const VoicePhrase& q) {
        return p.text == q.text && p.command.signal == q.command.signal && p.command.command == q.command.command;
    });
}

// Alles, was nur der eigene Thread benutzt.
class Worker {
public:
    explicit Worker(const std::function<void(VoiceAction, bool)>& show) : m_show(show) {}

    SpeechEngine engine;
    SpeechVoice voice;

    void notice(VoiceNotice kind, const std::string& text) {
        LayerStatus* const layer = m_layer.get();
        if (!layer) return;
        layer->noticeCount = layer->noticeCount + 1;  // ungerade: wird gerade geschrieben
        MemoryBarrier();
        layer->notice = static_cast<int32_t>(kind);
        size_t length = std::min(text.size(), sizeof(layer->noticeText) - 1);
        while (length < text.size() && length > 0 && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80) --length;
        std::memcpy(layer->noticeText, text.data(), length);
        layer->noticeText[length] = 0;
        layer->noticeTick = GetTickCount();
        MemoryBarrier();
        layer->noticeCount = layer->noticeCount + 1;
    }
    void stillListening() {
        if (LayerStatus* const layer = m_layer.get(); layer && layer->notice == static_cast<int32_t>(VoiceNotice::Listening)) layer->noticeTick = GetTickCount();
    }
    void forgetLayer() { m_layer.close(); }

    std::string execute(const VoiceCommand& command, DWORD simulation) {
        if (!simulation) return "Verstanden: " + voiceMeaning(command);
        m_telemetry.refresh();
        const DashState before = m_telemetry.readDash();
        if (command.action == VoiceAction::Hands || command.action == VoiceAction::Pad) m_show(command.action, command.value != 0);
        if (command.signal) {
            DWORD foreground = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
            if (foreground != simulation) return "iRacing ist nicht im Vordergrund";
            sendKey(command.signal, true);
            Sleep(70);
            sendKey(command.signal, false);
        }
        const std::vector<SimMessage> messages = before.pitKnown ? voiceMessages(command, before) : std::vector<SimMessage>{};
        DashState after = before;
        if (!messages.empty()) {
            sendSim(messages);
            // iRacing braucht einen Moment, bis der neue Stand in der Telemetrie steht.
            for (int i = 0; i < 9; ++i) {
                Sleep(i == 0 ? 250 : 70);
                after = m_telemetry.readDash();
                if (voiceDone(command, before, after)) break;
            }
        }
        return voiceAnswer(command, before, after);
    }

private:
    const std::function<void(VoiceAction, bool)>& m_show;
    LayerLink m_layer;
    TelemetrySource m_telemetry;
};

}  // namespace

void VoiceControl::start(std::function<void(VoiceAction, bool)> show) {
    m_show = std::move(show);
    m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_thread = std::thread(&VoiceControl::run, this);
}

void VoiceControl::stop() {
    if (!m_thread.joinable()) return;
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    SetEvent(m_wake);
    m_thread.join();
    CloseHandle(m_wake);
    m_wake = nullptr;
}

void VoiceControl::update(const Config& config, DWORD simulation, bool ready) {
    Wanted wanted{ready && config.voice.enabled, config.voice, voicePhrases(config.pad), simulation};
    {
        const std::lock_guard lock(m_mutex);
        const VoiceConfig &a = wanted.config, &b = m_wanted.config;
        if (wanted.ready == m_wanted.ready && wanted.simulation == m_wanted.simulation && a.speak == b.speak && a.volume == b.volume &&
            a.microphone == b.microphone && samePhrases(wanted.phrases, m_wanted.phrases)) {
            return;
        }
        m_wanted = std::move(wanted);
    }
    SetEvent(m_wake);
}

void VoiceControl::hold(Source source, bool down) {
    {
        const std::lock_guard lock(m_mutex);
        const int held = down ? m_held | source : m_held & ~source;
        if (held == m_held) return;
        if (!m_held) ++m_presses;
        m_held = held;
    }
    SetEvent(m_wake);
}

VoiceStatus VoiceControl::status() const {
    const std::lock_guard lock(m_mutex);
    return m_status;
}

void VoiceControl::run() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Worker worker(m_show);
        bool loaded = false, listening = false, opened = false, answered = false, noise = false;
        ULONGLONG pressedAt = 0, releasedAt = 0;
        unsigned pressesSeen = 0;
        Wanted active;
        std::string unsaid;  // wird erst vorgelesen, wenn das Mikrofon zu ist
        const auto report = [this](auto&& change) {
            const std::lock_guard lock(m_mutex);
            change(m_status);
        };
        const auto finish = [&] {
            worker.engine.listen(false);
            listening = false;
            report([](VoiceStatus& s) { s.listening = false, s.level = 0; });
            if (!answered && releasedAt - pressedAt > 300) {
                unsaid = "Nicht verstanden";
                worker.notice(VoiceNotice::Failed, unsaid);
                report([&](VoiceStatus& s) { s.heard.clear(), s.answer = unsaid; });
            } else if (!answered) {
                worker.notice(VoiceNotice::None, "");
            }
            if (active.config.speak && !unsaid.empty()) worker.voice.say(unsaid, active.config.volume);
            unsaid.clear();
        };
        for (;;) {
            const HANDLE events[] = {m_wake, worker.engine.event()};
            WaitForMultipleObjects(events[1] ? 2 : 1, events, FALSE, listening ? 50 : INFINITE);

            Wanted wanted;
            int held = 0;
            unsigned presses = 0;
            {
                const std::lock_guard lock(m_mutex);
                if (m_stop) break;
                wanted = m_wanted;
                held = m_held;
                presses = m_presses;
            }
            if (wanted.simulation != active.simulation) worker.forgetLayer();
            // Neue Einstellungen gelten nach dem laufenden Befehl.
            if (!listening) {
                const bool reload = wanted.ready && (!loaded || wanted.config.microphone != active.config.microphone || !samePhrases(wanted.phrases, active.phrases));
                if (loaded && (!wanted.ready || reload)) {
                    worker.engine.close();
                    loaded = false;
                    report([](VoiceStatus& s) { s.state = VoiceStatus::State::Off; });
                }
                active = wanted;
                if (reload) {
                    report([](VoiceStatus& s) { s.state = VoiceStatus::State::Starting; });
                    std::vector<std::string> phrases;
                    for (const VoicePhrase& p : active.phrases) phrases.push_back(p.text);
                    const auto problem = worker.engine.open(phrases, voiceNumbers(), active.config.microphone);
                    const bool german = worker.voice.open();
                    auto microphones = microphoneNames();
                    loaded = true;  // auch nach einem Fehler: erst bei neuen Einstellungen wieder versuchen
                    using Problem = SpeechEngine::Problem;
                    using State = VoiceStatus::State;
                    const State state = problem == Problem::None ? State::Ready : problem == Problem::NoLanguage ? State::NoLanguage
                                        : problem == Problem::NoMicrophone ? State::NoMicrophone : State::Failed;
                    logLine("Spracherkennung: %s, %zu Saetze, %zu Mikrofone%s", state == State::Ready ? "bereit" : state == State::NoLanguage ? "kein Deutsch" : "Fehler",
                            phrases.size(), microphones.size(), german ? "" : ", keine deutsche Stimme");
                    report([&](VoiceStatus& s) { s.state = state, s.voice = german, s.microphones = std::move(microphones); });
                }
            }

            const ULONGLONG now = GetTickCount64();
            if (!listening && loaded && worker.engine.event() && (held || presses != pressesSeen)) {
                worker.voice.hush();
                worker.engine.poll();  // Reste vom letzten Mal
                listening = worker.engine.listen(true);
                opened = answered = noise = false;
                pressedAt = now;
                releasedAt = 0;
                report([&](VoiceStatus& s) { s.listening = listening; });
                if (!listening) {
                    worker.notice(VoiceNotice::Failed, "Mikrofon nicht verfügbar");
                    report([](VoiceStatus& s) { s.answer = "Das Mikrofon lässt sich nicht öffnen"; });
                }
            } else if (held && !listening && !worker.engine.event() && presses != pressesSeen) {
                worker.notice(VoiceNotice::Failed, "Spracherkennung fehlt");
            }
            pressesSeen = presses;
            if (!listening) continue;

            for (const SpeechEvent& event : worker.engine.poll()) {
                switch (event.kind) {
                    case SpeechEvent::Kind::Opened:
                        opened = true;
                        worker.notice(VoiceNotice::Listening, "Ich höre ...");
                        break;
                    case SpeechEvent::Kind::Level: report([&](VoiceStatus& s) { s.level = event.level; }); break;
                    case SpeechEvent::Kind::Noise: noise = true; break;
                    case SpeechEvent::Kind::Heard:
                    case SpeechEvent::Kind::Unclear: {
                        noise = false;
                        auto command = findVoiceCommand(active.phrases, event.text);
                        if (command && (event.kind == SpeechEvent::Kind::Unclear || !voiceTrusted(*command, event.confidence))) command.reset();
                        logLine("Gehört: \"%s\" (%.2f)%s", event.text.c_str(), event.confidence, command ? "" : ", nicht ausgeführt");
                        if (!command) break;
                        answered = true;
                        unsaid = worker.execute(*command, active.simulation);
                        worker.notice(VoiceNotice::Done, unsaid);
                        const auto said = std::find_if(active.phrases.begin(), active.phrases.end(), [&](const VoicePhrase& p) { return p.text == event.text && !p.of.empty(); });
                        report([&](VoiceStatus& s) { s.heard = said == active.phrases.end() ? event.text : said->of, s.answer = unsaid; });
                        break;
                    }
                    case SpeechEvent::Kind::Closed:
                        if (FAILED(event.error)) {
                            logLine("Mikrofon: 0x%08lX", event.error);
                            answered = true;
                            worker.notice(VoiceNotice::Failed, "Mikrofon nicht verfügbar");
                            report([](VoiceStatus& s) { s.answer = "Das Mikrofon liefert keinen Ton"; });
                        }
                        break;
                }
            }
            if (held) {
                releasedAt = 0;
                if (opened) worker.stillListening();
            } else if (!releasedAt) {
                releasedAt = now;
            }
            // Wer mitten im Satz loslässt, wird noch zu Ende gehört.
            if (releasedAt && (noise ? now - releasedAt > kLongestTail : answered || now - releasedAt > kTail)) finish();
        }
        if (listening) worker.engine.listen(false);
        worker.engine.close();
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

}  // namespace vra
