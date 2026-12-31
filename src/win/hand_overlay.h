// Macht aus Sensordaten fertige OpenXR-Bildebenen (je Hand und Auge ein XrCompositionLayerQuad).
#pragma once

#include <vector>

#include "core/hand_mesh.h"
#include "core/holo_window.h"
#include "win/hand_renderer.h"
#include "win/leap_source.h"
#include "win/xr_api.h"

namespace vra {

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
                std::vector<XrCompositionLayerQuad>& layers);

    bool failed() const { return m_failed; }
    int visibleHands() const { return m_visibleHands; }

private:
    struct Slot {
        Hand hand;             // zuletzt gesehene Hand im Raum
        float alpha = 0;       // weiches Ein- und Ausblenden
        HoloWindow window;
        Swapchain images[2];   // je Auge
    };

    bool locate(XrTime displayTime, float predictionMs, Vec3 (&eyes)[2], Pose& headAtSample);

    const XrApi* m_api = nullptr;
    XrInstance m_instance = XR_NULL_HANDLE;
    XrSession m_session = XR_NULL_HANDLE;
    XrViewConfigurationType m_viewType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XrSpace m_local = XR_NULL_HANDLE, m_view = XR_NULL_HANDLE;
    HandRenderer m_renderer;
    Slot m_slots[2];  // links, rechts
    XrTime m_lastTime = 0;
    bool m_failed = false;
    int m_visibleHands = 0;
};

}  // namespace vra
