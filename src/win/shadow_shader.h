// Schatten: Aus Sicht der Sonne entsteht ein Bild der Hände (Deckung und Höhe). Seine verkleinerten
// Stufen ergeben ohne Körnung einen Rand, der mit dem Abstand weicher wird.
#pragma once

namespace vra {

// Nachschlagen im Bild der Sonne, auch für die Hände selbst (b2, t8, s1).
constexpr char kShadowLookup[] = R"(
cbuffer Shadow : register(b2) {
    float4 shadowX, shadowY, shadowHeight;  // Raum -> Stelle im Bild (0 bis 1) und Höhe über seiner Mitte in Metern
    float shadowTexel;     // Größe eines Bildpunkts in Metern
    float shadowDepth;     // erfasste Tiefe in Metern
    float shadowSpread, shadowReach;
    float shadowStrength;  // 0: kein Bild vorhanden
    float3 shadowUnused;
};
Texture2D<float2> shadowMap : register(t8);
SamplerState shadowSampler : register(s1);

// Kann hier überhaupt ein Schatten liegen? Eine einzige Probe.
bool nearHands(float3 world) {
    float4 p = float4(world, 1);
    float2 uv = float2(dot(shadowX, p), dot(shadowY, p));
    float wide = max(shadowSpread * shadowReach * 0.5, 0.02);
    return shadowMap.SampleLevel(shadowSampler, uv, log2(wide / shadowTexel) + 0.5).x > 0.002;
}

// Wie viel Licht Hände und Arme einer Stelle nehmen. slack: So viel höher muss liegen, was Schatten wirft.
float handShadow(float3 world, float slack) {
    float4 p = float4(world, 1);
    float2 uv = float2(dot(shadowX, p), dot(shadowY, p));
    float height = dot(shadowHeight, p);
    float shade = 0;
    [branch] if (shadowStrength > 0 && abs(uv.x - 0.5) < 0.65 && abs(uv.y - 0.5) < 0.65) {
        // Erst grob: Liegt hier etwas zur Sonne hin, und wie weit weg?
        float wide = max(shadowSpread * shadowReach * 0.5, 0.02);
        float2 rough = shadowMap.SampleLevel(shadowSampler, uv, log2(wide / shadowTexel));
        float away = rough.y * shadowDepth / max(rough.x, 1e-4) - height;
        [branch] if (rough.x > 0.003 && away > -0.05) {
            // Dann mit dem Rand, der zu diesem Abstand gehört
            float soft = clamp(shadowSpread * away, 0.0016, wide * 0.6);
            float level = log2(max(soft * 0.55 / shadowTexel, 1));
            // Acht Proben auf zwei Ringen, sonst sind die groben Stufen als Kästchen zu sehen
            float2 a = float2(soft, soft * 0.4) * 0.38 / (shadowTexel * SHADOW_SIZE), b = float2(soft * 0.3, soft) * 0.8 / (shadowTexel * SHADOW_SIZE);
            float2 sum = 0.15 * (shadowMap.SampleLevel(shadowSampler, uv + a, level) + shadowMap.SampleLevel(shadowSampler, uv - a, level) +
                                 shadowMap.SampleLevel(shadowSampler, uv + float2(-a.y, a.x), level) +
                                 shadowMap.SampleLevel(shadowSampler, uv + float2(a.y, -a.x), level)) +
                         0.1 * (shadowMap.SampleLevel(shadowSampler, uv + b, level) + shadowMap.SampleLevel(shadowSampler, uv - b, level) +
                                shadowMap.SampleLevel(shadowSampler, uv + float2(-b.y, b.x), level) +
                                shadowMap.SampleLevel(shadowSampler, uv + float2(b.y, -b.x), level));
            float above = sum.y * shadowDepth / max(sum.x, 1e-4) - height;
            shade = sum.x * smoothstep(slack, slack * 2 + 0.003, above) * (1 - smoothstep(shadowReach * 0.5, shadowReach, above));
        }
    }
    return shade;
}
)";

// Schwarze Ebene vor dem Cockpit, die so weit deckt, wie der Schatten reicht.
constexpr char kShadowShader[] = R"(
cbuffer Receiver : register(b0) {
    float3 center; float halfWidth;   // Fenster, durch das man schaut
    float3 axisX; float halfHeight;
    float3 axisY; float softNormal;
    float3 eye; float panelOn;
    float3 panelCenter; float unused0;  // die Buttonbox liegt vor allem, was das Spiel zeigt
    float3 panelX; float unused1;       // Achsen, geteilt durch die halbe Größe
    float3 panelY; float unused2;
};
struct VsOut {
    float4 clip : SV_Position;
    float2 at : TEXCOORD0;
};
VsOut vsMain(uint id : SV_VertexID) {
    VsOut o;
    o.at = float2(id == 1 ? 3 : -1, id == 2 ? 3 : -1);
    o.clip = float4(o.at, 0.5, 1);
    return o;
}
// Was an dieser Stelle des Fensters zu sehen ist, als Vielfaches des Wegs vom Auge zum Fenster. 0: nichts.
float seen(float3 world) {
    float far = 0;
    float3 at = scenePoint(scene0, world);
    if (scene0.used && !(sceneOutside(scene0, at) && scene1.used)) {
        float d = sceneDepth0.Load(sceneTexel(scene0, at + 0.5, 0, 0));
        far = sceneOutside(scene0, at) ? 0 : 1 / max((scene0.inverse.x + scene0.inverse.y * d) * at.z, 1e-3);
    } else if (scene1.used) {
        at = scenePoint(scene1, world);
        float d = sceneDepth1.Load(sceneTexel(scene1, at + 0.5, 0, 0));
        far = sceneOutside(scene1, at) ? 0 : 1 / max((scene1.inverse.x + scene1.inverse.y * d) * at.z, 1e-3);
    }
    float3 ray = world - eye, normal = cross(panelX, panelY);
    float slope = dot(ray, normal), hit = dot(panelCenter - eye, normal) / (abs(slope) > 1e-6 ? slope : 1e-6);
    float3 on = eye + ray * hit - panelCenter;
    bool inside = panelOn > 0 && slope < 0 && hit > 0 &&  // von hinten ist die Buttonbox unsichtbar
                  abs(dot(on, panelX)) < 1 && abs(dot(on, panelY)) < 1;
    return inside ? hit : far;
}
float4 psMain(VsOut i) : SV_Target {
    float2 pixel = float2(ddx(i.at.x), ddy(i.at.y));
    float3 middle = center + axisX * (i.at.x * halfWidth) + axisY * (i.at.y * halfHeight) - eye;
    float3 right = axisX * (pixel.x * halfWidth), down = axisY * (pixel.y * halfHeight);
    float f = seen(eye + middle);
    [branch] if (!(f > 0) || !nearHands(eye + middle * f)) return 0;
    // An den Kanten des Cockpits vier Proben je Bildpunkt, sonst wären sie im Schatten gezackt
    float3 a = middle + right * 0.375 + down * 0.125, b = middle - right * 0.375 - down * 0.125;
    float3 c = middle - right * 0.125 + down * 0.375, d = middle + right * 0.125 - down * 0.375;
    float fa = seen(eye + a), fb = seen(eye + b), fc = seen(eye + c), fd = seen(eye + d);
    float flat = max(max(fa, fb), max(fc, fd)) - min(min(fa, fb), min(fc, fd));
    float shade = 0;
    [branch] if (flat < 0.008 * f) {
        shade = handShadow(eye + middle * f, 0.002);
    } else {
        [branch] if (fa > 0) shade += handShadow(eye + a * fa, 0.002);
        [branch] if (fb > 0) shade += handShadow(eye + b * fb, 0.002);
        [branch] if (fc > 0) shade += handShadow(eye + c * fc, 0.002);
        [branch] if (fd > 0) shade += handShadow(eye + d * fd, 0.002);
        shade *= 0.25;
    }
    // Was sich vom Licht abwendet, liegt ohnehin im eigenen Schatten.
    float3 normal = cross(a * fa - b * fb, c * fc - d * fd);
    normal = normalize(normal + float3(0, 1e-12, 0));
    normal *= dot(normal, middle) > 0 ? -1 : 1;
    float facing = smoothstep(-softNormal, 0.25, dot(normal, normalize(shadowHeight.xyz)));
    shade *= flat < 0.03 ? facing : 1;
    return float4(0, 0, 0, saturate(shade * shadowStrength));
}
)";

}  // namespace vra
