// Macht aus Sensordaten fertige OpenXR-Bildebenen (je Hand und Auge ein XrCompositionLayerQuad).
#pragma once

#include <optional>
#include <vector>

#include "core/resolution.h"
#include "core/calibration.h"
#include "core/driver_hand.h"
#include "core/hand_mesh.h"
#include "core/holo_window.h"
#include "core/light.h"
#include "win/gpu_timer.h"
#include "win/hand_shadow.h"
#include "win/hand_renderer.h"
#include "win/leap_source.h"
#include "win/xr_api.h"

namespace vra {

// Was die Layer über das Lenkrad im Spiel weiß.
struct WheelInput {
    int car = -1;  // Nummer in WheelConfig::cars; -1: unbekannt oder nicht im Auto, Hände erscheinen wie gemessen
    bool driving = false;  // im Auto, egal in welchem
    float steering = 0;
    int gear = 0;
    XrSpace space = XR_NULL_HANDLE;  // Bezugsraum, in dem das Spiel sein Bild abgibt
    SceneLight light;  // im Bezugssystem des Spiels
    const GameDepth* depth = nullptr;  // Tiefenbild des Spiels, falls nutzbar
    Vec3 shake;                        // Erschütterung im Bezugssystem des Spiels, Meter
    int suitColor = -1;                // Farben des Rennanzugs, 0xRRGGBB
    SuitColors suit = kNoSuit;
    std::optional<ShadowPanel> panel;  // Buttonbox im Raum space(), die auch Schatten bekommt
    bool shadows = true;               // Platz für zwei weitere Ebenen
    std::optional<KeyPress> press;     // Taste der Buttonbox, die eine ungesehene Hand drücken soll, in space()
};

class HandOverlay {
public:
    ~HandOverlay() { destroy(); }

    // viewType: die von der Sitzung benutzte View-Konfiguration. Bei Quad Views sind die
    // ersten beiden Ansichten ebenfalls linkes und rechtes Auge.
    bool init(const XrApi& api, XrInstance instance, XrSession session, XrViewConfigurationType viewType,
              ID3D11Device* device, const HandMesh& mesh);
    void destroy();

    // Hängt die Ebenen für dieses Bild an. Bei einem Fehler wird nichts angehängt und die
    // Hände bleiben für diese Sitzung aus (failed()).
    void render(ID3D11DeviceContext* context, XrTime displayTime, LeapSource& leap, const Config& config,
                std::vector<XrCompositionLayerQuad>& layers, const WheelInput& input = {});

    // Lage des Spiel-Bezugsraums in space(). Zentriert das Spiel die Sicht neu, verschiebt es ihn,
    // und das Cockpit wandert mit. Liegt er dagegen weit weg (Ursprung am Boden), zählt die Sitzposition.
    Pose gamePose(XrTime displayTime, XrSpace gameSpace);
    // Dasselbe ohne diese Ausnahme, zum Umrechnen von Ansichten.
    std::optional<Pose> spacePose(XrTime displayTime, XrSpace space) const;
    XrSpace space() const { return m_local; }
    // Spitze des Zeigefingers, der am ehesten gerade nahe expected etwas drückt.
    std::optional<Vec3> pointingFinger(Vec3 expected) const;
    // So werden Hände und Buttonbox im Spiel verschoben, damit echtes und virtuelles Lenkrad
    // übereinanderliegen (siehe handCorrection).
    const Pose& correction() const { return m_correction; }
    // Für die Selbstkalibrierung: die Messung dieses Bildes, falls eine fällig ist, ohne Zeit und Lenkwinkel.
    const std::optional<SteerSample>& sample() const { return m_sample; }
    // Das Spiel hat in diesem Bild neu zentriert: neue Lage = Wert * alte Lage.
    const std::optional<Pose>& recentered() const { return m_recentered; }
    const Pose& head() const { return m_head; }  // im Spiel, zuletzt bekannt

    bool failed() const { return m_failed; }
    int resolution() const { return m_resolution; }  // zuletzt gezeichnet
    float gpuMs() const { return m_gpuMs; }          // letzte Messung, 0: noch keine
    int visibleHands() const { return m_visibleHands; }  // nur die, die der Sensor gerade sieht

private:
    struct Slot {
        DriverHand hand;
        bool seen = false;     // im letzten Bild gemessen
        float alpha = 0;       // weiches Ein- und Ausblenden
        HoloWindow window;
        Swapchain images[2];   // je Auge
    };

    struct LocatedWheel {
        WheelView view;
        Pose column;  // ohne Lenkeinschlag
    };
    std::optional<LocatedWheel> locateWheel(XrTime displayTime, const Config& config, const WheelInput& input);
    // Zeichnet ein Fenster je Auge und hängt es als Ebene an.
    bool submit(ID3D11DeviceContext* context, std::span<const Hand> hands, const HoloWindow& window, Swapchain (&images)[2],
                const Vec3 (&eyes)[2], const HandStyle& style, float alpha, const WheelView* wheel, const WheelInput& input, const SceneLight& light,
                std::vector<XrCompositionLayerQuad>& layers);
    // Welche Hand die Taste drückt (0 links, 1 rechts), -1: keine, weil der Sensor die drückende sieht.
    int pressingSide(const KeyPress& press, const WheelHold& hold, const Pose& toGame) const;
    bool locate(XrTime displayTime, float predictionMs, Vec3 (&eyes)[2], Pose& headAtSample);
    void watchHead(const Pose& head, float dt);
    void takeSample(const HandFrame& frame, const Pose& head, float dt);

    const XrApi* m_api = nullptr;
    XrInstance m_instance = XR_NULL_HANDLE;
    XrSession m_session = XR_NULL_HANDLE;
    XrViewConfigurationType m_viewType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XrSpace m_local = XR_NULL_HANDLE, m_view = XR_NULL_HANDLE;
    bool submitShadows(ID3D11DeviceContext* context, std::span<const Hand> hands, const Vec3 (&eyes)[2], const HandStyle& style,
                       const ShadowLight& light, const WheelInput& input, std::vector<XrCompositionLayerQuad>& layers);
    HandRenderer m_renderer;
    ShadowMap m_shadowMap;
    HandShadow m_shadow;
    HoloWindow m_shadowWindow;
    Swapchain m_shadowImages[2];
    Slot m_slots[2];  // links, rechts
    ShiftWatch m_shifts;
    int m_pressKey = -1, m_pressSide = -1;
    GpuTimer m_timer;
    ResolutionGovernor m_governor;
    int m_frames = 0, m_timedFrame = 0, m_resolution = 0;
    float m_gpuMs = 0, m_frameTime = 1 / 90.0f;
    ID3D11Device* m_device = nullptr;
    bool m_sensorReady = false;  // Der Sensor lief in dieser Sitzung schon.
    Swapchain m_outline[2];  // Umriss des Lenkrads beim Ausrichten
    std::string m_loggedCar;
    bool m_loggedSpace = false;
    XrTime m_lastTime = 0;
    Pose m_correction, m_head;
    bool m_headKnown = false, m_corrected = false;
    std::optional<Pose> m_recentered;
    std::optional<SteerSample> m_sample;
    GripWatch m_grips[2];
    float m_sinceSample = 0;
    bool m_failed = false;
    int m_visibleHands = 0;
};

}  // namespace vra
