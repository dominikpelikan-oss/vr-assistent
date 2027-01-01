// Zeichnet die Schatten, die Hände und Unterarme auf das Cockpit und die Buttonbox werfen.
#pragma once

#include <optional>
#include <span>

#include "core/shadow.h"
#include "win/common.h"
#include "win/scene_binding.h"

namespace vra {

// Schwächere Schatten sieht niemand, etwa bei Nacht. Dann entfällt die ganze Arbeit.
constexpr float kFaintShadow = 0.03f;

class HandRenderer;
struct HandStyle;

// Fläche, die nicht vom Spiel stammt, aber auch Schatten bekommt.
struct ShadowPanel {
    Pose pose;  // z zeigt zum Betrachter
    float width = 0, height = 0;
};

// Das Bild der Hände aus Sicht der Sonne, auch für den Shader der Hände selbst.
class ShadowMap {
public:
    bool init(ID3D11Device* device);
    // alphas: wie deutlich jede Hand gerade zu sehen ist.
    bool cast(ID3D11DeviceContext* context, HandRenderer& renderer, std::span<const Hand> hands, std::span<const float> alphas,
              const ShadowLight& light, float strength, const HandStyle& style);
    void clear() { m_ready = false; }
    // Konstanten in b2, Bild in t8, Abtastung in s1. Ohne Bild gibt es keinen Schatten.
    bool bind(ID3D11DeviceContext* context) const;
    static void unbind(ID3D11DeviceContext* context);

    static constexpr UINT kSize = 1024;

private:
    ComPtr<ID3D11Texture2D> m_color;
    ComPtr<ID3D11RenderTargetView> m_target;
    ComPtr<ID3D11ShaderResourceView> m_view;
    ComPtr<ID3D11DepthStencilView> m_depth;
    ComPtr<ID3D11SamplerState> m_sampler;
    ComPtr<ID3D11Buffer> m_constants, m_none;
    bool m_ready = false;
};

class HandShadow {
public:
    static void prepare();
    bool init(ID3D11Device* device);
    // target: Textur in der Größe width x height; wird ganz überschrieben.
    bool render(ID3D11DeviceContext* context, const ShadowMap& map, const ShadowLight& light, const HoloWindow& window, Vec3 eye,
                ID3D11Texture2D* target, DXGI_FORMAT format, uint32_t width, uint32_t height, std::span<const DepthView> depth,
                const std::optional<ShadowPanel>& panel);

private:
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader> m_ps;
    ComPtr<ID3D11RasterizerState> m_raster;
    ComPtr<ID3D11DepthStencilState> m_noDepth;
    ComPtr<ID3D11Buffer> m_constants;
    SceneBinding m_scene;
};

}  // namespace vra
