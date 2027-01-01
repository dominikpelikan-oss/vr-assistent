// Zeigt das Nummernpad als eine feste Bildebene im Cockpit.
#pragma once

#include <memory>
#include <vector>

#include "win/pad_image.h"
#include "win/xr_api.h"

namespace vra {

class PadOverlay {
public:
    ~PadOverlay() { destroy(); }
    void destroy();

    // Hängt das Pad als Ebene an. Ein neues Bild wird nur gezeichnet, wenn sich etwas geändert hat.
    // Nach einem Fehler bleibt das Pad für diese Sitzung aus.
    void render(const XrApi& api, XrSession session, ID3D11Device* device, ID3D11DeviceContext* context, XrSpace space,
                const Pose& pose, float scale, const std::shared_ptr<const PadImage>& image, uint32_t pressedKeys,
                std::vector<XrCompositionLayerQuad>& layers);

private:
    bool draw(ID3D11Device* device, ID3D11DeviceContext* context, const PadImage& image, uint32_t pressedKeys, bool fresh);

    Swapchain m_swapchain;
    ComPtr<ID3D11Texture2D> m_normal, m_pressed;
    std::shared_ptr<const PadImage> m_image;
    uint32_t m_keys = 0;
    bool m_failed = false;
};

}  // namespace vra
