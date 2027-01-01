// Zeichnet die Handschuhe ohne Brille und Sensor aus mehreren Blickwinkeln (zur Kontrolle).
//     hand_preview <Ausgabeordner> [Auflösung]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/grip.h"
#include "sim_scene.h"
#include "test_hands.h"
#include "win/hand_renderer.h"
#include "win/hand_shadow.h"
#include "win/hint_image.h"
#include "win/pad_image.h"

using namespace vra;
using namespace vra::test;

namespace {

// Holt ein Bild mit vier Bytes je Punkt ab.
bool fetch(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source, int width, int height, std::vector<uint8_t>& out) {
    D3D11_TEXTURE2D_DESC desc;
    source->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> copy;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &copy))) return false;
    context->CopyResource(copy.Get(), source);
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    out.resize(static_cast<size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y) std::memcpy(out.data() + static_cast<size_t>(y) * width * 4, static_cast<const uint8_t*>(map.pData) + y * map.RowPitch, width * 4);
    context->Unmap(copy.Get(), 0);
    return true;
}

// rgb: dicht gepackt
bool write(const std::vector<uint8_t>& rgb, int width, int height, const std::string& path) {
    const int row = (width * 3 + 3) & ~3;
    std::vector<uint8_t> out(static_cast<size_t>(row) * height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int c = 0; c < 3; ++c) out[y * row + x * 3 + c] = rgb[(static_cast<size_t>(y) * width + x) * 3 + 2 - c];
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    BITMAPFILEHEADER file{0x4D42, static_cast<DWORD>(54 + out.size()), 0, 0, 54};
    BITMAPINFOHEADER head{40, width, -height, 1, 24, BI_RGB, 0, 0, 0, 0, 0};
    std::fwrite(&file, 14, 1, f);
    std::fwrite(&head, 40, 1, f);
    std::fwrite(out.data(), 1, out.size(), f);
    return std::fclose(f) == 0;
}

// Auf neutralem Hintergrund.
bool save(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source, int width, int height, const std::string& path) {
    std::vector<uint8_t> pixels;
    if (!fetch(device, context, source, width, height, pixels)) return false;
    std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
    for (size_t i = 0; i < pixels.size() / 4; ++i) {
        const float back = 96.0f - 30.0f * static_cast<float>(i / width) / height;
        for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = static_cast<uint8_t>(std::min(pixels[i * 4 + c] + back * (1 - pixels[i * 4 + 3] / 255.0f), 255.0f));
    }
    return write(rgb, width, height, path);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    openLog(L"vorschau.log");
    const std::string folder = argv[1];
    const int size = argc > 2 ? std::atoi(argv[2]) : 1024;

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = E_FAIL;
    for (const auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    }
    LARGE_INTEGER t0, t1, t2, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    const HandMesh mesh = buildHandMesh();
    QueryPerformanceCounter(&t1);
    HandRenderer::prepare();
    LARGE_INTEGER t3;
    QueryPerformanceCounter(&t3);
    HandRenderer renderer;
    if (FAILED(hr) || !renderer.init(device.Get(), mesh)) {
        std::printf("FEHLER: Direct3D oder Shader\n");
        return 2;
    }
    QueryPerformanceCounter(&t2);
    const auto ms = [&](LARGE_INTEGER a, LARGE_INTEGER b) { return 1e3 * (b.QuadPart - a.QuadPart) / f.QuadPart; };
    std::printf("Im Hintergrund: Modell %.0f ms (%zu Punkte), Shader %.0f ms. Im Bildtakt: Direct3D-Objekte %.0f ms\n",
                ms(t0, t1), mesh.vertices.size(), ms(t1, t3), ms(t3, t2));

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = size;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> target;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &target))) return 2;

    const Vec3 x{1, 0, 0}, z{0, 0, 1};
    const Quat top = axisAngle(x, 1.45f);                        // Blick auf den Handrücken
    const Quat palm = axisAngle(z, 3.1416f) * axisAngle(x, -1.45f);  // Blick in die Handfläche
    const Quat wheel = axisAngle(z, -0.5f) * axisAngle(x, 0.75f);    // am Lenkrad
    struct View {
        const char* name;
        Hand hand;
        Pose pose;
        float halfSize;  // 0: wie im Spiel, das Fenster folgt der Hand
    };
    const View views[] = {
        {"fahrer", curled(-0.62f, -0.25f), {wheel, {0.17f, -0.30f, -0.33f}}, 0},
        {"ruecken", bindHand(), {top, {0.01f, -0.06f, -0.5f}}, 0.135f},
        {"innen", bindHand(), {palm, {0, -0.06f, -0.5f}}, 0.135f},
        {"lenkrad", curled(-0.62f, -0.25f), {wheel, {0.02f, -0.02f, -0.5f}}, 0.11f},
        {"lenkrad_links", mirrored(curled(-0.62f, -0.25f)), {axisAngle(z, 0.5f) * axisAngle(x, 0.75f), {-0.02f, -0.02f, -0.5f}}, 0.11f},
        {"nah", curled(-0.3f, -0.1f), {top, {0.015f, -0.085f, -0.5f}}, 0.055f},
        {"stulpe", bindHand(), {axisAngle(x, 1.0f), {0, 0.03f, -0.5f}}, 0.06f},
    };
    HandConfig style;
    if (argc > 3 && std::string(argv[3]) == "film") {
        // Kurzer Ablauf im BMW: Die rechte Hand greift zur Seite, der Sensor verliert beide, dann lenken und schalten.
        constexpr int kRate = 25;
        constexpr float kStep = 1.0f / kRate;
        WheelPlacement placement;
        placement.xMm = placement.yMm = 0;
        placement.zMm = -500;
        DriverHand drivers[2];
        const auto ease = [](float from, float to, float t) {
            const float x = clampf((t - from) / (to - from), 0, 1);
            return x * x * (3 - 2 * x);
        };
        for (int n = 0; n < 7 * kRate; ++n) {
            const float t = n * kStep, steering = 0.9f * std::sin(ease(3.0f, 5.0f, t) * 2 * kPi) * (t < 5 ? 1.0f : 0.0f);
            const WheelHold hold{&wheelShape(0), wheelPose(placement, steering), wheelPose(placement, 0), 1};
            if (n == 21 * kRate / 4) drivers[1].pullPaddle();                            // 5,25 s: hoch
            if (n == 23 * kRate / 4 || n == 6 * kRate) drivers[0].pullPaddle();          // 5,75 s: zweimal herunter
            Hand hands[2];
            for (int side = 0; side < 2; ++side) {
                const float away = side ? ease(0.8f, 1.3f, t) : 0, wave = 0.004f * std::sin(t * 7 + side);
                const Hand seen = transformHand(hold.column, handAtWheel(curled(-0.62f + 0.45f * away, -0.25f + 0.2f * away), side == 0, 0,
                                                                         Vec3{0.01f, wave, 0.015f} + Vec3{0.07f, 0.02f, 0.11f} * away));
                drivers[side].update(side == 0, t < 1.8f ? &seen : nullptr, &hold, {true, true}, kStep);
                hands[side] = drivers[side].shown();
            }
            const WheelView view{WheelConfig().cars[0].shape, hold.wheel, 1, 1};
            HoloWindow window;
            window.pose.p = {0, 0, -0.5f};
            window.halfSize = 0.23f;
            char name[32];
            std::snprintf(name, sizeof(name), "/film_%03d.bmp", n);
            if (!renderer.render(context.Get(), hands, window, {0, 0.25f, 0}, style, 1, target.Get(), desc.Format, size, size, &view) ||
                !save(device.Get(), context.Get(), target.Get(), size, size, folder + name)) {
                return 3;
            }
        }
        return 0;
    }
    // Hände am Lenkrad bei verschiedenem Licht, sonst wie "spiel".
    const auto saveLights = [&] {
        struct Sky {
            const char* name;
            float altitude, relative;  // Grad; relative: Sonne gegenüber der Fahrtrichtung, rechts positiv
            int skies;
            float rain;
        };
        for (const Sky& sky : {Sky{"mittag", 55, 20, 0, 0}, Sky{"abend_links", 7, -60, 0, 0}, Sky{"abend_rechts", 7, 60, 0, 0},
                               Sky{"regen", 40, 0, 3, 0.8f}, Sky{"daemmerung", -2, 0, 1, 0}, Sky{"nacht", -30, 0, 0, 0}}) {
            WheelPlacement placement;
            placement.xMm = placement.yMm = 0;
            placement.zMm = -500;
            const WheelView view{WheelConfig().cars[0].shape, wheelPose(placement, 0), 1, 0};
            Hand hands[2];
            for (const bool left : {true, false}) hands[left ? 0 : 1] = transformHand(view.pose, handAtWheel(curled(-0.62f, -0.25f), left, 0, {}));
            HoloWindow window;
            window.pose.p = {0, 0, -0.5f};
            window.halfSize = 0.2f;
            if (!renderer.render(context.Get(), hands, window, {0, 0.25f, 0}, style, 1, target.Get(), desc.Format, size, size, &view,
                                 sceneLight(radians(sky.altitude), radians(sky.relative), 0, sky.skies, sky.rain, true)) ||
                !save(device.Get(), context.Get(), target.Get(), size, size, folder + "/licht_" + sky.name + ".bmp")) {
                return false;
            }
        }
        return true;
    };
    // Ganze Unterarme: einzeln von oben und unten, dann beide aus Sicht des Fahrers.
    const auto saveArms = [&] {
        HandStyle dressed = style;
        dressed.suit = {0x16305C, 0xE8E8E8, 0xD01818};
        const Vec3 eyes[2] = {{-0.032f, 0, 0}, {0.032f, 0, 0}};
        D3D11_TEXTURE2D_DESC broad = desc;
        broad.Width = size * 2;
        ComPtr<ID3D11Texture2D> wide;
        if (FAILED(device->CreateTexture2D(&broad, nullptr, &wide))) return false;
        for (const bool under : {false, true}) {
            HoloWindow window;
            const Quat q = axisAngle({0, 1, 0}, under ? 1.3f : -1.3f) * axisAngle({1, 0, 0}, under ? -1.5f : 1.5f);
            const Hand hand = transformHand({q, {0, 0, -0.5f}}, bindHand());
            window.update(hand, eyes, true);
            if (!renderer.render(context.Get(), {&hand, 1}, window, {}, under ? HandStyle(style) : dressed, 1, wide.Get(), desc.Format, size * 2, size) ||
                !save(device.Get(), context.Get(), wide.Get(), size * 2, size, folder + (under ? "/arm_unten.bmp" : "/arm_oben.bmp"))) {
                return false;
            }
        }
        WheelPlacement placement;
        const WheelHold hold{&wheelShape(0), wheelPose(placement, 0), wheelPose(placement, 0), 1};
        const WheelView view{WheelConfig().cars[0].shape, hold.wheel, 1, 1};
        Hand hands[2];
        for (int i = 0; i < 2; ++i) {
            DriverHand driver;
            for (int step = 0; step < 9; ++step) driver.update(i == 0, nullptr, &hold, {true, true}, 1 / 90.0f);
            hands[i] = driver.shown();
        }
        HoloWindow window;
        window.pose = {axisAngle({1, 0, 0}, -0.6f), {0, -0.27f, -0.42f}};
        window.halfSize = 0.3f;
        return renderer.render(context.Get(), hands, window, {}, dressed, 1, target.Get(), desc.Format, size, size, &view) &&
               save(device.Get(), context.Get(), target.Get(), size, size, folder + "/arme_fahrer.bmp");
    };
    // Hände, Arme und ihre Schatten im Cockpit der Attrappe, aus Sicht des Fahrers.
    const auto saveShadows = [&] {
        SimScene scene;
        ShadowMap map;
        HandShadow shadow;
        ComPtr<ID3D11Texture2D> color, depth, shade;
        D3D11_TEXTURE2D_DESC deep = desc;
        deep.Format = DXGI_FORMAT_R32_TYPELESS;
        deep.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        const CD3D11_SHADER_RESOURCE_VIEW_DESC read(D3D11_SRV_DIMENSION_TEXTURE2DARRAY, DXGI_FORMAT_R32_FLOAT, 0, 1, 0, 1);
        DepthView seen;
        if (!scene.init(device.Get(), wheelShape(0), size, desc.Format) || !map.init(device.Get()) || !shadow.init(device.Get()) ||
            FAILED(device->CreateTexture2D(&desc, nullptr, &color)) || FAILED(device->CreateTexture2D(&desc, nullptr, &shade)) ||
            FAILED(device->CreateTexture2D(&deep, nullptr, &depth)) || FAILED(device->CreateShaderResourceView(depth.Get(), &read, &seen.texture))) {
            return false;
        }
        WheelPlacement placement;
        const WheelHold hold{&wheelShape(0), wheelPose(placement, 0), wheelPose(placement, 0), 1};
        Hand hands[2];
        for (int i = 0; i < 2; ++i) {
            DriverHand driver;
            for (int step = 0; step < 9; ++step) driver.update(i == 0, nullptr, &hold, {true, true}, 1 / 90.0f);
            hands[i] = driver.shown();
        }
        // Blick und Fenster decken sich, so passen alle Bilder aufeinander.
        constexpr float kAway = 0.45f, kHalf = 0.30f;
        const Pose eye{axisAngle({1, 0, 0}, -0.55f), {}};
        HoloWindow window;
        window.pose = eye * Pose{{}, {0, 0, -kAway}};
        window.halfSize = kHalf;
        const float angle = std::atan(kHalf / kAway);
        const Vec3 right = rotate(eye.q, {1, 0, 0}), up = rotate(eye.q, {0, 1, 0}), ahead = rotate(eye.q, {0, 0, -1});
        const float scale = size * 0.5f * kAway / kHalf, mid = size * 0.5f;
        const auto row = [&seen](int i, Vec3 v) { seen.toPixel.m[i][0] = v.x, seen.toPixel.m[i][1] = v.y, seen.toPixel.m[i][2] = v.z; };
        row(0, right * scale + ahead * mid), row(1, up * -scale + ahead * mid), row(2, ahead);
        seen.invScale = 1 / SimScene::kNear;
        seen.right = seen.bottom = size;

        HandStyle dressed = style;
        dressed.suit = {0x16305C, 0xE8E8E8, 0xD01818};
        const float alphas[2] = {1, 1};
        struct Sky {
            const char* name;
            float altitude, relative;
            int skies;
            bool roof;
            float strength;
        };
        for (const Sky& sky : {Sky{"ohne", 50, 25, 0, true, 0}, Sky{"mittag", 50, 25, 0, true, 1}, Sky{"offen", 50, 25, 0, false, 1}, Sky{"seite_ohne", 25, -70, 0, true, 0}, Sky{"seite", 25, -70, 0, true, 1},
                               Sky{"wolken", 50, 25, 3, true, 1}, Sky{"nacht", -30, 0, 0, true, 1}}) {
            const SceneLight light = sceneLight(radians(sky.altitude), radians(sky.relative), 0, sky.skies, 0, sky.roof);
            const ShadowLight sun = shadowLight(light);
            scene.draw(context.Get(), color.Get(), depth.Get(), 0, toXr(eye), {-angle, angle, angle, -angle}, hold.wheel);
            LARGE_INTEGER start, end;
            QueryPerformanceCounter(&start);
            std::vector<uint8_t> back, dark, front;
            if (!map.cast(context.Get(), renderer, hands, alphas, sun, sky.strength, dressed) ||
                !shadow.render(context.Get(), map, sun, window, {}, shade.Get(), desc.Format, size, size, {&seen, 1}, std::nullopt) ||
                !renderer.render(context.Get(), hands, window, {}, dressed, 1, target.Get(), desc.Format, size, size, nullptr, light, {&seen, 1}, &map) ||
                !fetch(device.Get(), context.Get(), shade.Get(), size, size, dark) || !fetch(device.Get(), context.Get(), color.Get(), size, size, back) ||
                !fetch(device.Get(), context.Get(), target.Get(), size, size, front)) {
                return false;
            }
            QueryPerformanceCounter(&end);
            std::vector<uint8_t> rgb(static_cast<size_t>(size) * size * 3);
            for (size_t i = 0; i < front.size() / 4; ++i) {
                for (int c = 0; c < 3; ++c) {
                    // Gemischt wird wie in der Brille mit linearen Werten. Das Cockpit ist hier heller, damit man etwas sieht.
                    const auto linear = [](uint8_t v) { return std::pow(v / 255.0f, 2.2f); };
                    const float value = linear(front[i * 4 + c]) + linear(back[i * 4 + c]) * 4 * (1 - dark[i * 4 + 3] / 255.0f) * (1 - front[i * 4 + 3] / 255.0f);
                    rgb[i * 3 + c] = static_cast<uint8_t>(255 * std::pow(std::min(value, 1.0f), 1 / 2.2f));
                }
            }
            std::printf("Schatten %-8s %6.0f ms samt Abholen, Staerke %.2f, Rand %.2f\n", sky.name, ms(start, end), sun.strength, sun.spread);
            if (!write(rgb, size, size, folder + "/schatten_" + sky.name + ".bmp")) return false;
        }
        return true;
    };
    if (argc > 3 && std::string(argv[3]) == "schatten") return saveShadows() ? 0 : 3;
    if (!saveShadows()) return 3;
    if (argc > 3 && std::string(argv[3]) == "arme") return saveArms() ? 0 : 3;
    if (!saveArms()) return 3;
    if (argc > 3 && std::string(argv[3]) == "licht") return saveLights() ? 0 : 3;
    if (!saveLights()) return 3;
    for (const View& v : views) {
        HoloWindow window;
        const Hand hand = transformHand(v.pose, v.hand);
        if (v.halfSize > 0) {
            window.pose.p = {0, 0, -0.5f};
            window.halfSize = v.halfSize;
        } else {
            window.update(hand, {{-0.032f, 0, 0}, {0.032f, 0, 0}});
        }
        LARGE_INTEGER start, end;
        QueryPerformanceCounter(&start);
        if (!renderer.render(context.Get(), {&hand, 1}, window, {0, 0, 0}, style, 1, target.Get(), desc.Format, size, size) ||
            !save(device.Get(), context.Get(), target.Get(), size, size, folder + "/" + v.name + ".bmp")) {
            std::printf("FEHLER: %s\n", v.name);
            return 3;
        }
        QueryPerformanceCounter(&end);
        std::printf("%-14s %6.0f ms samt Abholen\n", v.name, ms(start, end));
    }
    // Beide Hände am Lenkrad, so ungenau gemessen wie vom Sensor: links im Bild die Messung, dann
    // der Griff, von der Seite, und so, wie es im Spiel bleibt (das Lenkrad zeichnet dort iRacing).
    for (int car = 0; car < kKnownCars; ++car) {
        const std::shared_ptr<const WheelShape> shape = WheelConfig().cars[car].shape;
        const Hand right = curled(-0.5f, -0.2f);
        const Hand seen[2] = {handAtWheel(right, true, car, {0.02f, 0.01f, 0.03f}), handAtWheel(right, false, car, {-0.02f, 0.025f, 0.03f})};
        struct Shot {
            const char* name;
            float steering, turn, distance, halfSize, opacity;
            bool grip, pull = false;
        };
        for (const Shot& shot : {Shot{"gemessen", 0, 0, 0.5f, 0.2f, 1, false}, Shot{"griff", 0, 0, 0.5f, 0.2f, 1, true},
                                 Shot{"lenken", 0.9f, 0, 0.5f, 0.2f, 1, true}, Shot{"seite", 0, 1.1f, 0.5f, 0.2f, 1, true},
                                 Shot{"hinten", 0, 2.7f, 0.5f, 0.2f, 1, true}, Shot{"spiel", 0, 0, 0.5f, 0.2f, 0, true},
                                 // Beide Hände verloren und am Lenkrad abgelegt, darunter beim Ziehen der Wippen.
                                 Shot{"verloren", 0, 0, 0.5f, 0.2f, 1, true}, Shot{"verloren_lenken", 1.6f, 0, 0.5f, 0.2f, 1, true},
                                 Shot{"schalten", 0, 0, 0.5f, 0.2f, 1, true, true}, Shot{"schalten_seite", 0, 1.1f, 0.5f, 0.2f, 1, true, true},
                                 Shot{"schalten_hinten", 0, 2.7f, 0.5f, 0.2f, 1, true, true}, Shot{"schalten_spiel", 0, 0, 0.5f, 0.2f, 0, true, true},
                                 Shot{"nah_halten", 0, 0, 0.5f, 0.1f, 1, true}, Shot{"nah_schalten", 0, 0, 0.5f, 0.1f, 1, true, true}}) {
            WheelPlacement placement;
            placement.xMm = placement.yMm = 0;
            placement.zMm = -1000 * shot.distance;
            WheelView view{shape, wheelPose(placement, shot.steering), 1, shot.opacity};
            if (shot.turn != 0) view.pose.q = axisAngle({0, 1, 0}, shot.turn) * view.pose.q;
            Hand hands[2];
            const bool close = std::string(shot.name).starts_with("nah"), lost = close || shot.pull || std::string(shot.name).starts_with("verloren");
            for (int i = 0; i < 2; ++i) {
                hands[i] = transformHand(view.pose, seen[i]);
                if (lost) {
                    WheelHold hold{&wheelShape(car), view.pose, wheelPose(placement, 0), 1};
                    if (shot.turn != 0) hold.column.q = axisAngle({0, 1, 0}, shot.turn) * hold.column.q;
                    DriverHand driver;
                    driver.update(i == 0, nullptr, &hold, {true, true}, 1 / 90.0f);
                    if (shot.pull) driver.pullPaddle();
                    for (int step = 0; step < 9; ++step) driver.update(i == 0, nullptr, &hold, {true, true}, 1 / 90.0f);
                    hands[i] = driver.shown();
                    continue;
                }
                WheelGrip grip;
                for (int step = 0; shot.grip && step < 60; ++step) {
                    hands[i] = transformHand(view.pose, seen[i]);
                    hands[i] = grip.apply(hands[i], wheelShape(car), view.pose, 1, 1 / 90.0f);
                }
            }
            HoloWindow window;
            window.pose.p = {close ? 0.12f : 0.0f, close ? 0.01f : 0.0f, -shot.distance};
            window.halfSize = shot.halfSize;
            if (!renderer.render(context.Get(), hands, window, {0, 0.25f, 0}, style, 1, target.Get(), desc.Format, size, size, &view) ||
                !save(device.Get(), context.Get(), target.Get(), size, size, folder + "/lenkrad" + std::to_string(car) + "_" + shot.name + ".bmp")) {
                std::printf("FEHLER: %s\n", shot.name);
                return 3;
            }
        }
    }
    // Nummernpad als Buttonbox: unbeschriftet und beschriftet mit drei gedrückten Tasten.
    const auto saveImage = [&](const PadImage& image, uint32_t pressed, const char* name) {
        std::vector<uint32_t> pixels = image.normal;
        for (int key = 0; key < kPadKeys; ++key) {
            const RECT r = padKeyRect(key);
            for (LONG y = r.top; (pressed >> key & 1) && y < r.bottom; ++y)
                std::copy_n(image.pressed.begin() + y * image.width + r.left, r.right - r.left, pixels.begin() + y * image.width + r.left);
        }
        BITMAPINFOHEADER info{sizeof(BITMAPINFOHEADER), static_cast<LONG>(image.width), -static_cast<LONG>(image.height), 1, 32, BI_RGB};
        BITMAPFILEHEADER file{0x4D42, static_cast<DWORD>(sizeof(file) + sizeof(info) + pixels.size() * 4), 0, 0, sizeof(file) + sizeof(info)};
        for (uint32_t& p : pixels) p = (p & 0xFF00FF00u) | (p & 0xFF) << 16 | (p >> 16 & 0xFF);
        FILE* f = std::fopen((folder + "/" + name + ".bmp").c_str(), "wb");
        if (!f) return;
        std::fwrite(&file, sizeof(file), 1, f);
        std::fwrite(&info, sizeof(info), 1, f);
        std::fwrite(pixels.data(), 4, pixels.size(), f);
        std::fclose(f);
    };
    const auto savePad = [&](const PadConfig& config, uint32_t pressed, const char* name) { saveImage(drawPad(config), pressed, name); };
    saveImage(drawHint(Hint::Steer, 60), 0, "anleitung_lenken");
    saveImage(drawHint(Hint::Outline, 0), 0, "anleitung_umriss");
    PadConfig pad;
    savePad(pad, 1u << 5, "buttonbox_leer");
    const std::pair<const char*, int> labels[kPadKeys] = {
        {"Boxenfunk", 0}, {"TC −", 3}, {"ABS −", 4}, {"Bremse hinten", 1}, {"TC +", 3}, {"ABS +", 4}, {"Bremse vorne", 1},
        {"Licht", 0}, {"Licht-hupe", 0}, {"Wischer", 0}, {"Box-stopp", 6}, {"Starter", 2}, {"Pit Limiter", 5}, {"Blick zurück", 0},
        {"Black Box", 0}, {"Zündung", 1}, {"", 0}, {"VR Mitte", 6}, {"Kein Service", 0}};
    for (int i = 0; i < kPadKeys; ++i) pad.buttons[i] = {labels[i].first, labels[i].second};
    savePad(pad, 1u << kPadPlus | 1u << 4 | 1u << 9, "buttonbox");
    DashState dash;
    dash.traction = 4, dash.abs = 3, dash.brakeBias = 52.5f, dash.limiter = 1;
    for (PadButton& b : pad.buttons) b.value = padValueOf(b.label);
    LARGE_INTEGER from, to, perSecond;
    QueryPerformanceCounter(&from);
    const PadImage withValues = drawPad(pad, padTexts(pad, dash));
    QueryPerformanceCounter(&to);
    QueryPerformanceFrequency(&perSecond);
    std::printf("Buttonbox zeichnen: %.1f ms\n", static_cast<double>(to.QuadPart - from.QuadPart) * 1000 / static_cast<double>(perSecond.QuadPart));
    saveImage(withValues, 1u << 4, "buttonbox_werte");
    pad.align = true;
    savePad(pad, 0, "buttonbox_ausrichten");
    std::printf("Bilder geschrieben\n");
    return 0;
}
