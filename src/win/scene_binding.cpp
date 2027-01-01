#include "win/scene_binding.h"

namespace vra {
namespace {

struct SceneConstants {
    struct {
        Mat34 toPixel;
        int32_t rect[4];
        float inverse[2];
        int32_t slice, used;
    } scenes[2];
};
static_assert(sizeof(SceneConstants) % 16 == 0);
constexpr UINT kFirstTexture = 6;

}  // namespace

bool SceneBinding::init(ID3D11Device* device) {
    const CD3D11_BUFFER_DESC desc(sizeof(SceneConstants), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
    return SUCCEEDED(device->CreateBuffer(&desc, nullptr, &m_constants));
}

bool SceneBinding::bind(ID3D11DeviceContext* context, std::span<const DepthView> views) {
    SceneConstants scene{};
    ID3D11ShaderResourceView* textures[2] = {};
    for (size_t i = 0; i < std::min<size_t>(views.size(), 2); ++i) {
        const DepthView& view = views[i];
        scene.scenes[i] = {view.toPixel, {view.left, view.top, view.right, view.bottom}, {view.invNear, view.invScale}, view.slice, 1};
        textures[i] = view.texture.Get();
    }
    if (!upload(context, m_constants.Get(), &scene, sizeof(scene))) return false;
    context->PSSetConstantBuffers(1, 1, m_constants.GetAddressOf());
    context->PSSetShaderResources(kFirstTexture, 2, textures);
    return true;
}

void SceneBinding::unbind(ID3D11DeviceContext* context) {
    ID3D11ShaderResourceView* nothing[2] = {};
    context->PSSetShaderResources(kFirstTexture, 2, nothing);
}

}  // namespace vra
