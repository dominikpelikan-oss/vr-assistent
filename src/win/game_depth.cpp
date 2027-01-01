#include "win/game_depth.h"

#include <cstring>

namespace vra {
namespace {

constexpr char kShader[] = R"(
Texture2DArray<float> depth : register(t0);
cbuffer Constants : register(b0) {
    int4 rect;      // links, oben, Breite, Höhe
    float2 inverse; // 1 / Abstand = x + y * Tiefenwert
    int slice;
    float size;
};
float4 vsMain(uint id : SV_VertexID) : SV_Position {
    return float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1);  // im Uhrzeigersinn, sonst gilt es als Rückseite
}
float psMain(float4 at : SV_Position) : SV_Target {
    int2 texel = rect.xy + min(int2(at.xy / size * rect.zw), rect.zw - 1);
    float i = inverse.x + inverse.y * depth.Load(int4(texel, slice, 0));
    return i > 0.01 ? 1 / i : 0;
}
)";
struct Constants {
    int32_t rect[4];
    float inverse[2];
    int32_t slice;
    float size;
};

struct Shaders {
    ComPtr<ID3DBlob> vs, ps;
};
const Shaders& shaders() {
    static const Shaders result{compileShader(kShader, "vsMain", "vs_5_0"), compileShader(kShader, "psMain", "ps_5_0")};
    return result;
}

// Format, in dem sich eine Tiefentextur lesen lässt, und das untypisierte dazu.
struct Formats {
    DXGI_FORMAT typeless = DXGI_FORMAT_UNKNOWN, read = DXGI_FORMAT_UNKNOWN;
};
Formats readable(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: case DXGI_FORMAT_R32_FLOAT:
            return {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT};
        case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
            return {DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS};
        case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
            return {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS};
        case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_D16_UNORM: case DXGI_FORMAT_R16_UNORM:
            return {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM};
        default: return {};
    }
}

template <class T>
const T* chained(const void* next, XrStructureType type) {
    for (auto* p = static_cast<const XrBaseInStructure*>(next); p; p = p->next) {
        if (p->type == type) return reinterpret_cast<const T*>(p);
    }
    return nullptr;
}

// Raum -> Bildpunkt einer Ansicht.
Mat34 pixelMatrix(const Pose& eye, const XrFovf& fov, const XrRect2Di& rect) {
    const float left = std::tan(fov.angleLeft), right = std::tan(fov.angleRight), up = std::tan(fov.angleUp), down = std::tan(fov.angleDown);
    const Pose toEye = inverse(eye);
    const Vec3 x = rotate(eye.q, {1, 0, 0}), y = rotate(eye.q, {0, 1, 0}), z = rotate(eye.q, {0, 0, 1});
    const float sx = static_cast<float>(rect.extent.width) / (right - left), sy = static_cast<float>(rect.extent.height) / (up - down);
    Mat34 m;
    const auto row = [&](int i, Vec3 direction, float offset) {
        m.m[i][0] = direction.x, m.m[i][1] = direction.y, m.m[i][2] = direction.z, m.m[i][3] = offset;
    };
    // w = -Blicktiefe; x = Ausschnitt + (e.x / w - links) * sx, y = Ausschnitt + (oben - e.y / w) * sy
    const float ox = static_cast<float>(rect.offset.x) - left * sx, oy = static_cast<float>(rect.offset.y) + up * sy;
    row(0, x * sx - z * ox, toEye.p.x * sx - toEye.p.z * ox);
    row(1, -(y * sy) - z * oy, -toEye.p.y * sy - toEye.p.z * oy);
    row(2, -z, -toEye.p.z);
    return m;
}

}  // namespace

void GameDepth::prepare() { shaders(); }

void GameDepth::created(XrSwapchain handle, const XrSwapchainCreateInfo& info) {
    if (!(info.usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) return;
    const std::lock_guard lock(m_mutex);
    Chain& chain = m_chains[handle];
    chain = {};
    chain.info = info;
    chain.info.next = nullptr;
}

void GameDepth::destroyed(const XrApi& api, XrSwapchain handle) {
    releaseHeld(api, handle);
    const std::lock_guard lock(m_mutex);
    m_chains.erase(handle);
}

void GameDepth::acquired(XrSwapchain handle, uint32_t index) {
    const std::lock_guard lock(m_mutex);
    if (const auto it = m_chains.find(handle); it != m_chains.end()) it->second.current = index;
}

bool GameDepth::hold(XrSwapchain handle) {
    const std::lock_guard lock(m_mutex);
    const auto it = m_chains.find(handle);
    if (it == m_chains.end() || !it->second.used || it->second.held) return false;
    return it->second.held = true;
}

void GameDepth::releaseHeld(const XrApi& api, XrSwapchain only) {
    std::vector<XrSwapchain> handles;
    {
        const std::lock_guard lock(m_mutex);
        for (auto& [handle, chain] : m_chains) {
            if (!chain.held || (only != XR_NULL_HANDLE && handle != only)) continue;
            chain.held = false;
            handles.push_back(handle);
        }
    }
    for (const XrSwapchain handle : handles) {
        if (const XrResult result = api.ReleaseSwapchainImage(handle, nullptr); XR_FAILED(result)) logLine("Tiefenbild zurückgeben: %d", result);
    }
}

bool GameDepth::open(const XrApi& api, ID3D11Device* device, XrSwapchain handle, Chain& chain) {
    uint32_t count = 0;
    if (XR_FAILED(api.EnumerateSwapchainImages(handle, 0, &count, nullptr)) || !count) return false;
    std::vector<XrSwapchainImageD3D11KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
    if (XR_FAILED(api.EnumerateSwapchainImages(handle, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data())))) return false;
    D3D11_TEXTURE2D_DESC desc;
    images[0].texture->GetDesc(&desc);
    const Formats formats = readable(desc.Format);
    logLine("Tiefenbild des Spiels: %ux%u, %u Schichten, Format %d, %u Abtastpunkte, Verwendung 0x%X", desc.Width, desc.Height, desc.ArraySize, desc.Format,
            desc.SampleDesc.Count, desc.BindFlags);
    if (formats.read == DXGI_FORMAT_UNKNOWN || desc.SampleDesc.Count > 1) return false;
    const CD3D11_SHADER_RESOURCE_VIEW_DESC view(D3D11_SRV_DIMENSION_TEXTURE2DARRAY, formats.read, 0, 1, 0, desc.ArraySize);
    if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) {
        for (const auto& image : images) {
            ComPtr<ID3D11ShaderResourceView> created;
            if (FAILED(device->CreateShaderResourceView(image.texture, &view, &created))) break;
            chain.views.push_back(created);
        }
        if (chain.views.size() == images.size()) return true;
        chain.views.clear();
    }
    // Nicht direkt lesbar: über eine eigene Kopie.
    desc.Format = formats.typeless;
    desc.MipLevels = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.CPUAccessFlags = desc.MiscFlags = 0;
    ComPtr<ID3D11ShaderResourceView> created;
    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &chain.copy);
    if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(chain.copy.Get(), &view, &created);
    if (FAILED(hr)) {
        logLine("Tiefenbild des Spiels ist nicht lesbar: 0x%08lX", hr);
        return false;
    }
    for (const auto& image : images) chain.images.push_back(image.texture);
    chain.views.push_back(created);
    logLine("Tiefenbild des Spiels wird kopiert");
    return true;
}

ComPtr<ID3D11ShaderResourceView> GameDepth::view(const XrApi& api, ID3D11Device* device, ID3D11DeviceContext* context, XrSwapchain handle, uint32_t slice) {
    const std::lock_guard lock(m_mutex);
    const auto it = m_chains.find(handle);
    if (it == m_chains.end()) return nullptr;
    Chain& chain = it->second;
    if (chain.views.empty() && !chain.failed) chain.failed = !open(api, device, handle, chain);
    if (chain.failed) return nullptr;
    chain.used = true;
    if (!chain.copy) return chain.current < chain.views.size() ? chain.views[chain.current] : nullptr;
    if (chain.current >= chain.images.size()) return nullptr;
    const UINT mips = std::max(chain.info.mipCount, 1u);
    context->CopySubresourceRegion(chain.copy.Get(), slice, 0, 0, 0, chain.images[chain.current].Get(), slice * mips, nullptr);
    return chain.views[0];
}

void GameDepth::update(const XrApi& api, ID3D11Device* device, ID3D11DeviceContext* context, const XrFrameEndInfo& info, const Pose& space) {
    m_eyes[0].clear();
    m_eyes[1].clear();
    bool any = false, all = true;
    for (uint32_t i = 0; i < info.layerCount && !any; ++i) {
        if (!info.layers[i] || info.layers[i]->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) continue;
        const auto& layer = *reinterpret_cast<const XrCompositionLayerProjection*>(info.layers[i]);
        for (uint32_t v = 0; v < layer.viewCount && v < 4; ++v) {
            const auto* depth = chained<XrCompositionLayerDepthInfoKHR>(layer.views[v].next, XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR);
            if (!depth) continue;
            any = true;
            DepthView out;
            out.texture = view(api, device, context, depth->subImage.swapchain, depth->subImage.imageArrayIndex);
            const float range = depth->maxDepth - depth->minDepth;
            const auto invert = [](float z) { return z > 0 && std::isfinite(z) ? 1 / z : 0.0f; };
            const float near1 = invert(depth->nearZ), far1 = invert(depth->farZ);
            const XrRect2Di& rect = depth->subImage.imageRect;
            if (!out.texture || !(std::fabs(range) > 1e-6f) || near1 == far1 || rect.extent.width < 16 || rect.extent.height < 16) {
                all = false;
                continue;
            }
            out.invScale = (far1 - near1) / range;
            out.invNear = near1 - depth->minDepth * out.invScale;
            out.slice = static_cast<int>(depth->subImage.imageArrayIndex);
            out.left = rect.offset.x, out.top = rect.offset.y, out.right = rect.offset.x + rect.extent.width, out.bottom = rect.offset.y + rect.extent.height;
            const Pose eye = space * fromXr(layer.views[v].pose);
            out.toPixel = pixelMatrix(eye, layer.views[v].fov, rect);
            if (v == 0) m_left = {eye, layer.views[v].fov};
            auto& views = m_eyes[v & 1];
            views.insert(v < 2 ? views.end() : views.begin(), std::move(out));
        }
    }
    m_state = !any ? State::None : !all || m_eyes[0].empty() || m_eyes[1].empty() ? State::Unusable : m_plausible ? State::Ready : State::Implausible;
}

std::span<const DepthView> GameDepth::eye(int eye) const {
    if (m_state != State::Ready) return {};
    return m_eyes[eye & 1];
}

bool GameDepth::capture(ID3D11Device* device, ID3D11DeviceContext* context, const Pose& toGame, float steering, float steeringSpeed) {
    if (m_captureFailed || m_eyes[0].empty()) return false;
    if (!m_ps) {
        const auto& [vs, ps] = shaders();
        HRESULT hr = vs && ps ? S_OK : E_FAIL;
        CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R32_FLOAT, kCapture, kCapture, 1, 1, D3D11_BIND_RENDER_TARGET);
        const CD3D11_BUFFER_DESC constants(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
        if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&desc, nullptr, &m_small);
        if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(m_small.Get(), nullptr, &m_smallView);
        if (SUCCEEDED(hr)) hr = device->CreateBuffer(&constants, nullptr, &m_constants);
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (Shot& shot : m_shots) {
            if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&desc, nullptr, &shot.staging);
        }
        if (SUCCEEDED(hr)) hr = device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs);
        if (SUCCEEDED(hr)) hr = device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_ps);
        if (FAILED(hr)) {
            logLine("Tiefenbild verkleinern: 0x%08lX", hr);
            m_captureFailed = true;
            return false;
        }
    }
    Shot& shot = m_shots[m_nextShot];
    if (shot.pending) return false;
    const DepthView& from = m_eyes[0].back();  // die weite Ansicht
    const Constants constants{{from.left, from.top, from.right - from.left, from.bottom - from.top}, {from.invNear, from.invScale}, from.slice, static_cast<float>(kCapture)};
    context->UpdateSubresource(m_constants.Get(), 0, nullptr, &constants, 0, 0);
    const D3D11_VIEWPORT viewport{0, 0, kCapture, kCapture, 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(nullptr);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->OMSetRenderTargets(1, m_smallView.GetAddressOf(), nullptr);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(m_vs.Get(), nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(m_ps.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
    context->PSSetShaderResources(0, 1, from.texture.GetAddressOf());
    context->Draw(3, 0);
    ID3D11ShaderResourceView* nothing = nullptr;
    ID3D11RenderTargetView* none = nullptr;
    context->PSSetShaderResources(0, 1, &nothing);
    context->OMSetRenderTargets(1, &none, nullptr);
    context->CopyResource(shot.staging.Get(), m_small.Get());

    shot.image = {};
    shot.image.size = kCapture;
    shot.image.eye = toGame * m_left.eye;
    shot.image.left = std::tan(m_left.fov.angleLeft), shot.image.right = std::tan(m_left.fov.angleRight);
    shot.image.up = std::tan(m_left.fov.angleUp), shot.image.down = std::tan(m_left.fov.angleDown);
    shot.image.steering = steering;
    shot.image.steeringSpeed = steeringSpeed;
    shot.pending = true;
    m_nextShot = (m_nextShot + 1) % static_cast<int>(std::size(m_shots));
    return true;
}

std::optional<DepthImage> GameDepth::captured(ID3D11DeviceContext* context) {
    for (int i = 0; i < static_cast<int>(std::size(m_shots)); ++i) {
        Shot& shot = m_shots[(m_nextShot + i) % static_cast<int>(std::size(m_shots))];  // ältestes zuerst
        if (!shot.pending) continue;
        D3D11_MAPPED_SUBRESOURCE mapped;
        const HRESULT hr = context->Map(shot.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return std::nullopt;
        shot.pending = false;
        if (FAILED(hr)) return std::nullopt;
        shot.image.z.resize(size_t{kCapture} * kCapture);
        for (UINT y = 0; y < kCapture; ++y) {
            std::memcpy(&shot.image.z[size_t{y} * kCapture], static_cast<const uint8_t*>(mapped.pData) + size_t{y} * mapped.RowPitch, kCapture * sizeof(float));
        }
        context->Unmap(shot.staging.Get(), 0);
        // Sitzt man im Auto, ist das Cockpit in Armreichweite. Ist es das nicht, stimmen die Angaben nicht.
        int close = 0, count = 0;
        for (size_t k = 0; k < shot.image.z.size(); k += 7) {
            ++count;
            close += shot.image.z[k] > 0.15f && shot.image.z[k] < 2.5f;
        }
        const bool plausible = close * 10 > count;
        if (plausible != m_plausible || !m_judged) logLine("Tiefenbild des Spiels ist %s (%d von %d Punkten in Reichweite)", plausible ? "brauchbar" : "unglaubwürdig", close, count);
        m_plausible = plausible;
        m_judged = true;
        return std::move(shot.image);
    }
    return std::nullopt;
}

}  // namespace vra
