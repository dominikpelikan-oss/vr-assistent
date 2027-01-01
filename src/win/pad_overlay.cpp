#include "win/pad_overlay.h"

namespace vra {

void PadOverlay::destroy() {
    m_swapchain.destroy();
    m_normal.Reset();
    m_pressed.Reset();
    m_image.reset();
}

bool PadOverlay::draw(ID3D11Device* device, ID3D11DeviceContext* context, const PadImage& image, uint32_t pressedKeys, bool fresh) {
    if (fresh) {
        const bool swapped = m_swapchain.format() == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        const CD3D11_TEXTURE2D_DESC desc(m_swapchain.format(), image.width, image.height, 1, 1, D3D11_BIND_SHADER_RESOURCE,
                                         D3D11_USAGE_IMMUTABLE);
        const auto create = [&](std::vector<uint32_t> pixels, ComPtr<ID3D11Texture2D>& texture) {
            if (swapped) {
                for (uint32_t& p : pixels) p = (p & 0xFF00FF00u) | (p & 0xFF) << 16 | (p >> 16 & 0xFF);
            }
            const D3D11_SUBRESOURCE_DATA data{pixels.data(), image.width * 4, 0};
            return SUCCEEDED(device->CreateTexture2D(&desc, &data, texture.ReleaseAndGetAddressOf()));
        };
        if (!create(image.normal, m_normal) || (!image.pressed.empty() && !create(image.pressed, m_pressed))) return false;
    }
    ID3D11Texture2D* target = m_swapchain.acquire();
    if (!target) return false;
    context->CopySubresourceRegion(target, 0, 0, 0, 0, m_normal.Get(), 0, nullptr);
    for (int key = 0; key < kPadKeys; ++key) {
        if (!(pressedKeys >> key & 1)) continue;
        const RECT r = padKeyRect(key);
        const D3D11_BOX box{static_cast<UINT>(r.left), static_cast<UINT>(r.top), 0, static_cast<UINT>(r.right), static_cast<UINT>(r.bottom), 1};
        context->CopySubresourceRegion(target, 0, box.left, box.top, 0, m_pressed.Get(), 0, &box);
    }
    context->Flush();
    return m_swapchain.release();
}

void PadOverlay::render(const XrApi& api, XrSession session, ID3D11Device* device, ID3D11DeviceContext* context, XrSpace space,
                        const Pose& pose, float width, float height, const std::shared_ptr<const PadImage>& image, uint32_t pressedKeys,
                        std::vector<XrCompositionLayerQuad>& layers) {
    if (m_failed || !image) return;
    const bool created = !m_swapchain.valid(), fresh = created || image != m_image;
    if (fresh || pressedKeys != m_keys) {
        if ((created && !m_swapchain.create(api, session, image->width, image->height)) ||
            !draw(device, context, *image, pressedKeys, fresh)) {
            logLine("Tafel im Cockpit: Darstellung abgebrochen, bleibt für diese Sitzung aus");
            m_failed = true;
            return;
        }
        m_image = image;
        m_keys = pressedKeys;
    }
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    quad.space = space;
    quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    quad.subImage = m_swapchain.subImage();
    quad.pose = toXr(pose);
    quad.size = {width, height};
    layers.push_back(quad);
}

}  // namespace vra
