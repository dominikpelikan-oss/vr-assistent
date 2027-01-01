// Shader für das Lenkrad-Modell. Im Rennen wird damit nur die Tiefe geschrieben (ohne Farbbild),
// sichtbar ist das Modell beim Ausrichten und in der Vorschau.
#pragma once

namespace vra {

constexpr char kWheelShader[] = R"(
cbuffer Constants : register(b0) {
    row_major float3x4 world;
    row_major float4x4 viewProjection;
    float3 color;
    float opacity;
    float3 eye;
    float scale;
};
struct VsOut {
    float4 clip : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : NORMAL;
};
VsOut vsMain(float3 position : POSITION, float3 normal : NORMAL) {
    VsOut o;
    o.world = mul(world, float4(position * scale, 1));
    o.normal = mul((float3x3)world, normal);
    o.clip = mul(viewProjection, float4(o.world, 1));
    return o;
}
float4 psMain(VsOut i) : SV_Target {
    float3 n = normalize(i.normal);
    float3 view = normalize(eye - i.world);
    float light = 0.45 + 0.55 * saturate(dot(n, normalize(float3(0.2, 0.9, 0.5))));
    float edge = 1 - saturate(dot(n, view));  // heller Rand, damit der Umriss gut zu sehen ist
    edge *= edge;
    float alpha = saturate(opacity * (1 + edge));
    return float4((color * light + edge * 0.35) * alpha, alpha);
}
)";

}  // namespace vra
