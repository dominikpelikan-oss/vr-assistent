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

// Messung für die Selbstkalibrierung (siehe core/calibration.h), etwa 20 je Sekunde.
struct LayerSample {
    double seconds;     // QueryPerformanceCounter
    float steering;
    float head[7];      // Quaternion x, y, z, w und Ort. Bei recentered: wohin alles gewandert ist.
    uint32_t grip[2];   // links, rechts
    float point[2][3];
    int32_t recentered; // 1: keine Messung, das Spiel hat seine Mitte neu gesetzt
};
constexpr uint32_t kLayerSamples = 128;

struct LayerStatus {
    uint32_t version;  // kLayerStatusVersion
    uint32_t processId;
    volatile int32_t state;      // LayerState
    volatile int32_t leapState;  // LeapState
    volatile int32_t visibleHands;
    volatile int32_t car;        // siehe wheel.h, -1: Lenkrad unbekannt oder nicht im Auto
    volatile uint32_t tapCount;  // bisherige Drücke; Nummer n steht in taps[n % kLayerTaps]
    LayerTap taps[kLayerTaps];
    volatile int32_t driving;      // Spieler sitzt im Auto, auch in einem unbekannten
    volatile float speed;          // m/s
    volatile uint32_t sampleCount; // wie tapCount
    LayerSample samples[kLayerSamples];

    // Ab hier schreibt das Programm.
    volatile uint32_t padPressed;  // gedrückte Tasten, die es ersetzt, ein Bit je Taste
    volatile int32_t hint;         // Hint: Anleitung, die in der Brille stehen soll
    volatile int32_t hintProgress; // Prozent
    volatile uint32_t hintTick;    // GetTickCount, damit die Anleitung verschwindet, falls das Programm endet
};
constexpr uint32_t kLayerStatusVersion = 5;

}  // namespace vra
