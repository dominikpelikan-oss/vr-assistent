// Zeichnet Hände mit Direct3D 11 so, wie sie durch ein HoloWindow zu sehen sind.
#pragma once

#include <span>

#include "core/hand_mesh.h"
#include "core/holo_window.h"
#include "win/common.h"

namespace vra {

class HandRenderer {
public:
    // Übersetzt die Shader vorab. Das dauert und gehört deshalb nicht in den Bildtakt eines Spiels.
    static void prepare();
    bool init(ID3D11Device* device, const HandMesh& mesh);

    // target: quadratische Textur mit einem sRGB-Format (Ausgabe mit vormultipliziertem Alpha).
    // Verändert den Zustand des Kontexts; Aufrufer im fremden Prozess müssen ihn sichern.
    bool render(ID3D11DeviceContext* context, std::span<const Hand> hands, const HoloWindow& window, Vec3 eye,
                const HandConfig& style, float alpha, ID3D11Texture2D* target, DXGI_FORMAT format, uint32_t size);

private:
    bool createTextures();
    bool ensureTargets(DXGI_FORMAT format, uint32_t size);

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader> m_ps;
    ComPtr<ID3D11InputLayout> m_layout;
    ComPtr<ID3D11Buffer> m_vertices, m_indices, m_constants;
    ComPtr<ID3D11RasterizerState> m_rasterRight, m_rasterLeft;
    ComPtr<ID3D11DepthStencilState> m_depthState;
    ComPtr<ID3D11BlendState> m_blend;
    static constexpr UINT kTextures = 6;
    ComPtr<ID3D11ShaderResourceView> m_textures[kTextures];  // je Stoff Relief, dann je Stoff Farbe und Rauheit
    ComPtr<ID3D11SamplerState> m_sampler;
    UINT m_indexCount = 0;

    // Zwischenziel mit Kantenglättung
    ComPtr<ID3D11RenderTargetView> m_colorView;
    ComPtr<ID3D11Texture2D> m_color;
    ComPtr<ID3D11DepthStencilView> m_depthView;
    DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
    uint32_t m_size = 0;
};

}  // namespace vra
