// Windows-Umgebung: laufende iRacing-Prozesse, Installation der Layer, Autostart.
#pragma once

#include <optional>
#include <string>

#include "win/common.h"
#include "win/layer_info.h"

namespace vra {

struct IRacingProcesses {
    bool ui = false;          // Hauptmenü (iRacingUI.exe)
    DWORD simulation = 0;     // Prozess-ID der Simulation oder 0
    HWND uiWindow = nullptr;  // Hauptfenster des Menüs, auch wenn minimiert
};
IRacingProcesses findIRacing();

enum class LayerInstall { Missing, Outdated, Installed };
LayerInstall layerInstallState();
// Kopiert die Layer nach "Programme" und trägt sie ein bzw. entfernt sie. Braucht Adminrechte.
bool installLayer();
bool uninstallLayer();
// Startet das eigene Programm mit Adminrechten und wartet auf das Ergebnis.
bool runElevated(HWND owner, const wchar_t* argument);

// Statusmeldung der Layer, falls sie in genau diesem Prozess läuft.
std::optional<LayerStatus> readLayerStatus(DWORD processId);
// Lässt die Layer eine Anleitung zeigen (siehe Hint). Muss alle paar Sekunden wiederholt werden.
void sendHint(DWORD processId, int hint, int progress);

bool autostartEnabled();
void setAutostart(bool enabled);

}  // namespace vra
