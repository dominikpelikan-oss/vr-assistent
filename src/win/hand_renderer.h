// Zeichnet Hände mit Direct3D 11 so, wie sie durch ein HoloWindow zu sehen sind.
#pragma once

#include <memory>
#include <span>
#include <vector>

#include "core/hand_mesh.h"
#include "core/holo_window.h"
#include "core/light.h"
#include "core/telemetry.h"
#include "core/wheel.h"
#include "win/common.h"
#include "win/game_depth.h"
#include "win/hand_shadow.h"
#include "win/scene_binding.h"

namespace vra {

// Lenkrad im selben Bild. Es verdeckt, was von den Händen dahinter liegt.
struct WheelView {
    std::shared_ptr<const WheelShape> shape;
    Pose pose;  // samt Lenkeinschlag
    float scale = 1;
    float opacity = 0;  // 0: unsichtbar, verdeckt nur. Das Lenkrad selbst zeichnet das Spiel.
    float color[3] = {0.10f, 0.11f, 0.12f};  // linear
};

// Aussehen samt dem, was erst im Rennen feststeht.
struct HandStyle : HandConfig {
    HandStyle(const HandConfig& config) : HandConfig(config) {}
    SuitColors suit = kNoSuit;
};

class HandRenderer {
public:
    // Übersetzt die Shader vorab. Das dauert und gehört deshalb nicht in den Bildtakt eines Spiels.
    static void prepare();
    bool init(ID3D11Device* device, const HandMesh& mesh);

    // target: Textur mit einem sRGB-Format (Ausgabe mit vormultipliziertem Alpha).
    // Verändert den Zustand des Kontexts; Aufrufer im fremden Prozess müssen ihn sichern.
    bool render(ID3D11DeviceContext* context, std::span<const Hand> hands, const HoloWindow& window, Vec3 eye,
                const HandStyle& style, float alpha, ID3D11Texture2D* target, DXGI_FORMAT format, uint32_t width, uint32_t height,
                const WheelView* wheel = nullptr, const SceneLight& light = {}, std::span<const DepthView> depth = {},
                const ShadowMap* shadow = nullptr);
    // Zeichnet die Hände in das gerade gesetzte Ziel, wie die Sonne sie sieht (siehe ShadowMap).
    bool drawFromSun(ID3D11DeviceContext* context, std::span<const Hand> hands, std::span<const float> alphas, const Mat44& projection,
                     const HandStyle& style);

private:
    bool createTextures();
    void bindMesh(ID3D11DeviceContext* context);
    bool createWheelShaders();
    bool drawWheel(ID3D11DeviceContext* context, const WheelView& wheel, const Mat44& viewProjection, Vec3 eye);
    bool ensureTargets(DXGI_FORMAT format, uint32_t width, uint32_t height);

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader> m_ps, m_shadowPs;
    ComPtr<ID3D11InputLayout> m_layout;
    ComPtr<ID3D11Buffer> m_vertices, m_indices, m_constants;
    SceneBinding m_scene;
    ShadowMap m_noShadow;
    ComPtr<ID3D11RasterizerState> m_rasterRight, m_rasterLeft;
    ComPtr<ID3D11DepthStencilState> m_depthState;
    ComPtr<ID3D11BlendState> m_blend, m_blendOver;
    static constexpr UINT kTextures = 6;
    ComPtr<ID3D11ShaderResourceView> m_textures[kTextures];  // je Stoff Relief, dann je Stoff Farbe und Rauheit
    ComPtr<ID3D11SamplerState> m_sampler;
    UINT m_indexCount = 0;

    struct Wheel {
        std::shared_ptr<const WheelShape> shape;
        ComPtr<ID3D11Buffer> vertices, indices;
        UINT indexCount = 0;
    };
    const Wheel* wheelFor(const std::shared_ptr<const WheelShape>& shape);
    std::vector<Wheel> m_wheels;  // zuletzt gezeigte
    ComPtr<ID3D11VertexShader> m_wheelVs;
    ComPtr<ID3D11PixelShader> m_wheelPs;
    ComPtr<ID3D11InputLayout> m_wheelLayout;
    ComPtr<ID3D11Buffer> m_wheelConstants;

    // Zwischenziel mit Kantenglättung
    ComPtr<ID3D11RenderTargetView> m_colorView;
    ComPtr<ID3D11Texture2D> m_color;
    ComPtr<ID3D11DepthStencilView> m_depthView;
    DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
    uint32_t m_width = 0, m_height = 0;
};

}  // namespace vra
