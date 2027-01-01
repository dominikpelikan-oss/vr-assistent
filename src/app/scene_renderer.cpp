#include "app/scene_renderer.h"

#include <cstring>

namespace vra {
namespace {

const char kShader[] = R"(
cbuffer Constants : register(b0) { float4 c[4]; };
Texture2D image : register(t0);
SamplerState linearClamp : register(s0);

struct VsOut {
    float4 clip : SV_Position;
    float2 uv : TEXCOORD0;
};
VsOut vsMain(uint id : SV_VertexID) {
    VsOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.clip = float4(o.uv.x * 2 - 1, 1 - o.uv.y * 2, 0, 1);
    return o;
}

// c[0..2]: Augenachsen x, y, z und in w die Augenposition; c[3]: tan(links, rechts, oben, unten)
float4 roomMain(VsOut i) : SV_Target {
    float2 t = float2(lerp(c[3].x, c[3].y, i.uv.x), lerp(c[3].z, c[3].w, i.uv.y));
    float3 dir = normalize(c[0].xyz * t.x + c[1].xyz * t.y - c[2].xyz);
    float3 eye = float3(c[0].w, c[1].w, c[2].w);
    float3 color = lerp(float3(0.004, 0.006, 0.011), float3(0.014, 0.022, 0.040), exp(-abs(dir.y) * 5));
    const float floorY = -1.15;
    if (dir.y < -0.001) {
        float dist = (floorY - eye.y) / dir.y;
        float2 p = eye.xz + dir.xz * dist;
        float2 w = max(fwidth(p), 1e-4);
        float2 d = abs(frac(p - 0.5) - 0.5) / w;   // Rasterlinien alle 1 m
        float grid = 1 - saturate(min(d.x, d.y));
        color += float3(0.02, 0.06, 0.12) * grid * exp(-dist * 0.22);
    }
    // Rauschen gegen sichtbare Farbstufen im dunklen Verlauf
    float noise = frac(sin(dot(i.clip.xy, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
    return float4(max(color + noise * 0.0008, 0), 1);
}

// c[0].xy: genutzter Bereich der Quelle, c[0].zw: Abstand zum Rand gegen Einfärbung durch Nachbartexel
float4 copyMain(VsOut i) : SV_Target {
    float3 srgb = image.SampleLevel(linearClamp, min(i.uv * c[0].xy, c[0].xy - c[0].zw), 0).rgb;
    float3 lin = srgb <= 0.04045 ? srgb / 12.92 : pow((srgb + 0.055) / 1.055, 2.4);
    return float4(lin, 1);
}
)";

}  // namespace

bool SceneRenderer::init(ID3D11Device* device) {
    m_device = device;
    const auto vs = compileShader(kShader, "vsMain", "vs_5_0");
    const auto room = compileShader(kShader, "roomMain", "ps_5_0");
    const auto copy = compileShader(kShader, "copyMain", "ps_5_0");
    if (!vs || !room || !copy) return false;
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = 64;
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    return SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs)) &&
           SUCCEEDED(device->CreatePixelShader(room->GetBufferPointer(), room->GetBufferSize(), nullptr, &m_room)) &&
           SUCCEEDED(device->CreatePixelShader(copy->GetBufferPointer(), copy->GetBufferSize(), nullptr, &m_copy)) &&
           SUCCEEDED(device->CreateBuffer(&cb, nullptr, &m_constants)) &&
           SUCCEEDED(device->CreateSamplerState(&sampler, &m_sampler));
}

void SceneRenderer::draw(ID3D11DeviceContext* context, ID3D11PixelShader* shader, const float (&constants)[16],
                         ID3D11ShaderResourceView* source, ID3D11Texture2D* target, DXGI_FORMAT format,
                         uint32_t width, uint32_t height) {
    const CD3D11_RENDER_TARGET_VIEW_DESC viewDesc(D3D11_RTV_DIMENSION_TEXTURE2D, format);
    ComPtr<ID3D11RenderTargetView> view;
    if (FAILED(m_device->CreateRenderTargetView(target, &viewDesc, &view))) return;
    context->UpdateSubresource(m_constants.Get(), 0, nullptr, constants, 0, 0);
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    context->ClearState();
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(m_vs.Get(), nullptr, 0);
    context->PSSetShader(shader, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
    context->PSSetSamplers(0, 1, m_sampler.GetAddressOf());
    if (source) context->PSSetShaderResources(0, 1, &source);
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
    context->Draw(3, 0);
    context->ClearState();
}

void SceneRenderer::drawRoom(ID3D11DeviceContext* context, const Pose& eye, const Fov& fov, ID3D11Texture2D* target,
                             DXGI_FORMAT format, uint32_t width, uint32_t height) {
    const Vec3 x = rotate(eye.q, {1, 0, 0}), y = rotate(eye.q, {0, 1, 0}), z = rotate(eye.q, {0, 0, 1});
    const float constants[16] = {x.x, x.y, x.z, eye.p.x, y.x, y.y, y.z, eye.p.y, z.x, z.y, z.z, eye.p.z,
                                 std::tan(fov.left), std::tan(fov.right), std::tan(fov.up), std::tan(fov.down)};
    draw(context, m_room.Get(), constants, nullptr, target, format, width, height);
}

void SceneRenderer::copyImage(ID3D11DeviceContext* context, ID3D11Texture2D* source, uint32_t srcWidth,
                              uint32_t srcHeight, ID3D11Texture2D* target, DXGI_FORMAT format, uint32_t width,
                              uint32_t height) {
    ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(m_device->CreateShaderResourceView(source, nullptr, &view))) return;
    D3D11_TEXTURE2D_DESC desc;
    source->GetDesc(&desc);
    const float constants[16] = {static_cast<float>(srcWidth) / desc.Width, static_cast<float>(srcHeight) / desc.Height,
                                 0.5f / desc.Width, 0.5f / desc.Height};
    draw(context, m_copy.Get(), constants, view.Get(), target, format, width, height);
}

}  // namespace vra
