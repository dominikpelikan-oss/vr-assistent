#include "win/hand_renderer.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "win/glove_shader.h"
#include "win/shadow_shader.h"
#include "win/wheel_shader.h"

namespace vra {
namespace {

constexpr UINT kSamples = 4;

struct Constants {
    Mat34 bones[kBones];
    Mat44 viewProjection;
    float accent[3];
    float opacity;
    float eye[3];
    float brightness;
    float toSun[4], sun[4], sky[4], ground[4];  // siehe SceneLight
    float suitBase[4], suitStripe[4], suitEdge[4];
    SleeveRange sleeve;
    float unused[2];
};
static_assert(sizeof(Constants) % 16 == 0);

struct WheelConstants {
    Mat34 world;
    Mat44 viewProjection;
    float color[3];
    float opacity;
    float eye[3];
    float scale;
};
static_assert(sizeof(WheelConstants) % 16 == 0);

// Aufbau von res/glove_textures.bin, siehe tools/make_textures.py
constexpr UINT kTextureSize = 512, kTextureMips = 10;

std::string shaderSource() {
    char sizes[240];
    std::snprintf(sizes, sizeof(sizes),
                  "#define STRAP_START %.2f\n#define STRAP_END %.2f\n#define CUFF_END %.2f\n"
                  "#define SUIT_STRIPE -0.95\n#define BONES %d\n#define SAMPLES %u\n#define SHADOW_SIZE %u\n",
                  kStrapStart, kStrapEnd, kCuffEnd, kBones, kSamples, ShadowMap::kSize);
    return std::string(sizes) + kSceneShader + kShadowLookup + kGloveShaderForm + kGloveShaderLight;
}

struct Shaders {
    ComPtr<ID3DBlob> vs, ps, shadow;
};
const Shaders& wheelShaders() {
    static const Shaders shaders{compileShader(kWheelShader, "vsMain", "vs_5_0"), compileShader(kWheelShader, "psMain", "ps_5_0"), nullptr};
    return shaders;
}
const Shaders& gloveShaders() {
    static const Shaders shaders = [] {
        const std::string source = shaderSource();
        return Shaders{compileShader(source.c_str(), "vsMain", "vs_5_0"), compileShader(source.c_str(), "psMain", "ps_5_0"),
                       compileShader(source.c_str(), "psShadow", "ps_5_0")};
    }();
    return shaders;
}

// Texturdaten aus der eigenen EXE oder DLL.
std::span<const uint8_t> gloveTextures() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&gloveTextures), &module);
    const HRSRC info = FindResourceW(module, L"GLOVE_TEXTURES", RT_RCDATA);
    const HGLOBAL data = info ? LoadResource(module, info) : nullptr;
    if (!data) return {};
    return {static_cast<const uint8_t*>(LockResource(data)), SizeofResource(module, info)};
}

float toLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

}  // namespace

void HandRenderer::prepare() {
    gloveShaders();
    HandShadow::prepare();
    wheelShaders();
}

bool HandRenderer::init(ID3D11Device* device, const HandMesh& mesh) {
    m_device = device;
    const auto& [vs, ps, shadow] = gloveShaders();
    if (!vs || !ps || !shadow) return false;

    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(HandVertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(HandVertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"GLOVE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(HandVertex, pad), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, offsetof(HandVertex, bones), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDWEIGHT", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(HandVertex, weights), D3D11_INPUT_PER_VERTEX_DATA, 0},
    };

    D3D11_BUFFER_DESC vb{};
    vb.ByteWidth = static_cast<UINT>(mesh.vertices.size() * sizeof(HandVertex));
    vb.Usage = D3D11_USAGE_IMMUTABLE;
    vb.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vbData{mesh.vertices.data()};
    D3D11_BUFFER_DESC ib = vb;
    ib.ByteWidth = static_cast<UINT>(mesh.indices.size() * sizeof(uint32_t));
    ib.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA ibData{mesh.indices.data()};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(Constants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_BACK;
    raster.FrontCounterClockwise = TRUE;
    raster.DepthClipEnable = TRUE;
    raster.MultisampleEnable = TRUE;
    D3D11_RASTERIZER_DESC mirrored = raster;  // linke Hand ist gespiegelt
    mirrored.FrontCounterClockwise = FALSE;

    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D11_COMPARISON_LESS;
    // Der auslaufende Ärmel belegt nur einen Teil der Abtastpunkte und verdeckt so nichts dahinter.
    // Die Deckkraft (Mischfaktor) gilt für die ganze Hand, daher kein Mischen untereinander.
    D3D11_BLEND_DESC blend{};
    blend.AlphaToCoverageEnable = TRUE;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_BLEND_FACTOR;
    blend.RenderTarget[0].DestBlend = blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    D3D11_BLEND_DESC over = blend;  // vor einem sichtbaren Lenkrad
    over.RenderTarget[0].DestBlend = over.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;

    m_indexCount = static_cast<UINT>(mesh.indices.size());
    HRESULT hr = S_OK;
    const auto ok = [&hr](HRESULT r) { return SUCCEEDED(hr = r); };
    if (!ok(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs)) ||
        !ok(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_ps)) ||
        !ok(device->CreatePixelShader(shadow->GetBufferPointer(), shadow->GetBufferSize(), nullptr, &m_shadowPs)) ||
        !ok(device->CreateInputLayout(layout, ARRAYSIZE(layout), vs->GetBufferPointer(), vs->GetBufferSize(), &m_layout)) ||
        !ok(device->CreateBuffer(&vb, &vbData, &m_vertices)) || !ok(device->CreateBuffer(&ib, &ibData, &m_indices)) ||
        !ok(device->CreateBuffer(&cb, nullptr, &m_constants)) ||
        !ok(device->CreateRasterizerState(&raster, &m_rasterRight)) ||
        !ok(device->CreateRasterizerState(&mirrored, &m_rasterLeft)) ||
        !ok(device->CreateDepthStencilState(&depth, &m_depthState)) || !ok(device->CreateBlendState(&blend, &m_blend)) ||
        !ok(device->CreateBlendState(&over, &m_blendOver))) {
        logLine("Handdarstellung: Direct3D-Objekte: 0x%08lX", hr);
        return false;
    }
    return m_scene.init(device) && m_noShadow.init(device) && createTextures() && createWheelShaders();
}

bool HandRenderer::createWheelShaders() {
    const auto& [vs, ps, unused] = wheelShaders();
    if (!vs || !ps) return false;
    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(WheelVertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(WheelVertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    const CD3D11_BUFFER_DESC constants(sizeof(WheelConstants), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
    HRESULT hr = m_device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_wheelVs);
    if (SUCCEEDED(hr)) hr = m_device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_wheelPs);
    if (SUCCEEDED(hr)) hr = m_device->CreateInputLayout(layout, ARRAYSIZE(layout), vs->GetBufferPointer(), vs->GetBufferSize(), &m_wheelLayout);
    if (SUCCEEDED(hr)) hr = m_device->CreateBuffer(&constants, nullptr, &m_wheelConstants);
    if (FAILED(hr)) logLine("Handdarstellung: Lenkrad: 0x%08lX", hr);
    return SUCCEEDED(hr);
}

const HandRenderer::Wheel* HandRenderer::wheelFor(const std::shared_ptr<const WheelShape>& shape) {
    if (!shape) return nullptr;
    for (const Wheel& wheel : m_wheels) {
        if (wheel.shape == shape) return &wheel;
    }
    const WheelMesh mesh = buildWheelMesh(*shape);
    if (mesh.indices.empty()) return nullptr;
    Wheel wheel{shape, nullptr, nullptr, static_cast<UINT>(mesh.indices.size())};
    const CD3D11_BUFFER_DESC vb(static_cast<UINT>(mesh.vertices.size() * sizeof(WheelVertex)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE);
    const CD3D11_BUFFER_DESC ib(static_cast<UINT>(mesh.indices.size() * sizeof(uint32_t)), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE);
    const D3D11_SUBRESOURCE_DATA vbData{mesh.vertices.data()}, ibData{mesh.indices.data()};
    HRESULT hr = m_device->CreateBuffer(&vb, &vbData, &wheel.vertices);
    if (SUCCEEDED(hr)) hr = m_device->CreateBuffer(&ib, &ibData, &wheel.indices);
    if (FAILED(hr)) {
        logLine("Handdarstellung: Lenkrad: 0x%08lX", hr);
        return nullptr;
    }
    if (m_wheels.size() >= 4) m_wheels.erase(m_wheels.begin());
    m_wheels.push_back(std::move(wheel));
    return &m_wheels.back();
}

bool HandRenderer::drawWheel(ID3D11DeviceContext* context, const WheelView& view, const Mat44& viewProjection, Vec3 eye) {
    const Wheel* found = wheelFor(view.shape);
    if (!found) return false;
    const Wheel& wheel = *found;
    WheelConstants constants{};
    const Quat& q = view.pose.q;
    constants.world = fromColumns(rotate(q, {1, 0, 0}), rotate(q, {0, 1, 0}), rotate(q, {0, 0, 1}), view.pose.p);
    constants.viewProjection = viewProjection;
    std::copy(std::begin(view.color), std::end(view.color), constants.color);
    constants.opacity = view.opacity;
    constants.eye[0] = eye.x;
    constants.eye[1] = eye.y;
    constants.eye[2] = eye.z;
    constants.scale = view.scale;
    if (!upload(context, m_wheelConstants.Get(), &constants, sizeof(constants))) return false;

    const UINT stride = sizeof(WheelVertex), offset = 0;
    context->IASetInputLayout(m_wheelLayout.Get());
    context->IASetVertexBuffers(0, 1, wheel.vertices.GetAddressOf(), &stride, &offset);
    context->IASetIndexBuffer(wheel.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
    context->VSSetShader(m_wheelVs.Get(), nullptr, 0);
    context->VSSetConstantBuffers(0, 1, m_wheelConstants.GetAddressOf());
    context->PSSetShader(m_wheelPs.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, m_wheelConstants.GetAddressOf());
    // Zum Verdecken genügt die Tiefe, Farbe bekommt das Bild dann keine.
    if (view.opacity > 0) {
        context->OMSetRenderTargets(1, m_colorView.GetAddressOf(), m_depthView.Get());
    } else {
        context->OMSetRenderTargets(0, nullptr, m_depthView.Get());
    }
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->RSSetState(m_rasterRight.Get());
    context->DrawIndexed(wheel.indexCount, 0, 0);
    return true;
}

bool HandRenderer::createTextures() {
    std::span<const uint8_t> data = gloveTextures();
    for (ComPtr<ID3D11ShaderResourceView>& view : m_textures) {
        std::vector<D3D11_SUBRESOURCE_DATA> levels;
        for (UINT size = kTextureSize; size > 0; size /= 2) {
            const UINT blocks = std::max(size / 4, 1u);
            const size_t bytes = size_t{blocks} * blocks * 16;
            if (data.size() < bytes) {
                logLine("Handdarstellung: Texturen fehlen");
                return false;
            }
            levels.push_back({data.data(), blocks * 16, 0});
            data = data.subspan(bytes);
        }
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_BC5_UNORM, kTextureSize, kTextureSize, 1, kTextureMips,
                                         D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
        ComPtr<ID3D11Texture2D> texture;
        HRESULT hr = m_device->CreateTexture2D(&desc, levels.data(), &texture);
        if (SUCCEEDED(hr)) hr = m_device->CreateShaderResourceView(texture.Get(), nullptr, &view);
        if (FAILED(hr)) {
            logLine("Handdarstellung: Texturen: 0x%08lX", hr);
            return false;
        }
    }
    CD3D11_SAMPLER_DESC sampler(D3D11_DEFAULT);
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    const HRESULT hr = m_device->CreateSamplerState(&sampler, &m_sampler);
    if (FAILED(hr)) logLine("Handdarstellung: Texturfilter: 0x%08lX", hr);
    return SUCCEEDED(hr);
}

bool HandRenderer::ensureTargets(DXGI_FORMAT format, uint32_t width, uint32_t height) {
    if (m_colorView && m_format == format && m_width == width && m_height == height) return true;
    m_colorView.Reset();
    m_depthView.Reset();
    m_color.Reset();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = kSamples;  // 4x ist ab Feature-Level 10.1 garantiert
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_TEXTURE2D_DESC depthDesc = desc;
    depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depth;
    HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &m_color);
    if (SUCCEEDED(hr)) hr = m_device->CreateRenderTargetView(m_color.Get(), nullptr, &m_colorView);
    if (SUCCEEDED(hr)) hr = m_device->CreateTexture2D(&depthDesc, nullptr, &depth);
    if (SUCCEEDED(hr)) hr = m_device->CreateDepthStencilView(depth.Get(), nullptr, &m_depthView);
    if (FAILED(hr)) {
        logLine("Handdarstellung: Bildspeicher %u x %u: 0x%08lX", width, height, hr);
        m_colorView.Reset();
        return false;
    }
    m_format = format;
    m_width = width;
    m_height = height;
    return true;
}

void HandRenderer::bindMesh(ID3D11DeviceContext* context) {
    const UINT stride = sizeof(HandVertex), offset = 0;
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetInputLayout(m_layout.Get());
    context->IASetVertexBuffers(0, 1, m_vertices.GetAddressOf(), &stride, &offset);
    context->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
    context->VSSetShader(m_vs.Get(), nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->VSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
    context->PSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
}

bool HandRenderer::drawFromSun(ID3D11DeviceContext* context, std::span<const Hand> hands, std::span<const float> alphas, const Mat44& projection,
                               const HandStyle& style) {
    bindMesh(context);
    context->PSSetShader(m_shadowPs.Get(), nullptr, 0);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(m_depthState.Get(), 0);
    Constants constants{};
    constants.viewProjection = projection;
    constants.sleeve = sleeveRange(style.forearms);
    for (size_t i = 0; i < hands.size(); ++i) {
        computeSkin(hands[i], constants.bones);
        constants.opacity = alphas[i];
        if (!upload(context, m_constants.Get(), &constants, sizeof(constants))) return false;
        context->RSSetState(hands[i].left ? m_rasterLeft.Get() : m_rasterRight.Get());
        context->DrawIndexed(m_indexCount, 0, 0);
    }
    return true;
}

bool HandRenderer::render(ID3D11DeviceContext* context, std::span<const Hand> hands, const HoloWindow& window, Vec3 eye,
                          const HandStyle& style, float alpha, ID3D11Texture2D* target, DXGI_FORMAT format, uint32_t width,
                          uint32_t height, const WheelView* wheel, const SceneLight& light, std::span<const DepthView> depth,
                          const ShadowMap* shadow) {
    if (!ensureTargets(format, width, height)) return false;

    const float clear[4] = {};
    context->ClearRenderTargetView(m_colorView.Get(), clear);
    context->ClearDepthStencilView(m_depthView.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);

    Constants constants;
    if (window.projection(eye, constants.viewProjection)) {
        for (int i = 0; i < 3; ++i) constants.accent[i] = toLinear(style.color[i]);
        constants.opacity = style.opacity * alpha;
        constants.eye[0] = eye.x;
        constants.eye[1] = eye.y;
        constants.eye[2] = eye.z;
        constants.brightness = style.brightness;
        const auto fill = [](float (&to)[4], Vec3 v) { to[0] = v.x, to[1] = v.y, to[2] = v.z, to[3] = 0; };
        fill(constants.toSun, light.toSun);
        fill(constants.sun, light.sun);
        fill(constants.sky, light.sky);
        fill(constants.ground, light.ground);
        // Ohne Angaben zum Anzug: dunkler Stoff mit Streifen in der Farbe der Handschuhe
        const auto cloth = [](int rgb) {
            const auto part = [rgb](int shift) { return 0.02f + 0.62f * toLinear(static_cast<float>(rgb >> shift & 255) / 255); };
            return Vec3{part(16), part(8), part(0)};
        };
        const bool suit = style.suitColor && style.suit != kNoSuit;
        const Vec3 accent{constants.accent[0], constants.accent[1], constants.accent[2]};
        fill(constants.suitBase, suit ? cloth(style.suit[0]) : Vec3{0.060f, 0.062f, 0.070f});
        fill(constants.suitStripe, suit ? cloth(style.suit[1]) : accent * 0.55f + Vec3{0.01f, 0.01f, 0.01f});
        fill(constants.suitEdge, suit ? cloth(style.suit[2]) : Vec3{0.34f, 0.33f, 0.31f});
        constants.sleeve = sleeveRange(style.forearms);

        const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->RSSetViewports(1, &viewport);
        context->OMSetDepthStencilState(m_depthState.Get(), 0);
        if (wheel && !drawWheel(context, *wheel, constants.viewProjection, eye)) return false;
        context->OMSetRenderTargets(1, m_colorView.GetAddressOf(), m_depthView.Get());

        const float cover = constants.opacity, factor[4] = {cover, cover, cover, cover};
        context->OMSetBlendState(wheel && wheel->opacity > 0 ? m_blendOver.Get() : m_blend.Get(), factor, 0xFFFFFFFF);

        bindMesh(context);
        context->PSSetShader(m_ps.Get(), nullptr, 0);
        ID3D11ShaderResourceView* textures[kTextures] = {};
        for (UINT i = 0; i < kTextures; ++i) textures[i] = m_textures[i].Get();
        context->PSSetShaderResources(0, kTextures, textures);
        if (!m_scene.bind(context, depth)) return false;
        (shadow ? shadow : &m_noShadow)->bind(context);
        context->PSSetSamplers(0, 1, m_sampler.GetAddressOf());
        for (const Hand& hand : hands) {
            computeSkin(hand, constants.bones);
            if (!upload(context, m_constants.Get(), &constants, sizeof(constants))) return false;
            context->RSSetState(hand.left ? m_rasterLeft.Get() : m_rasterRight.Get());
            context->DrawIndexed(m_indexCount, 0, 0);
        }
        ID3D11RenderTargetView* none = nullptr;
        SceneBinding::unbind(context);
        ShadowMap::unbind(context);
        context->OMSetRenderTargets(1, &none, nullptr);
    }
    context->ResolveSubresource(target, 0, m_color.Get(), 0, format);
    return true;
}

}  // namespace vra
