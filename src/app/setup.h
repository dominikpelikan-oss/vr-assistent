// Prüft beim Start, ob auf diesem Rechner alles bereit ist, und behebt, was sich beheben lässt.
#pragma once

#include <optional>
#include <string>

#include "app/system.h"

namespace vra {

// Was sich nur über Windows erfahren lässt. Das Übrige weiß das Programm selbst.
struct SetupFacts {
    std::string runtime;            // Dateiname der aktiven OpenXR-Laufzeit, leer: keine
    bool runtimePimax = false;
    bool runtimeOverridden = false; // XR_RUNTIME_JSON ist gesetzt und gilt statt der Einstellung
    bool pimaxFound = false;        // Die Pimax-Laufzeit ist installiert
    bool iracingOpenXr = false;     // iRacing lief schon einmal im OpenXR-Modus
    std::optional<int> iracingDepth;  // gibt iRacing der Laufzeit ein Tiefenbild?
    bool numLock = false;
    bool ultraleapLayer = false;    // Ultraleaps eigene OpenXR-Layer ist eingeschaltet
};
SetupFacts readSetup();

// Diese beiden brauchen Adminrechte, siehe runElevated.
bool usePimaxRuntime();
bool startLeapService();

bool setIRacingDepth(bool on);  // nur, solange iRacing nicht läuft
void switchNumLock();
// Läuft das Programm mit Adminrechten, dieses hier aber nicht? Dann kommen hier keine Tasten an.
bool runsElevated(DWORD processId);

// Fasst die Protokolle in einer Datei zusammen, ohne Benutzer- und Rechnernamen.
std::filesystem::path saveReport(const std::string& status);

}  // namespace vra
