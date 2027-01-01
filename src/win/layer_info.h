// Gemeinsame Namen und die Statusmeldung der Layer an das Programm.
#pragma once

#include <cstdint>

namespace vra {

constexpr char kLayerName[] = "XR_APILAYER_NOVENDOR_vr_assistent_hands";
constexpr wchar_t kLayerDll[] = L"VrAssistentLayer.dll";
constexpr wchar_t kLayerJson[] = L"VrAssistentLayer.json";
constexpr wchar_t kLayerStatusMapping[] = L"Local\\VrAssistentLayerStatus";
// Alle Programme, deren Name so beginnt, gelten als iRacing-Simulation (iRacingSim64DX11.exe).
constexpr wchar_t kSimPrefix[] = L"iRacingSim";
constexpr wchar_t kUiProcess[] = L"iRacingUI.exe";

enum class LayerState : int32_t {
    Loaded = 1,          // Layer wurde geladen, noch keine VR-Sitzung
    UnsupportedGraphics, // iRacing nutzt nicht Direct3D 11
    Running,             // VR-Sitzung läuft, Hände werden bei Bedarf gezeichnet
    Failed,              // Fehler, siehe layer.log
};

// Beim Ausrichten der Buttonbox: Taste und Fingerspitze im Moment des Drucks.
struct LayerTap {
    int32_t key;
    float x, y, z;  // Meter, im selben Bezugssystem wie die Lage des Pads
};
constexpr uint32_t kLayerTaps = 8;

struct LayerStatus {
    uint32_t version;  // kLayerStatusVersion
    uint32_t processId;
    volatile int32_t state;      // LayerState
    volatile int32_t leapState;  // LeapState
    volatile int32_t visibleHands;
    volatile int32_t car;        // siehe wheel.h, -1: Lenkrad unbekannt oder nicht im Auto
    volatile uint32_t tapCount;  // bisherige Drücke; Nummer n steht in taps[n % kLayerTaps]
    LayerTap taps[kLayerTaps];
    volatile uint32_t padPressed;  // vom Programm: gedrückte Tasten, die es ersetzt, ein Bit je Taste
};
constexpr uint32_t kLayerStatusVersion = 4;

}  // namespace vra
