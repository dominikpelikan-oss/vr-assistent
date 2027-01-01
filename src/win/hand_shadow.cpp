#include "win/hand_shadow.h"

#include <string>

#include "win/hand_renderer.h"
#include "win/shadow_shader.h"

namespace vra {
namespace {

struct ShadowConstants {
    float x[4], y[4], height[4];
    float texel, depth, spread, reach;
    float strength, unused[3];
};
static_assert(sizeof(ShadowConstants) % 16 == 0);

struct ReceiverConstants {
    Vec3 center;
    float halfWidth;
    Vec3 axisX;
    float halfHeight;
    Vec3 axisY;
    float softNormal;
    Vec3 eye;
    float panelOn;
    Vec3 panelCenter;
    float unused0;
    Vec3 panelX;
    float unused1;
    Vec3 panelY;
    float unused2;
};
static_assert(sizeof(ReceiverConstants) == 7 * 16);

struct Shaders {
    ComPtr<ID3DBlob> vs, ps;
};
const Shaders& shadowShaders() {
    static const Shaders shaders = [] {
        const std::string source = "#define SHADOW_SIZE " + std::to_string(ShadowMap::kSize) + "\n" + kSceneShader + kShadowLookup + kShadowShader;
        return Shaders{compileShader(source.c_str(), "vsMain", "vs_5_0"), compileShader(source.c_str(), "psMain", "ps_5_0")};
    }();
    return shaders;
}

}  // namespace

bool ShadowMap::init(ID3D11Device* device) {
    CD3D11_TEXTURE2D_DESC color(DXGI_FORMAT_R16G16_FLOAT, kSize, kSize, 1, 0, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    color.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    const CD3D11_TEXTURE2D_DESC depth(DXGI_FORMAT_D32_FLOAT, kSize, kSize, 1, 1, D3D11_BIND_DEPTH_STENCIL);
    ComPtr<ID3D11Texture2D> depthTexture;
    HRESULT hr = device->CreateTexture2D(&color, nullptr, &m_color);
    if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(m_color.Get(), nullptr, &m_target);
    if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(m_color.Get(), nullptr, &m_view);
    if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&depth, nullptr, &depthTexture);
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilView(depthTexture.Get(), nullptr, &m_depth);
    CD3D11_SAMPLER_DESC sampler(D3D11_DEFAULT);
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;  // außerhalb ist nichts
    for (float& c : sampler.BorderColor) c = 0;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sampler, &m_sampler);
    const CD3D11_BUFFER_DESC constants(sizeof(ShadowConstants), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&constants, nullptr, &m_constants);
    const CD3D11_BUFFER_DESC fixed(sizeof(ShadowConstants), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_IMMUTABLE);
    const ShadowConstants none{};
    const D3D11_SUBRESOURCE_DATA data{&none};
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&fixed, &data, &m_none);
    if (FAILED(hr)) logLine("Schatten: Bild der Sonne: 0x%08lX", hr);
    return SUCCEEDED(hr);
}

bool ShadowMap::cast(ID3D11DeviceContext* context, HandRenderer& renderer, std::span<const Hand> hands, std::span<const float> alphas,
                     const ShadowLight& light, float strength, const HandStyle& style) {
    m_ready = false;
    if (hands.empty() || light.strength * strength < kFaintShadow) return true;
    const LightView view = lightView(hands, light.direction, style.forearms);
    const float empty[4] = {};
    context->ClearRenderTargetView(m_target.Get(), empty);
    context->ClearDepthStencilView(m_depth.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    const D3D11_VIEWPORT viewport{0, 0, kSize, kSize, 0, 1};
    context->RSSetViewports(1, &viewport);
    unbind(context);  // ein Bild darf nicht zugleich gelesen und beschrieben werden
    context->OMSetRenderTargets(1, m_target.GetAddressOf(), m_depth.Get());
    const bool drawn = renderer.drawFromSun(context, hands, alphas, view.projection(), style);
    ID3D11RenderTargetView* none = nullptr;
    context->OMSetRenderTargets(1, &none, nullptr);
    if (!drawn) return false;
    context->GenerateMips(m_view.Get());

    ShadowConstants c{};
    const auto fill = [](float (&to)[4], Vec3 v, float w) { to[0] = v.x, to[1] = v.y, to[2] = v.z, to[3] = w; };
    fill(c.x, view.x * (0.5f / view.half), 0.5f - dot(view.x, view.center) * 0.5f / view.half);
    fill(c.y, view.y * (-0.5f / view.half), 0.5f + dot(view.y, view.center) * 0.5f / view.half);
    fill(c.height, view.toLight, -dot(view.toLight, view.center));
    c.texel = 2 * view.half / kSize;
    c.depth = view.depth;
    c.spread = light.spread;
    c.reach = light.reach;
    c.strength = light.strength * strength;
    m_ready = upload(context, m_constants.Get(), &c, sizeof(c));
    return m_ready;
}

bool ShadowMap::bind(ID3D11DeviceContext* context) const {
    context->PSSetConstantBuffers(2, 1, m_ready ? m_constants.GetAddressOf() : m_none.GetAddressOf());
    context->PSSetShaderResources(8, 1, m_view.GetAddressOf());
    context->PSSetSamplers(1, 1, m_sampler.GetAddressOf());
    return m_ready;
}

void ShadowMap::unbind(ID3D11DeviceContext* context) {
    ID3D11ShaderResourceView* nothing = nullptr;
    context->PSSetShaderResources(8, 1, &nothing);
}

void HandShadow::prepare() { shadowShaders(); }

bool HandShadow::init(ID3D11Device* device) {
    m_device = device;
    const auto& [vs, ps] = shadowShaders();
    if (!vs || !ps || !m_scene.init(device)) return false;
    CD3D11_RASTERIZER_DESC raster(D3D11_DEFAULT);
    raster.CullMode = D3D11_CULL_NONE;
    CD3D11_DEPTH_STENCIL_DESC depth(D3D11_DEFAULT);
    depth.DepthEnable = FALSE;
    const CD3D11_BUFFER_DESC constants(sizeof(ReceiverConstants), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
    HRESULT hr = device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs);
    if (SUCCEEDED(hr)) hr = device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_ps);
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&raster, &m_raster);
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&depth, &m_noDepth);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&constants, nullptr, &m_constants);
    if (FAILED(hr)) logLine("Schatten: 0x%08lX", hr);
    return SUCCEEDED(hr);
}

bool HandShadow::render(ID3D11DeviceContext* context, const ShadowMap& map, const ShadowLight& light, const HoloWindow& window, Vec3 eye,
                        ID3D11Texture2D* target, DXGI_FORMAT format, uint32_t width, uint32_t height, std::span<const DepthView> depth,
                        const std::optional<ShadowPanel>& panel) {
    const CD3D11_RENDER_TARGET_VIEW_DESC desc(D3D11_RTV_DIMENSION_TEXTURE2D, format);
    ComPtr<ID3D11RenderTargetView> view;
    if (FAILED(m_device->CreateRenderTargetView(target, &desc, &view))) return false;
    const float clear[4] = {};
    context->ClearRenderTargetView(view.Get(), clear);
    if (!map.bind(context)) return true;

    ReceiverConstants c{};
    c.center = window.pose.p;
    c.axisX = rotate(window.pose.q, {1, 0, 0});
    c.axisY = rotate(window.pose.q, {0, 1, 0});
    c.halfWidth = window.halfWidth();
    c.halfHeight = window.halfSize;
    c.softNormal = std::min(light.spread * 1.5f, 0.6f);
    c.eye = eye;
    c.panelX = {1, 0, 0}, c.panelY = {0, 1, 0};
    if (panel && panel->width > 0 && panel->height > 0) {
        c.panelOn = 1;
        c.panelCenter = panel->pose.p;
        c.panelX = rotate(panel->pose.q, {1, 0, 0}) * (2 / panel->width);
        c.panelY = rotate(panel->pose.q, {0, 1, 0}) * (2 / panel->height);
    }
    if (!upload(context, m_constants.Get(), &c, sizeof(c)) || !m_scene.bind(context, depth)) return false;
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(m_raster.Get());
    context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
    context->OMSetDepthStencilState(m_noDepth.Get(), 0);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(m_vs.Get(), nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(m_ps.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
    context->Draw(3, 0);
    SceneBinding::unbind(context);
    ID3D11RenderTargetView* none = nullptr;
    context->OMSetRenderTargets(1, &none, nullptr);
    return true;
}

}  // namespace vra
