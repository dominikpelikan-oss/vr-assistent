// Macht das Tiefenbild des Spiels in einem Shader nutzbar (Konstanten in b1, Texturen in t6 und t7).
#pragma once

#include <span>

#include "win/common.h"
#include "win/game_depth.h"

namespace vra {

constexpr char kSceneShader[] = R"(
struct SceneView {   // Siehe DepthView
    row_major float3x4 toPixel;
    int4 rect;       // links, oben, rechts, unten
    float2 inverse;  // 1 / Abstand = x + y * Tiefenwert
    int slice;
    int used;
};
cbuffer Scene : register(b1) {
    SceneView scene0, scene1;  // die zweite nur, wenn das Spiel die Mitte schärfer zeichnet
};
Texture2DArray<float> sceneDepth0 : register(t6);
Texture2DArray<float> sceneDepth1 : register(t7);

// Bildpunkt und Blicktiefe in einer Ansicht des Spiels.
float3 scenePoint(SceneView s, float3 world) {
    float3 h = mul(s.toPixel, float4(world, 1));
    return float3(h.xy / max(h.z, 1e-4) - 0.5, h.z);
}
int4 sceneTexel(SceneView s, float3 at, int x, int y) {
    return int4(clamp(int2(floor(at.xy)) + int2(x, y), s.rect.xy, s.rect.zw - 1), s.slice, 0);
}
bool sceneOutside(SceneView s, float3 at) {
    return at.x < s.rect.x || at.y < s.rect.y || at.x >= s.rect.z - 1 || at.y >= s.rect.w - 1;
}
)";

class SceneBinding {
public:
    bool init(ID3D11Device* device);
    bool bind(ID3D11DeviceContext* context, std::span<const DepthView> views);
    static void unbind(ID3D11DeviceContext* context);  // die Tiefe gehört dem Spiel

private:
    ComPtr<ID3D11Buffer> m_constants;
};

}  // namespace vra
