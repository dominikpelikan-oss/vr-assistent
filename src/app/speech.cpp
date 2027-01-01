#include "app/speech.h"

#include <mmreg.h>

#include <cstdio>

namespace vra {
namespace {

// Neuere Stimmen und Erkennungen führt Windows in eigenen Listen.
constexpr const wchar_t* kNewerVoices = L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices";
constexpr const wchar_t* kNewerRecognizers = L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Recognizers";

std::vector<ComPtr<ISpObjectToken>> tokens(const wchar_t* category, const wchar_t* wanted) {
    std::vector<ComPtr<ISpObjectToken>> out;
    ComPtr<ISpObjectTokenCategory> group;
    ComPtr<IEnumSpObjectTokens> list;
    if (FAILED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&group))) || FAILED(group->SetId(category, FALSE)) ||
        FAILED(group->EnumTokens(wanted, nullptr, &list)) || !list) {
        return out;
    }
    ComPtr<ISpObjectToken> token;
    while (list->Next(1, token.ReleaseAndGetAddressOf(), nullptr) == S_OK) out.push_back(token);
    return out;
}

ComPtr<ISpObjectToken> forLanguage(const wchar_t* category, LANGID language, size_t number = 0) {
    // Deutsch gibt es auch für Österreich und die Schweiz.
    for (const int country : {static_cast<int>(language), language == kGerman ? 0xC07 : 0, language == kGerman ? 0x807 : 0}) {
        wchar_t wanted[32];
        std::swprintf(wanted, std::size(wanted), L"Language=%X", country);
        if (country == 0) continue;
        if (auto found = tokens(category, wanted); found.size() > number) return found[number];
    }
    return nullptr;
}

std::string nameOf(ISpObjectToken* token) {
    wchar_t* name = nullptr;
    if (FAILED(token->GetStringValue(nullptr, &name)) || !name) return {};
    std::string out = narrow(name);
    CoTaskMemFree(name);
    return out;
}

std::vector<std::wstring> split(const std::string& text) {
    std::vector<std::wstring> out(1);
    for (const wchar_t c : widen(text)) {
        if (c == L' ') {
            out.emplace_back();
        } else {
            out.back() += c;
        }
    }
    return out;
}

}  // namespace

std::wstring widen(const std::string& text) {
    std::wstring out(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0)), 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), static_cast<int>(out.size()));
    return out;
}

std::string narrow(const wchar_t* text) {
    const int length = static_cast<int>(wcslen(text));
    std::string out(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr)), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, length, out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

std::vector<std::string> microphoneNames() {
    std::vector<std::string> out;
    for (const auto& token : tokens(SPCAT_AUDIOIN, nullptr)) {
        if (std::string name = nameOf(token.Get()); !name.empty()) out.push_back(std::move(name));
    }
    return out;
}

void SpeechEngine::close() {
    if (m_recognizer) m_recognizer->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
    m_event = nullptr;
    m_grammar.Reset();
    m_context.Reset();
    m_recognizer.Reset();
}

SpeechEngine::Problem SpeechEngine::open(const std::vector<std::string>& phrases, const std::vector<std::string>& numbers, const std::string& microphone,
                                         LANGID language, const wchar_t* file, bool newer) {
    close();
    const ComPtr<ISpObjectToken> engine = forLanguage(newer ? kNewerRecognizers : SPCAT_RECOGNIZERS, language);
    if (!engine) return Problem::NoLanguage;
    const auto failed = [this](const char* where) {
        logLine("Spracherkennung: %s: 0x%08lX", where, m_error);
        close();
        return Problem::Failed;
    };
    m_error = CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&m_recognizer));
    if (FAILED(m_error)) return failed("Start");
    m_error = m_recognizer->SetRecognizer(engine.Get());
    if (FAILED(m_error)) return failed("Sprache");
    // Windows verwirft sonst alles unter 20 %. Was sicher genug ist, entscheidet voiceTrusted().
    if (m_recognizer->SetPropertyNum(L"CFGConfidenceRejectionThreshold", 5) != S_OK) logLine("Spracherkennung: Grenze nicht einstellbar");

    if (file) {
        if (!feed(file)) return failed("Tondatei");
    } else {
        ComPtr<ISpObjectToken> chosen;
        for (const auto& token : tokens(SPCAT_AUDIOIN, nullptr)) {
            if (!chosen && !microphone.empty() && nameOf(token.Get()).starts_with(microphone)) chosen = token;
        }
        if (!chosen) {
            ComPtr<ISpObjectTokenCategory> inputs;
            wchar_t* id = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&inputs))) &&
                SUCCEEDED(inputs->SetId(SPCAT_AUDIOIN, FALSE)) && SUCCEEDED(inputs->GetDefaultTokenId(&id)) && id) {
                CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&chosen));
                if (chosen && FAILED(chosen->SetId(nullptr, id, FALSE))) chosen.Reset();
            }
            CoTaskMemFree(id);
        }
        if (!chosen || FAILED(m_error = m_recognizer->SetInput(chosen.Get(), TRUE))) {
            close();
            return Problem::NoMicrophone;
        }
    }
    m_error = m_recognizer->CreateRecoContext(&m_context);
    if (SUCCEEDED(m_error)) m_error = m_context->SetNotifyWin32Event();
    if (FAILED(m_error)) return failed("Meldungen");
    constexpr ULONGLONG kAlways = 1ull << SPEI_RESERVED1 | 1ull << SPEI_RESERVED2;  // so verlangt es SAPI
    constexpr ULONGLONG kInterest = kAlways | 1ull << SPEI_RECOGNITION | 1ull << SPEI_FALSE_RECOGNITION | 1ull << SPEI_START_SR_STREAM |
                                    1ull << SPEI_END_SR_STREAM | 1ull << SPEI_SOUND_START | 1ull << SPEI_SR_AUDIO_LEVEL;
    m_error = m_context->SetInterest(kInterest, kInterest);
    if (SUCCEEDED(m_error)) m_error = m_recognizer->SetRecoState(SPRST_INACTIVE);
    if (SUCCEEDED(m_error)) m_error = load(phrases, numbers, language);
    if (FAILED(m_error)) return failed("Sätze");
    m_event = m_context->GetNotifyEventHandle();
    return Problem::None;
}

HRESULT SpeechEngine::load(const std::vector<std::string>& phrases, const std::vector<std::string>& numbers, LANGID language) {
    HRESULT hr = m_context->CreateGrammar(1, &m_grammar);
    if (SUCCEEDED(hr)) hr = m_grammar->ResetGrammar(language);
    SPSTATEHANDLE start{}, number{};
    if (SUCCEEDED(hr)) hr = m_grammar->GetRule(L"Befehl", 0, SPRAF_TopLevel | SPRAF_Active | SPRAF_Dynamic, TRUE, &start);
    if (SUCCEEDED(hr)) hr = m_grammar->GetRule(L"Zahl", 0, SPRAF_Dynamic, TRUE, &number);
    for (size_t i = 0; i < numbers.size() && SUCCEEDED(hr); ++i) {
        hr = m_grammar->AddWordTransition(number, nullptr, widen(numbers[i]).c_str(), L" ", SPWT_LEXICAL, 1, nullptr);
    }
    for (size_t i = 0; i < phrases.size() && SUCCEEDED(hr); ++i) {
        const std::vector<std::wstring> words = split(phrases[i]);
        SPSTATEHANDLE from = start;
        for (size_t w = 0; w < words.size() && SUCCEEDED(hr); ++w) {
            SPSTATEHANDLE to = nullptr;  // nullptr: Ende des Satzes
            if (w + 1 < words.size()) hr = m_grammar->CreateNewState(start, &to);
            if (FAILED(hr)) break;
            hr = words[w] == L"#" ? m_grammar->AddRuleTransition(from, to, number, 1, nullptr)
                                  : m_grammar->AddWordTransition(from, to, words[w].c_str(), L" ", SPWT_LEXICAL, 1, nullptr);
            from = to;
        }
    }
    if (SUCCEEDED(hr)) hr = m_grammar->Commit(0);
    if (SUCCEEDED(hr)) hr = m_grammar->SetRuleState(nullptr, nullptr, SPRS_ACTIVE);
    return hr;
}

bool SpeechEngine::feed(const wchar_t* file) {
    ComPtr<ISpStream> stream;
    m_error = CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&stream));
    if (SUCCEEDED(m_error)) m_error = stream->BindToFile(file, SPFM_OPEN_READONLY, nullptr, nullptr, 0);
    if (SUCCEEDED(m_error)) m_error = m_recognizer->SetInput(stream.Get(), TRUE);
    return SUCCEEDED(m_error);
}

bool SpeechEngine::listen(bool on) {
    if (!m_recognizer) return false;
    m_error = m_recognizer->SetRecoState(on ? SPRST_ACTIVE : SPRST_INACTIVE);
    if (FAILED(m_error)) logLine("Spracherkennung: %s: 0x%08lX", on ? "Zuhören" : "Aufhören", m_error);
    return SUCCEEDED(m_error);
}

std::vector<SpeechEvent> SpeechEngine::poll() {
    std::vector<SpeechEvent> out;
    SPEVENT event{};
    ULONG count = 0;
    while (m_context && m_context->GetEvents(1, &event, &count) == S_OK && count == 1) {
        ComPtr<IUnknown> object;
        if (event.elParamType == SPET_LPARAM_IS_OBJECT) object.Attach(reinterpret_cast<IUnknown*>(event.lParam));
        switch (event.eEventId) {
            case SPEI_START_SR_STREAM: out.push_back({SpeechEvent::Kind::Opened}); break;
            case SPEI_SOUND_START: out.push_back({SpeechEvent::Kind::Noise}); break;
            case SPEI_SR_AUDIO_LEVEL: out.push_back({SpeechEvent::Kind::Level, {}, 0, static_cast<int>(event.wParam)}); break;
            case SPEI_END_SR_STREAM: out.push_back({SpeechEvent::Kind::Closed, {}, 0, 0, static_cast<HRESULT>(event.lParam)}); break;
            case SPEI_FALSE_RECOGNITION:
            case SPEI_RECOGNITION: {
                SpeechEvent heard{event.eEventId == SPEI_RECOGNITION ? SpeechEvent::Kind::Heard : SpeechEvent::Kind::Unclear};
                ComPtr<ISpRecoResult> result;
                wchar_t* text = nullptr;
                SPPHRASE* phrase = nullptr;
                if (!object || FAILED(object.As(&result)) || FAILED(result->GetText(static_cast<ULONG>(SP_GETWHOLEPHRASE), static_cast<ULONG>(SP_GETWHOLEPHRASE), FALSE, &text, nullptr)) || !text) {
                    if (heard.kind == SpeechEvent::Kind::Unclear) out.push_back(std::move(heard));
                    break;
                }
                heard.text = narrow(text);
                if (SUCCEEDED(result->GetPhrase(&phrase)) && phrase) heard.confidence = phrase->Rule.SREngineConfidence;
                CoTaskMemFree(phrase);
                CoTaskMemFree(text);
                out.push_back(std::move(heard));
                break;
            }
            default: break;
        }
    }
    return out;
}

bool SpeechVoice::open(LANGID language, int other) {
    const ComPtr<ISpObjectToken> token = other ? forLanguage(kNewerVoices, language, static_cast<size_t>(other - 1)) : forLanguage(SPCAT_VOICES, language);
    if (!token || FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&m_voice))) || FAILED(m_voice->SetVoice(token.Get()))) {
        m_voice.Reset();
    }
    return m_voice != nullptr;
}

void SpeechVoice::say(const std::string& text, int volume) {
    if (!m_voice) return;
    m_voice->SetVolume(static_cast<USHORT>(volume));
    m_voice->Speak(widen(text).c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK | SPF_IS_NOT_XML, nullptr);
}

void SpeechVoice::hush() {
    if (m_voice) m_voice->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
}

HRESULT SpeechVoice::saveTo(const std::string& text, const wchar_t* file) {
    if (!m_voice) return E_UNEXPECTED;
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
    ComPtr<ISpStream> stream;
    HRESULT hr = CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&stream));
    if (SUCCEEDED(hr)) hr = stream->BindToFile(file, SPFM_CREATE_ALWAYS, &SPDFID_WaveFormatEx, &format, 0);
    if (SUCCEEDED(hr)) hr = m_voice->SetOutput(stream.Get(), TRUE);
    if (SUCCEEDED(hr)) hr = m_voice->Speak(widen(text).c_str(), SPF_IS_NOT_XML, nullptr);
    if (SUCCEEDED(hr)) hr = stream->Close();
    return hr;
}

}  // namespace vra
