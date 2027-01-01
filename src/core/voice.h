// Sprachbefehle: welche Sätze es gibt, was sie bewirken und was das Programm antwortet.
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/pad.h"

namespace vra {

enum class VoiceAction {
    Fuel, FuelMore, FuelLess,        // value: Liter
    FuelFull, FuelOff,
    Tires,                           // value: genau diese Reifen, ein Bit je Reifen wie PitFlag
    Windshield, Repair,              // value: 1 = ja, 0 = nein
    ClearPit,
    AskPit, AskFuel,
    Press,                           // Taste in iRacing oder Chat-Makro
    Hands, Pad,                      // value: 1 = zeigen, 0 = ausblenden
};
struct VoiceCommand {
    VoiceAction action{};
    int value = 0;
    int signal = 0, command = 0;  // bei Press, siehe PadButton
    std::string name = {};        // bei Press: wie die Funktion heißt
};

struct VoicePhrase {
    std::string text;  // Wörter mit je einem Leerzeichen dazwischen; "#" steht für eine Zahl
    VoiceCommand command;
    std::string of = {};  // gesetzt: text ist nur eine andere Schreibweise dieses Satzes, nach Gehör
};
constexpr int kVoiceLargest = 200;  // größte Zahl, die erkannt wird

// Alle Sätze. Die Funktionen auf der Buttonbox gehören mit ihrem Namen dazu, außer Starter und
// Zündung: Ein Hörfehler darf nicht den Motor ausschalten.
std::vector<VoicePhrase> voicePhrases(const PadConfig& pad);
// Übliche Sprechweisen einer Zahl von 1 bis kVoiceLargest, etwa "hundertzwanzig" und "einhundertzwanzig".
std::vector<std::string> numberWords(int number);
// Alles, was für "#" gesagt werden kann. Lange Zahlen stehen auch getrennt darin ("vier und neunzig"),
// so kennt die Erkennung jedes Wort.
std::vector<std::string> voiceNumbers();
// Was wurde gesagt? Groß- und Kleinschreibung ist gleichgültig.
std::optional<VoiceCommand> findVoiceCommand(std::span<const VoicePhrase> phrases, std::string_view heard);

// Ist die Erkennung sicher genug (0 bis 1), um den Befehl auszuführen? Zahlen klingen einander ähnlicher.
bool voiceTrusted(const VoiceCommand& command, float confidence);

// Nachrichten an iRacing. Leer, wenn der Befehl dort nichts bewirkt.
std::vector<SimMessage> voiceMessages(const VoiceCommand& command, const DashState& dash);
// Hat iRacing den Befehl übernommen?
bool voiceDone(const VoiceCommand& command, const DashState& before, const DashState& after);
// Kurze Antwort zum Zeigen und Vorlesen, nach dem wirklichen Stand im Auto.
std::string voiceAnswer(const VoiceCommand& command, const DashState& before, const DashState& after);
// Was der Befehl bedeutet, auch ohne dass iRacing läuft.
std::string voiceMeaning(const VoiceCommand& command);

}  // namespace vra
