// Externes Nummernpad, das im Spiel als Buttonbox erscheint: Tastenfeld und Lage im Raum.
//
// Bezugssystem des Pads: Ursprung in der Mitte der Tastenfläche, x = rechts, y = zur Num-Reihe,
// z = aus den Tasten heraus zum Betrachter.
#pragma once

#include <array>
#include <span>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/math.h"
#include "core/telemetry.h"

namespace vra {

struct PadKey {
    const char* name;  // Beschriftung auf der echten Taste
    float x, y;        // Mitte in mm
    float width, height;
};
// Reihenfolge wie PadConfig::buttons.
std::span<const PadKey, kPadKeys> padKeys();
constexpr int kPadComma = 10, kPadEnter = 11, kPadPlus = 12, kPadMinus = 13, kPadTimes = 14, kPadDivide = 15, kPadNumLock = 16;

constexpr float kPadPitch = 19.05f;  // genormter Tastenabstand in mm
constexpr float kPadMargin = 7;      // Rand des Gehäuses
constexpr float kPadWidth = 4 * kPadPitch + 2 * kPadMargin, kPadHeight = 5 * kPadPitch + 2 * kPadMargin;

Pose padPose(const PadPlacement& placement);
PadPlacement padPlacement(const Pose& pose, const PadPlacement& like);  // Gegenstück, Größe wie bei like
// Mitte einer Taste im Raum. Die Spitze eines Fingers, der sie drückt, liegt kFingerDepth darüber.
constexpr float kFingerDepth = 0.009f;  // von der gemessenen Fingerspitze bis zur Außenseite des Handschuhs
Vec3 padKeyPoint(const PadPlacement& placement, int key);

// Eine Taste wurde gedrückt, während die gemessene Fingerspitze an dieser Stelle war.
struct PadTap {
    int key = 0;
    Vec3 tip;
};
// Legt das Pad so, dass die Tasten unter den Fingerspitzen liegen. Ein Druck verschiebt es nur,
// mehrere verteilte Tasten richten es auch aus.
PadPlacement fitPad(const PadPlacement& current, std::span<const PadTap> taps);

// ---------------------------------------------------------------------------------------------
// Funktionen auf den Tasten
//
// Jede Funktion hat ein Signal: die Taste, die iRacing dafür bekommt. Anfangs ist das die eigene
// Taste. Liegt eine Funktion woanders, tauscht das Programm im Rennen die Tasten (app/pad_keys.h).

// Befehle über die offizielle Schnittstelle von iRacing. Die Zahlen stehen in der config.ini.
enum PadCommand : int {
    kPadNoCommand = 0,
    kPadFuel, kPadFuelMore, kPadFuelLess,                 // Tanken an/aus, 5 Liter mehr, weniger
    kPadTires, kPadTiresLeft, kPadTiresRight,             // Reifenwechsel an/aus
    kPadWindshield, kPadFastRepair, kPadClearPit,         // Scheibe, Schnellreparatur, alles abwählen
    kPadTalk,                                             // solange gedrückt, hört das Programm zu
    kPadChat = 20,                                        // kPadChat + 1 bis 15: Chat-Makro
    kPadCommandMax = kPadChat + 15,
};
// Nachricht an iRacing (irsdk_BroadcastMsg): Art, Unterbefehl, Wert.
struct SimMessage {
    int type, mode, value;
};
// Was ein Befehl beim gegenwärtigen Boxenauftrag bedeutet.
std::vector<SimMessage> padMessages(int command, const PitState& pit);

// Werte aus dem Auto, die auf einer Taste stehen können. Die Zahlen stehen in der config.ini.
enum PadValue : int {
    kPadNoValue = 0,
    kPadTraction, kPadTraction2, kPadAbs, kPadBrakeBias, kPadEngineMap, kPadRollFront, kPadRollRear, kPadLimiter,
    kPadFuelLevel, kPadPitFuel, kPadPitTires, kPadPitTiresLeft, kPadPitTiresRight, kPadPitWindshield, kPadPitRepair,
    kPadValues
};
const char* padValueName(int value);  // zur Auswahl im Programm
// Der Wert als Text, kurz genug für eine Taste. Leer: keiner, oder das Auto meldet ihn nicht.
std::string padValueText(int value, const DashState& dash);
// Wert, der zu einer Funktion mit diesem Namen gehört; kPadNoValue: keiner.
int padValueOf(const std::string& label);
using PadTexts = std::array<std::string, kPadKeys>;
PadTexts padTexts(const PadConfig& pad, const DashState& dash);

// Fertige Funktionen zur Auswahl.
struct PadFunction {
    const char* group;
    const char* label;    // kurz genug für eine Taste
    const char* details;  // Name in iRacing oder Erklärung
    int color, signal, command;
    int value = kPadNoValue;
};
std::span<const PadFunction> padCatalog();

// Trägt der Platz eine Funktion?
bool padUsed(const PadConfig& pad, int slot);
// Muss das Programm diese Taste im Rennen ersetzen?
bool padReplaced(const PadConfig& pad, int key);
// Hat die Funktion ein eigenes Signal, das in iRacing einmal festgelegt werden muss?
bool padNeedsBinding(const PadButton& button);

// Stellt sicher, dass keine zwei Funktionen dasselbe Signal haben und jede eines bekommt.
void normalizePad(PadConfig& pad);
void swapPad(PadConfig& pad, int a, int b);
// Legt eine Funktion auf einen Platz. Was dort war, kommt in die Ablage; ist sie voll: false.
// Gibt es die Funktion schon, wird sie dorthin getauscht.
bool placePad(PadConfig& pad, int slot, const PadFunction& function);
void clearPad(PadConfig& pad, int slot);

// Windows-Tastencode der echten Taste (bei eingeschalteter Num-Lampe).
int padOwnSignal(int key);

}  // namespace vra
