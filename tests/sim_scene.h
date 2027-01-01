// Einfaches Cockpit mit Farbe und Tiefe für die iRacing-Attrappe: Lenkrad, Armaturenbrett, Türen.
#pragma once

#include <cstddef>

#include "depth_scene.h"
#include "test_hands.h"
#include "win/xr_api.h"

namespace vra::test {

class SimScene {
public:
    static constexpr float kNear = 0.05f;  // umgekehrte Tiefe ohne Ende: 1 ganz nah, 0 unendlich weit

    bool init(ID3D11Device* device, const WheelShape& shape, uint32_t size, DXGI_FORMAT color) {
        static constexpr char kShader[] = R"(
cbuffer C : register(b0) { row_major float3x4 world; row_major float4x4 toClip; float4 tint; };
struct V { float4 at : SV_Position; float3 n : NORMAL; };
V vsMain(float3 p : POSITION, float3 n : NORMAL) {
    V o;
    o.at = mul(toClip, float4(mul(world, float4(p, 1)), 1));
    o.n = mul((float3x3)world, n);
    return o;
}
float4 psMain(V v) : SV_Target { return float4(tint.rgb * (0.5 + 0.5 * saturate(dot(normalize(v.n), normalize(float3(0.2, 0.8, 0.6))))), 1); }
)";
        const auto vs = compileShader(kShader, "vsMain", "vs_5_0"), ps = compileShader(kShader, "psMain", "ps_5_0");
        if (!vs || !ps) return false;
        const D3D11_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(WheelVertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(WheelVertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0}};
        CD3D11_RASTERIZER_DESC raster(D3D11_DEFAULT);
        raster.CullMode = D3D11_CULL_NONE;
        CD3D11_DEPTH_STENCIL_DESC depth(D3D11_DEFAULT);
        depth.DepthFunc = D3D11_COMPARISON_GREATER;
        const CD3D11_BUFFER_DESC constants(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
        WheelMesh cockpit;
        const auto box = [&cockpit](const Pose& at, float x, float y) {
            const auto base = static_cast<uint32_t>(cockpit.vertices.size());
            for (const Vec3 corner : {Vec3{-x, -y, 0}, Vec3{x, -y, 0}, Vec3{x, y, 0}, Vec3{-x, y, 0}}) {
                cockpit.vertices.push_back({transform(at, corner), rotate(at.q, {0, 0, 1})});
            }
            for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) cockpit.indices.push_back(base + i);
        };
        box({axisAngle({1, 0, 0}, -0.4f), {0, -0.28f, -0.80f}}, 0.7f, 0.10f);        // Armaturenbrett
        box({{}, {0, -0.60f, -1.1f}}, 1.2f, 0.35f);                                 // Spritzwand
        box({axisAngle({0, 1, 0}, radians(90)), {-0.65f, -0.4f, -0.6f}}, 1, 0.35f);  // Türen
        box({axisAngle({0, 1, 0}, radians(-90)), {0.75f, -0.4f, -0.6f}}, 1, 0.35f);
        box({axisAngle({1, 0, 0}, radians(-90)), {0, -0.55f, -0.40f}}, 0.28f, 0.35f);  // Beine und Sitz
        m_size = size;
        m_color = color;
        m_device = device;
        return SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs)) &&
               SUCCEEDED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_ps)) &&
               SUCCEEDED(device->CreateInputLayout(layout, 2, vs->GetBufferPointer(), vs->GetBufferSize(), &m_layout)) &&
               SUCCEEDED(device->CreateRasterizerState(&raster, &m_raster)) && SUCCEEDED(device->CreateDepthStencilState(&depth, &m_depth)) &&
               SUCCEEDED(device->CreateBuffer(&constants, nullptr, &m_constants)) && load(m_wheel, buildWheelMesh(shape)) && load(m_cockpit, cockpit);
    }

    void draw(ID3D11DeviceContext* context, ID3D11Texture2D* color, ID3D11Texture2D* depth, UINT slice, const XrPosef& pose, const XrFovf& fov, const Pose& wheel) {
        const CD3D11_RENDER_TARGET_VIEW_DESC colorDesc(D3D11_RTV_DIMENSION_TEXTURE2D, m_color);
        const CD3D11_DEPTH_STENCIL_VIEW_DESC depthDesc(D3D11_DSV_DIMENSION_TEXTURE2DARRAY, DXGI_FORMAT_D32_FLOAT, 0, slice, 1);
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11DepthStencilView> view;
        m_device->CreateRenderTargetView(color, &colorDesc, &target);
        m_device->CreateDepthStencilView(depth, &depthDesc, &view);
        if (!target || !view) return;
        context->ClearDepthStencilView(view.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(m_size), static_cast<float>(m_size), 0, 1};
        context->RSSetViewports(1, &viewport);
        context->RSSetState(m_raster.Get());
        context->OMSetRenderTargets(1, target.GetAddressOf(), view.Get());
        context->OMSetDepthStencilState(m_depth.Get(), 0);
        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->IASetInputLayout(m_layout.Get());
        context->VSSetShader(m_vs.Get(), nullptr, 0);
        context->PSSetShader(m_ps.Get(), nullptr, 0);
        context->VSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, m_constants.GetAddressOf());

        const Pose toEye = inverse(fromXr(pose));
        const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight), u = std::tan(fov.angleUp), d = std::tan(fov.angleDown);
        const Vec3 x = rotate(conjugate(toEye.q), {1, 0, 0}), y = rotate(conjugate(toEye.q), {0, 1, 0}), z = rotate(conjugate(toEye.q), {0, 0, 1});
        Constants c{};
        const auto row = [&c](int i, Vec3 v, float w) { c.toClip.m[i][0] = v.x, c.toClip.m[i][1] = v.y, c.toClip.m[i][2] = v.z, c.toClip.m[i][3] = w; };
        row(0, x * (2 / (r - l)) + z * ((r + l) / (r - l)), toEye.p.x * 2 / (r - l) + toEye.p.z * (r + l) / (r - l));
        row(1, y * (2 / (u - d)) + z * ((u + d) / (u - d)), toEye.p.y * 2 / (u - d) + toEye.p.z * (u + d) / (u - d));
        row(2, {}, kNear);
        row(3, -z, -toEye.p.z);
        const auto show = [&](const Mesh& mesh, const Pose& at, float tone) {
            c.world = fromColumns(rotate(at.q, {1, 0, 0}), rotate(at.q, {0, 1, 0}), rotate(at.q, {0, 0, 1}), at.p);
            c.tint[0] = tone, c.tint[1] = tone * 1.1f, c.tint[2] = tone;
            context->UpdateSubresource(m_constants.Get(), 0, nullptr, &c, 0, 0);
            const UINT stride = sizeof(WheelVertex), offset = 0;
            context->IASetVertexBuffers(0, 1, mesh.vertices.GetAddressOf(), &stride, &offset);
            context->IASetIndexBuffer(mesh.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
            context->DrawIndexed(mesh.count, 0, 0);
        };
        show(m_cockpit, {}, 0.10f);
        show(m_wheel, wheel, 0.03f);
        context->OMSetRenderTargets(0, nullptr, nullptr);
    }

private:
    struct Constants {
        Mat34 world;
        Mat44 toClip;
        float tint[4];
    };
    struct Mesh {
        ComPtr<ID3D11Buffer> vertices, indices;
        UINT count = 0;
    };
    bool load(Mesh& out, const WheelMesh& mesh) {
        const CD3D11_BUFFER_DESC vb(static_cast<UINT>(mesh.vertices.size() * sizeof(WheelVertex)), D3D11_BIND_VERTEX_BUFFER);
        const CD3D11_BUFFER_DESC ib(static_cast<UINT>(mesh.indices.size() * sizeof(uint32_t)), D3D11_BIND_INDEX_BUFFER);
        const D3D11_SUBRESOURCE_DATA vbData{mesh.vertices.data()}, ibData{mesh.indices.data()};
        out.count = static_cast<UINT>(mesh.indices.size());
        return SUCCEEDED(m_device->CreateBuffer(&vb, &vbData, &out.vertices)) && SUCCEEDED(m_device->CreateBuffer(&ib, &ibData, &out.indices));
    }

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader> m_ps;
    ComPtr<ID3D11InputLayout> m_layout;
    ComPtr<ID3D11RasterizerState> m_raster;
    ComPtr<ID3D11DepthStencilState> m_depth;
    ComPtr<ID3D11Buffer> m_constants;
    Mesh m_wheel, m_cockpit;
    uint32_t m_size = 0;
    DXGI_FORMAT m_color = DXGI_FORMAT_UNKNOWN;
};

}  // namespace vra::test
