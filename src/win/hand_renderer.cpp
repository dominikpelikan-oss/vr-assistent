#include "win/hand_renderer.h"

#include <cstddef>
#include <cstring>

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
};
static_assert(sizeof(Constants) % 16 == 0);

const char kShader[] = R"(
cbuffer Constants : register(b0) {
    row_major float3x4 bones[21];
    row_major float4x4 viewProjection;
    float3 accent;
    float opacity;
    float3 eye;
    float brightness;
};
struct VsIn {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
    uint4 bone : BLENDINDICES;
    float4 weight : BLENDWEIGHT;
};
struct VsOut {
    float4 clip : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 color : TEXCOORD2;
};
VsOut vsMain(VsIn v) {
    float3x4 skin = bones[v.bone.x] * v.weight.x + bones[v.bone.y] * v.weight.y +
                    bones[v.bone.z] * v.weight.z + bones[v.bone.w] * v.weight.w;
    VsOut o;
    o.world = mul(skin, float4(v.position, 1));
    o.normal = mul((float3x3)skin, v.normal);
    o.clip = mul(viewProjection, float4(o.world, 1));
    o.color = v.color;
    return o;
}
float4 psMain(VsOut i) : SV_Target {
    float3 n = normalize(i.normal);
    float3 v = normalize(eye - i.world);
    float3 l = normalize(float3(-0.35, 0.85, 0.40));
    float3 h = normalize(l + v);
    float3 cloth = float3(0.105, 0.11, 0.13) * i.color.g;
    float soft = max(fwidth(i.color.r), 0.01) * 0.75;
    float3 base = lerp(cloth, accent, smoothstep(0.5 - soft, 0.5 + soft, i.color.r));
    float ambient = lerp(0.35, 0.85, n.y * 0.5 + 0.5);
    float diffuse = saturate(dot(n, l)) * 0.95;
    float rim = pow(1 - saturate(dot(n, v)), 3) * 0.06;
    float gloss = pow(saturate(dot(n, h)), 28) * i.color.b * 0.22;
    float3 lit = (base * (ambient + diffuse) + rim + gloss) * brightness;
    float a = saturate(i.color.a) * opacity;
    return float4(saturate(lit) * a, a);
}
)";

float toLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

}  // namespace

bool HandRenderer::init(ID3D11Device* device, const HandMesh& mesh) {
    m_device = device;
    const auto vs = compileShader(kShader, "vsMain", "vs_5_0");
    const auto ps = compileShader(kShader, "psMain", "ps_5_0");
    if (!vs || !ps) return false;

    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(HandVertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(HandVertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(HandVertex, color), D3D11_INPUT_PER_VERTEX_DATA, 0},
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
    D3D11_BLEND_DESC blend{};  // Deckkraft gilt für die ganze Hand, daher kein Mischen untereinander
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

    m_indexCount = static_cast<UINT>(mesh.indices.size());
    HRESULT hr = S_OK;
    const auto ok = [&hr](HRESULT r) { return SUCCEEDED(hr = r); };
    if (!ok(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs)) ||
        !ok(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_ps)) ||
        !ok(device->CreateInputLayout(layout, ARRAYSIZE(layout), vs->GetBufferPointer(), vs->GetBufferSize(), &m_layout)) ||
        !ok(device->CreateBuffer(&vb, &vbData, &m_vertices)) || !ok(device->CreateBuffer(&ib, &ibData, &m_indices)) ||
        !ok(device->CreateBuffer(&cb, nullptr, &m_constants)) ||
        !ok(device->CreateRasterizerState(&raster, &m_rasterRight)) ||
        !ok(device->CreateRasterizerState(&mirrored, &m_rasterLeft)) ||
        !ok(device->CreateDepthStencilState(&depth, &m_depthState)) || !ok(device->CreateBlendState(&blend, &m_blend))) {
        logLine("Handdarstellung: Direct3D-Objekte: 0x%08lX", hr);
        return false;
    }
    return true;
}

bool HandRenderer::ensureTargets(DXGI_FORMAT format, uint32_t size) {
    if (m_colorView && m_format == format && m_size == size) return true;
    m_colorView.Reset();
    m_depthView.Reset();
    m_color.Reset();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = size;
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
        logLine("Handdarstellung: Bildspeicher %u: 0x%08lX", size, hr);
        m_colorView.Reset();
        return false;
    }
    m_format = format;
    m_size = size;
    return true;
}

bool HandRenderer::render(ID3D11DeviceContext* context, std::span<const Hand> hands, const HoloWindow& window, Vec3 eye,
                          const HandConfig& style, float alpha, ID3D11Texture2D* target, DXGI_FORMAT format,
                          uint32_t size) {
    if (!ensureTargets(format, size)) return false;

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

        const UINT stride = sizeof(HandVertex), offset = 0;
        const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(size), static_cast<float>(size), 0, 1};
        context->IASetInputLayout(m_layout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->IASetVertexBuffers(0, 1, m_vertices.GetAddressOf(), &stride, &offset);
        context->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
        context->VSSetShader(m_vs.Get(), nullptr, 0);
        context->VSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->PSSetShader(m_ps.Get(), nullptr, 0);
        context->PSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
        context->RSSetViewports(1, &viewport);
        context->OMSetDepthStencilState(m_depthState.Get(), 0);
        context->OMSetBlendState(m_blend.Get(), nullptr, 0xFFFFFFFF);
        context->OMSetRenderTargets(1, m_colorView.GetAddressOf(), m_depthView.Get());
        for (const Hand& hand : hands) {
            computeSkin(hand, constants.bones);
            D3D11_MAPPED_SUBRESOURCE mapped;
            if (FAILED(context->Map(m_constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(m_constants.Get(), 0);
            context->RSSetState(hand.left ? m_rasterLeft.Get() : m_rasterRight.Get());
            context->DrawIndexed(m_indexCount, 0, 0);
        }
        ID3D11RenderTargetView* none = nullptr;
        context->OMSetRenderTargets(1, &none, nullptr);
    }
    context->ResolveSubresource(target, 0, m_color.Get(), 0, format);
    return true;
}

}  // namespace vra
