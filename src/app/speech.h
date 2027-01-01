// Spracherkennung und Vorlesen mit der in Windows eingebauten Technik (SAPI 5). Alles bleibt auf dem Rechner.
//
// Erkannt werden nur die Sätze, die das Programm kennt. Jede Klasse gehört einem einzigen Thread, auf
// dem COM schon läuft.
#pragma once

#include <string>
#include <vector>

#include "win/common.h"

#include <sapi.h>

namespace vra {

constexpr LANGID kGerman = 0x407;

std::wstring widen(const std::string& text);  // UTF-8
std::string narrow(const wchar_t* text);

// Namen der Mikrofone, so wie Windows sie hier meldet (höchstens 31 Zeichen).
std::vector<std::string> microphoneNames();

struct SpeechEvent {
    enum class Kind { Opened, Level, Noise, Heard, Unclear, Closed } kind;
    std::string text;       // Heard und Unclear
    float confidence = 0;   // dazu, 0 bis 1
    int level = 0;          // Level: 0 bis 100
    HRESULT error = S_OK;   // Closed
};

class SpeechEngine {
public:
    enum class Problem { None, NoLanguage, NoMicrophone, Failed };
    // phrases: wie VoicePhrase::text. numbers: Wörter, die für # stehen können. microphone: leer = Standard.
    // Für Tests: file ist eine Tondatei statt des Mikrofons, newer nimmt die zweite Erkennung von Windows.
    Problem open(const std::vector<std::string>& phrases, const std::vector<std::string>& numbers, const std::string& microphone,
                 LANGID language = kGerman, const wchar_t* file = nullptr, bool newer = false);
    bool feed(const wchar_t* file);  // nächste Tondatei (für Tests)
    void close();
    bool listen(bool on);  // öffnet und schließt auch das Mikrofon
    HANDLE event() const { return m_event; }  // wird gesetzt, wenn poll() etwas liefert
    std::vector<SpeechEvent> poll();
    HRESULT error() const { return m_error; }

private:
    HRESULT load(const std::vector<std::string>& phrases, const std::vector<std::string>& numbers, LANGID language);

    ComPtr<ISpRecognizer> m_recognizer;
    ComPtr<ISpRecoContext> m_context;
    ComPtr<ISpRecoGrammar> m_grammar;
    HANDLE m_event = nullptr;  // gehört m_context
    HRESULT m_error = S_OK;
};

class SpeechVoice {
public:
    // false: Windows hat keine Stimme in dieser Sprache. other: für Tests, 1, 2, ... wählt eine der neueren.
    bool open(LANGID language = kGerman, int other = 0);
    void say(const std::string& text, int volume);  // kehrt sofort zurück
    void hush();
    HRESULT saveTo(const std::string& text, const wchar_t* file);  // für Tests, danach spricht sie nicht mehr laut

private:
    ComPtr<ISpVoice> m_voice;
};

}  // namespace vra
