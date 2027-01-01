// Shader der Rennhandschuhe. Die Stoffe stammen aus res/glove_textures.bin, alles andere (Nähte,
// Stiche, Falten, Silikondruck) wird aus der Lage auf dem Handschuh berechnet. Dadurch bleiben
// Kanten in jeder Entfernung scharf und folgen nicht dem Punktraster des Modells.
#pragma once

namespace vra {

// Davor gehören kSceneShader und kShadowLookup. In zwei Teilen, weil MSVC einzelne Zeichenketten in der Länge begrenzt.
constexpr char kGloveShaderForm[] = R"(
cbuffer Constants : register(b0) {
    row_major float3x4 bones[BONES];
    row_major float4x4 viewProjection;
    float3 accent;
    float opacity;
    float3 eye;
    float brightness;
    float4 toSun, sun, sky, ground;
    float4 suitBase, suitStripe, suitEdge;  // Farben des Ärmels
    float2 sleeveRange;                     // hier beginnt er auszublenden, hier ist er weg (mm)
    float2 unused;
};
struct VsIn {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 glove : GLOVE;  // Polsterrand, Fingerlage, Umgebungslicht, Abstand zur Fingerseite
    uint4 bone : BLENDINDICES;
    float4 weight : BLENDWEIGHT;
};
struct VsOut {
    float4 clip : SV_Position;
    float3 world : TEXCOORD0;
    float3 rest : TEXCOORD1;     // Ruhehaltung in mm
    float3 normal : TEXCOORD2;   // Ruhehaltung
    float4 glove : TEXCOORD3;
    float3 axisX : TEXCOORD4;    // Ruhehaltung -> Raum
    float3 axisY : TEXCOORD5;
    float3 axisZ : TEXCOORD6;
};
VsOut vsMain(VsIn v) {
    float3x4 skin = bones[v.bone.x] * v.weight.x + bones[v.bone.y] * v.weight.y +
                    bones[v.bone.z] * v.weight.z + bones[v.bone.w] * v.weight.w;
    VsOut o;
    o.world = mul(skin, float4(v.position, 1));
    o.clip = mul(viewProjection, float4(o.world, 1));
    o.rest = v.position * 1000;
    o.normal = v.normal;
    o.glove = v.glove;
    o.axisX = skin._m00_m10_m20;
    o.axisY = skin._m01_m11_m21;
    o.axisZ = skin._m02_m12_m22;
    return o;
}

// Aus Sicht der Sonne: Deckung und Höhe, siehe shadow_shader.h
float2 psShadow(VsOut i) : SV_Target {
    if (i.rest.z > sleeveRange.y) discard;
    return float2(1, 0.5 - i.clip.z) * opacity;
}

static const float kSeam = 4.5;          // Nähte laufen so weit ober- und unterhalb der Fingerseite
static const float kTau = 6.2831853;

float ridge(float x, float width) {  // glatter Wulst, ähnlich einer Glockenkurve
    float t = saturate(1 - x * x / (width * width * 4));
    return t * t * t * t;
}
float span(float x, float lo, float hi, float soft) {
    return smoothstep(lo - soft, lo + soft, x) * (1 - smoothstep(hi - soft, hi + soft, x));
}
float stitches(float across, float along, float pitch) {  // einzelne Fäden entlang einer Linie
    float t = abs(frac(along / pitch) - 0.5) * pitch;
    return ridge(across, 0.42) * (1 - smoothstep(pitch * 0.5 - 0.75, pitch * 0.5 - 0.35, t));
}
float angleFromTop(float2 p) {  // wie atan2(p.x, p.y), das nicht jeder Shader-Compiler kennt
    float2 a = abs(p);
    float t = min(a.x, a.y) / max(max(a.x, a.y), 1e-5);
    float r = t * (1 - t * t * (0.3271 - t * t * (0.1611 - t * t * 0.0455)));
    r = a.x > a.y ? 1.5707963 - r : r;
    r = p.y < 0 ? 3.1415927 - r : r;
    return p.x < 0 ? -r : r;
}
float hash(float3 p) {
    p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419));
    p *= 17;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}
// Weiches Rauschen: xyz Steigung, w Wert von 0 bis 1
float4 noise(float3 p) {
    float3 i = floor(p), f = p - i;
    float3 u = f * f * (3 - 2 * f), du = 6 * f * (1 - f);
    float a = hash(i), b = hash(i + float3(1, 0, 0)), c = hash(i + float3(0, 1, 0)), d = hash(i + float3(1, 1, 0));
    float e = hash(i + float3(0, 0, 1)), g = hash(i + float3(1, 0, 1)), h = hash(i + float3(0, 1, 1)), k = hash(i + float3(1, 1, 1));
    float kx = b - a, ky = c - a, kz = e - a, kxy = a - b - c + d, kyz = a - c - e + h, kzx = a - b - e + g;
    float kxyz = -a + b + c - d + e - g - h + k;
    float value = a + kx * u.x + ky * u.y + kz * u.z + kxy * u.x * u.y + kyz * u.y * u.z + kzx * u.z * u.x + kxyz * u.x * u.y * u.z;
    return float4(du * float3(kx + kxy * u.y + kzx * u.z + kxyz * u.y * u.z, ky + kyz * u.z + kxy * u.x + kxyz * u.z * u.x,
                              kz + kzx * u.x + kyz * u.y + kxyz * u.x * u.y), value);
}

struct Spot {        // Stelle auf dem Handschuh
    float3 p;
    float pad, joint, side;
    float alongX;    // 1: Naht läuft hier quer (Fingerkuppe, Daumenwurzel), 0: längs
    float pixel;     // Größe eines Bildpunkts in mm
    float rate;      // Änderung von side je mm, in flachen Mulden nahe 0
    float steady;    // 0, wo joint von einem Finger zum nächsten springt
};
struct Form {
    float height;    // Relief in mm
    float thread;    // Nähgarn
    float silicone;  // Griffdruck innen
    float print;     // Farbdruck auf dem Handrücken
    float tab;       // Zuglasche am Klettverschluss
    float creased;   // wie stark der Stoff hier Falten wirft
    float trim;      // am Ärmel: Abstand zur Mitte der Streifen in mm
};

// Griffnoppen: versetztes Raster aus Sechsecken.
float gripDots(float2 p) {
    const float2 cell = float2(4.6, 7.967);
    float2 a = p - cell * round(p / cell);
    float2 b = p - cell * (round(p / cell - 0.5) + 0.5);
    float2 q = abs(dot(a, a) < dot(b, b) ? a : b);
    return 1.75 - max(q.x, q.x * 0.5 + q.y * 0.866);
}

Form gloveForm(Spot s) {
    Form f = (Form)0;
    float fine = saturate(1.7 - s.pixel / 0.55);   // winzige Formen verschwinden, bevor sie flimmern
    float along = lerp(s.p.z, s.p.x, s.alongX);
    float z = s.p.z;

    // Außenliegende Nähte zwischen Handrücken, Seitenstreifen und Innenhand
    float sewn = 1 - smoothstep(2, 6, z);
    float rate = max(s.rate, 0.45);
    float upper = (s.side - kSeam) / rate, lower = (s.side + kSeam) / rate;  // echte Abstände in mm
    sewn *= smoothstep(0.45, 0.7, s.rate);
    float wrap = 0.8 + 0.2 * cos(along * kTau / 1.7) * fine;   // umstochene Kante
    f.height += sewn * (0.62 * ridge(upper, 0.75) + 0.62 * ridge(lower, 0.75)) * wrap;
    f.height -= sewn * 0.3 * (ridge(upper - 1.5, 0.7) + ridge(lower + 1.5, 0.7));
    float seam = stitches(upper - 3.0, along, 3.1) * sewn * (1 - smoothstep(-2.5, -1.5, s.pad));

    // Polster: eingefasster Rand, Rillen quer zum Finger
    float along0 = s.joint * (s.joint < 0 ? 68 : 40);
    float inside = smoothstep(1.6, 2.4, s.pad);
    f.height -= 0.35 * ridge(s.pad + 0.3, 0.6);
    f.height -= 0.55 * inside * pow(0.5 + 0.5 * cos(along0 * kTau / 4.6), 6);

    // Stretch-Rippen über dem Mittelgelenk
    float bend = (s.joint - 1) * (s.joint < 1 ? 40 : 26);
    float ribs = span(bend, -8.5, 8.5, 0.6) * smoothstep(kSeam + 0.8, kSeam + 2.2, s.side) * saturate(s.joint * 4) * s.steady;
    f.height += 0.55 * ribs * cos(bend * kTau / 3.4);

    // Handgelenk: Gummizug, Klettlasche, Stulpe mit Einfassung
    float strap = 0;
    [branch] if (z > 0) {
        float angle = angleFromTop(float2(s.p.x, s.p.y * 1.35));  // 0 = Handrücken
        float around = angle * 26;
        f.height += 0.55 * span(z, 4, 14.5, 2) * cos(angle * 42 + sin(z * 0.45 + angle * 3));
        strap = span(z, STRAP_START, STRAP_END, 0.25);
        float row = min(abs(abs(z - (STRAP_START + STRAP_END) * 0.5) - ((STRAP_END - STRAP_START) * 0.5 - 2.4)),
                        abs(z - (CUFF_END - 6.6)));           // zwei Nähte auf der Lasche, eine an der Stulpe
        seam = max(seam, stitches(row, around, 3.1));
        seam = max(seam, strap * stitches(around - 2.0, z, 3.1));
        f.height += 0.9 * strap * (1 - smoothstep(14, 14.5, around)) * step(-60, around);  // Ende der Lasche
        f.tab = strap * span(around, 3.5, 14.2, 0.15);
        f.height += 0.35 * f.tab * smoothstep(-0.2, 0.5, cos(around * kTau / 2.1)) * span(z, STRAP_START + 4.5, STRAP_END - 4.5, 0.3);
        float binding = (z - (CUFF_END - 1.6)) / 2.6;
        f.height += 0.75 * sqrt(saturate(1 - binding * binding));
        f.height -= 0.3 * ridge(binding + 1.15, 0.2) + 0.5 * ridge(z - (CUFF_END + 1.9), 0.8);
        // Ärmel: Naht an der Unterseite, aufgesetzte Streifen außen
        [branch] if (z > CUFF_END + 2) {
            float below = (3.1415927 - abs(angle)) * 36;
            f.height += 0.7 * ridge(below, 1.1) - 0.3 * ridge(below - 2.2, 0.8);
            seam = max(seam, stitches(below - 4.5, z, 3.4));
            f.trim = (angle - SUIT_STRIPE) * 38;
            f.height += 0.35 * span(f.trim, -16, 16, 0.3);
            seam = max(seam, stitches(abs(f.trim) - 14.6, z, 3.4));
        }
    }

    // Griffdruck auf Handfläche und Fingern, ausgespart an den Gelenken
    [branch] if (s.side < -6) {
        float fingers = span(frac(s.joint), 0.2, 0.82, 0.02) * step(0.1, s.joint);
        float palm = span(z, -62, -12, 1) * step(s.joint, 0.1);
        f.silicone = smoothstep(0, 0.35 + s.pixel, gripDots(s.p.xz)) * max(fingers, palm) * smoothstep(-6.5, -8.5, s.side);
        f.height += 0.4 * f.silicone;
    }

    // Farbdruck: schräge Streifen vom Handgelenk zum Zeigefinger
    float2 d = s.p.xz - float2(7, -22);
    float across = dot(d, float2(0.80, -0.60)), edge = 0.15 + s.pixel * 0.5;
    f.print = max(span(across, -6.5, 1.5, edge), max(span(across, 4, 7, edge), span(across, 9, 10.2, edge)));
    f.print *= span(z, -51, -1, edge) * smoothstep(kSeam + 4.6 - edge, kSeam + 4.6 + edge, s.side) * (1 - smoothstep(-1.5, -1, s.pad));
    f.height += 0.1 * f.print;

    // Stoff wirft Falten, vor allem innen an den Gelenken und am Handgelenk
    float joints = ridge(frac(s.joint + 0.5) - 0.5, 0.16) * step(0.3, s.joint) * (1 - ribs);
    f.creased = saturate(0.35 + 0.9 * joints + 0.8 * span(z, -14, 12, 8) - 0.3 * inside - 0.35 * strap);

    f.thread = seam * fine;
    f.height += 0.32 * f.thread;
    return f;
}
)";

constexpr char kGloveShaderLight[] = R"(
// Je Stoff: Relief (Neigung x, y) und Oberfläche (Farbschwankung, Rauheit)
Texture2D<float2> knitRelief : register(t0);
Texture2D<float2> suedeRelief : register(t1);
Texture2D<float2> leatherRelief : register(t2);
Texture2D<float2> knitSurface : register(t3);
Texture2D<float2> suedeSurface : register(t4);
Texture2D<float2> leatherSurface : register(t5);
SamplerState tiled : register(s0);

struct Cloth {
    float3 slope;    // Neigung durch das Gewebe
    float shade;     // Farbschwankung
    float rough;
};
// Stoff von drei Seiten auflegen, damit er sich auf keiner Fläche verzerrt.
Cloth cloth(Texture2D<float2> relief, Texture2D<float2> surface, float size, float3 p, float3 dx, float3 dy, float3 w) {
    float3 q = p / size;
    dx /= size;
    dy /= size;
    Cloth c = (Cloth)0;
    [branch] if (w.y > 0.02) {
        float2 n = relief.SampleGrad(tiled, q.xz, dx.xz, dy.xz) * 2 - 1;
        float2 s = surface.SampleGrad(tiled, q.xz, dx.xz, dy.xz);
        c.slope += w.y * float3(n.x, 0, n.y);
        c.shade += w.y * s.x;
        c.rough += w.y * s.y;
    }
    [branch] if (w.x > 0.02) {
        float2 n = relief.SampleGrad(tiled, q.yz, dx.yz, dy.yz) * 2 - 1;
        float2 s = surface.SampleGrad(tiled, q.yz, dx.yz, dy.yz);
        c.slope += w.x * float3(0, n.x, n.y);
        c.shade += w.x * s.x;
        c.rough += w.x * s.y;
    }
    [branch] if (w.z > 0.02) {
        float2 n = relief.SampleGrad(tiled, q.xy, dx.xy, dy.xy) * 2 - 1;
        float2 s = surface.SampleGrad(tiled, q.xy, dx.xy, dy.xy);
        c.slope += w.z * float3(n.x, n.y, 0);
        c.shade += w.z * s.x;
        c.rough += w.z * s.y;
    }
    c.shade = (c.shade - 0.5) * 2;
    return c;
}

float glossy(float3 n, float3 v, float3 l, float rough) {  // GGX
    float3 h = normalize(l + v);
    float a = max(rough * rough, 0.03), a2 = a * a;
    float nh = saturate(dot(n, h)), nl = saturate(dot(n, l)), nv = saturate(dot(n, v)) + 0.05;
    float d = a2 / (3.14159 * pow(nh * nh * (a2 - 1) + 1, 2));
    float k = a * 0.5;
    float g = 0.25 / ((nl * (1 - k) + k) * (nv * (1 - k) + k));
    float fresnel = 0.04 + 0.96 * pow(1 - saturate(dot(v, h)), 5);
    return d * g * fresnel * nl;
}

// Ein paar Millimeter darf die Hand eintauchen: Sie hält das Lenkrad, und ein Handschuh gibt nach.
float sceneFree(SceneView s, float3 at, float4 d) {
    const float kSink = 0.005, kSoft = 0.004;
    float4 distance = 1 / max(s.inverse.x + s.inverse.y * d, 1e-4);
    float4 free = 1 - saturate((at.z - distance - kSink) / kSoft);
    float2 f = frac(at.xy);
    return lerp(lerp(free.x, free.y, f.x), lerp(free.z, free.w, f.x), f.y);
}
// Wie viel von dieser Stelle vor dem liegt, was das Spiel dort zeigt.
float inFront(float3 world) {
    float free = 1;
    float3 at = scenePoint(scene0, world);
    if (scene0.used && !(sceneOutside(scene0, at) && scene1.used)) {
        free = sceneFree(scene0, at, float4(sceneDepth0.Load(sceneTexel(scene0, at, 0, 0)), sceneDepth0.Load(sceneTexel(scene0, at, 1, 0)),
                                            sceneDepth0.Load(sceneTexel(scene0, at, 0, 1)), sceneDepth0.Load(sceneTexel(scene0, at, 1, 1))));
    } else if (scene1.used) {
        at = scenePoint(scene1, world);
        free = sceneFree(scene1, at, float4(sceneDepth1.Load(sceneTexel(scene1, at, 0, 0)), sceneDepth1.Load(sceneTexel(scene1, at, 1, 0)),
                                            sceneDepth1.Load(sceneTexel(scene1, at, 0, 1)), sceneDepth1.Load(sceneTexel(scene1, at, 1, 1))));
    }
    return free;
}

float4 psMain(VsOut i) : SV_Target {
    float free = inFront(i.world);
    if (free < 0.02 || i.rest.z > sleeveRange.y) discard;
    float3 rest = normalize(i.normal);
    float3 dx = ddx(i.rest), dy = ddy(i.rest);

    Spot s;
    s.p = i.rest;
    s.pad = i.glove.x;
    s.joint = i.glove.y;
    s.side = i.glove.w;
    s.pixel = max(length(dx), length(dy));
    float3 r1 = cross(dy, rest), r2 = cross(rest, dx);
    float det = dot(dx, r1);
    float3 seamway = cross(rest, sign(det) * (ddx(s.side) * r1 + ddy(s.side) * r2));  // entlang der Naht
    s.alongX = step(abs(seamway.z), abs(seamway.x));
    s.rate = length(seamway) / max(abs(det), 1e-6);
    float jump = length(float2(ddx(s.joint), ddy(s.joint))) / max(s.pixel, 1e-4);
    s.steady = 1 - smoothstep(0.05, 0.09, jump);
    Spot sx = s, sy = s;
    sx.p += dx; sx.pad += ddx(s.pad); sx.joint += ddx(s.joint); sx.side += ddx(s.side);
    sy.p += dy; sy.pad += ddy(s.pad); sy.joint += ddy(s.joint); sy.side += ddy(s.side);
    Form form = gloveForm(s);

    // Relief in eine geneigte Oberfläche umrechnen (Mikkelsen, Bump Mapping Unparametrized Surfaces)
    float3 slope = sign(det) * ((gloveForm(sx).height - form.height) * r1 + (gloveForm(sy).height - form.height) * r2);
    slope /= max(abs(det), 1e-6);
    const float3 stretch = float3(0.07, 0.07, 0.21);              // Falten laufen quer zu den Fingern
    float3 wave = float3(0, 0, 0.5 * sin(s.p.x * 0.13 + s.p.z * 0.05) + 0.4 * sin(s.p.y * 0.21));
    slope += 1.1 * form.creased * noise(s.p * stretch + wave).xyz * stretch;
    slope *= min(1, 1.6 / max(length(slope), 1e-4));

    // Welcher Stoff liegt hier?
    float z = s.p.z;
    float soft = s.pixel * 0.5 + 0.1;
    float leather = max(smoothstep(-0.3 - soft, -0.3 + soft, s.pad), span(z, STRAP_START, STRAP_END, soft));
    float sleeve = smoothstep(CUFF_END + 1.6 - soft, CUFF_END + 1.6 + soft, z);
    float binding = span(z, CUFF_END - 4.2, CUFF_END + 1.6, soft);
    float suede = smoothstep(-kSeam + soft, -kSeam - soft, s.side) * smoothstep(STRAP_START, STRAP_START - 1, z) * (1 - sleeve);
    suede *= 1 - leather;
    float stripe = smoothstep(-kSeam - soft, -kSeam + soft, s.side) * smoothstep(kSeam + soft, kSeam - soft, s.side);
    stripe *= 1 - smoothstep(2, 6, z);
    float knit = saturate(1 - leather - suede - sleeve);

    float3 w = pow(abs(rest), 5);
    w /= w.x + w.y + w.z;
    Cloth c = (Cloth)0;
    [branch] if (knit > 0.01) {
        Cloth k = cloth(knitRelief, knitSurface, 56, s.p, dx, dy, w);
        c.slope += k.slope * knit * 1.1 * (1 - 0.55 * form.print);
        c.shade += k.shade * knit * (1 - 0.5 * form.print);
        c.rough += k.rough * knit;
    }
    [branch] if (suede > 0.01) {
        Cloth k = cloth(suedeRelief, suedeSurface, 60, s.p, dx, dy, w);
        c.slope += k.slope * suede * 0.9 * (1 - form.silicone);
        c.shade += k.shade * 1.3 * suede * (1 - form.silicone);
        c.rough += k.rough * suede;
    }
    [branch] if (leather > 0.01) {
        Cloth k = cloth(leatherRelief, leatherSurface, 42, s.p, dx, dy, w);
        c.slope += k.slope * leather * 0.9;
        c.shade += k.shade * leather;
        c.rough += k.rough * leather;
    }

    [branch] if (sleeve > 0.01) {  // dichter Stoff des Anzugs
        Cloth k = cloth(knitRelief, knitSurface, 24, s.p, dx, dy, w);
        c.slope += k.slope * sleeve * 0.55;
        c.shade += k.shade * sleeve * 0.5;
        c.rough += k.rough * sleeve;
    }

    // Farben (linear)
    float3 color = float3(0.030, 0.031, 0.035) * knit + float3(0.040, 0.039, 0.039) * suede + float3(0.021, 0.021, 0.023) * leather;
    float edge = s.pixel * 0.5 + 0.1;
    float3 suit = lerp(suitBase.rgb, suitStripe.rgb, span(form.trim, -10, 10, edge));
    suit = lerp(suit, suitEdge.rgb, span(abs(form.trim), 12.2, 16, edge));
    color = lerp(color, suit, sleeve);
    float colored = max(max(stripe * knit, form.print * knit), max(binding, form.tab));
    color = lerp(color, accent * 0.55 + 0.004, colored);
    color *= max(1 + c.shade * lerp(1, 0.9, colored), 0.15);
    // Leicht ungleichmäßig wie getragen; auf dem Wildleder kräftiger und feiner (Strich im Leder)
    float worn = noise(s.p * (suede > 0.5 ? 0.16 : 0.045) + 7).w - 0.45;
    color *= 1 + worn * lerp(0.25, 0.6, suede) * (1 - sleeve);
    color = lerp(color, accent * 0.30 + 0.015, form.silicone);
    color = lerp(color, float3(0.34, 0.33, 0.31), form.thread * 0.8);

    float rough = lerp(saturate(c.rough + 0.12), 0.46, leather * 0.7);
    rough = lerp(rough, 0.33, form.silicone);
    rough = lerp(rough, 0.50, max(form.print * knit, form.tab) * 0.8);
    float shine = lerp(0.35, 1.0, max(leather, max(form.silicone, form.print * 0.6)));
    float fuzz = saturate(knit + suede + 0.5 * sleeve) * (1 - form.silicone) * (1 - 0.7 * form.print);

    // Licht: Himmel durch die Frontscheibe, die Sonne, schwaches Gegenlicht
    float3 n = normalize(rest + c.slope - slope);
    n = normalize(n.x * i.axisX + n.y * i.axisY + n.z * i.axisZ);
    float3 v = normalize(eye - i.world);
    float3 key = toSun.xyz, fill = normalize(float3(0.75, 0.25, 0.60));
    float occlusion = saturate(i.glove.z) * saturate(1 + form.height * 0.35);
    float open = lerp(occlusion, 1, 0.25);
    float unshaded = 1 - min(1.25 * shadowStrength, 0.9) * handShadow(i.world, 0.005);
    float lightKey = lerp(saturate(dot(n, key)), saturate((dot(n, key) + 0.3) / 1.3), fuzz * 0.6) * lerp(occlusion, 1, 0.45) * unshaded;
    float lightFill = saturate((dot(n, fill) + 0.2) / 1.2);
    float daylight = sky.g / 0.76, sunlight = sun.g / 1.81;  // gemessen an einem hellen Tag
    float3 ambient = lerp(ground.rgb, sky.rgb, n.y * 0.5 + 0.5) * open;
    float3 lit = color * (ambient + lightKey * sun.rgb + lightFill * 0.30 * daylight * open);
    float rim = pow(1 - saturate(dot(n, v)), 4);
    lit += fuzz * rim * (color * 0.9 + 0.012) * (0.4 * daylight + lightKey * sunlight) * open;                    // Flaum im Streiflicht
    lit += shine * (glossy(n, v, key, rough) * 1.216 * sun.rgb * unshaded + glossy(n, v, fill, rough) * 0.5 * daylight) * occlusion;
    lit += shine * (1 - rough) * (0.02 + 0.25 * pow(1 - saturate(dot(n, v)), 5)) * ambient * 0.5;  // Spiegelung der Umgebung

    // Der Ärmel löst sich in einem feinen Punktmuster auf. So verdeckt er auch dann nichts, wenn man
    // am Arm entlangschaut. Blickt man direkt hinein, bleibt er zu.
    float along = dot(v, normalize(i.axisZ));
    float visible = max(1 - smoothstep(sleeveRange.x, sleeveRange.y - 4, z), smoothstep(0.80, 0.95, along) * step(CUFF_END, z));
    uint2 pixel = uint2(i.clip.xy) & 3;
    uint mixed = pixel.x ^ pixel.y;
    uint order = ((mixed & 1) << 3) | ((pixel.y & 1) << 2) | (mixed & 2) | ((pixel.y & 2) >> 1);  // Bayer 4x4
    visible *= free;
    float a = floor(visible * SAMPLES + (order + 0.5) / 16) / SAMPLES;  // wird zur Zahl der belegten Abtastpunkte
    return float4(saturate(lit * brightness) * a, a);
}
)";

}  // namespace vra
