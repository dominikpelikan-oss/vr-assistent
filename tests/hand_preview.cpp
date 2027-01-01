// Zeichnet die Handschuhe ohne Brille und Sensor aus mehreren Blickwinkeln (zur Kontrolle).
//     hand_preview <Ausgabeordner> [Auflösung]
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "win/hand_renderer.h"

using namespace vra;

namespace {

Hand curled(float fingers, float thumb) {
    Hand h = bindHand();
    for (int f = 0; f < kFingers; ++f) {
        const Vec3 axis = f == 0 ? Vec3{0.2f, 0.9f, -0.3f} : Vec3{1, 0, 0};
        float angle = 0;
        Vec3 old = h.joints[f][1], fresh = old;
        for (int j = 2; j < kFingerJoints; ++j) {
            angle += f == 0 ? thumb : fingers;
            const Vec3 bone = h.joints[f][j] - old;
            old = h.joints[f][j];
            fresh = fresh + rotate(axisAngle(axis, angle), bone);
            h.joints[f][j] = fresh;
        }
    }
    return h;
}

Hand mirrored(Hand h) {
    h.left = !h.left;
    for (auto& finger : h.joints)
        for (Vec3& j : finger) j.x = -j.x;
    h.palm.x = -h.palm.x;
    h.palmNormal.x = -h.palmNormal.x;
    h.wrist.x = -h.wrist.x;
    h.elbow.x = -h.elbow.x;
    return h;
}

bool save(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source, int size, const std::string& path) {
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
    const int row = (size * 3 + 3) & ~3;
    std::vector<uint8_t> out(static_cast<size_t>(row) * size);
    for (int y = 0; y < size; ++y) {
        const auto* line = static_cast<const uint8_t*>(map.pData) + y * map.RowPitch;
        for (int x = 0; x < size; ++x) {
            const float back = 96.0f - 30.0f * y / size;  // neutraler Hintergrund
            for (int c = 0; c < 3; ++c) {
                const float value = line[x * 4 + 2 - c] + back * (1 - line[x * 4 + 3] / 255.0f);
                out[y * row + x * 3 + c] = static_cast<uint8_t>(std::min(value, 255.0f));
            }
        }
    }
    context->Unmap(copy.Get(), 0);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    BITMAPFILEHEADER file{0x4D42, static_cast<DWORD>(54 + out.size()), 0, 0, 54};
    BITMAPINFOHEADER head{40, size, -size, 1, 24, BI_RGB, 0, 0, 0, 0, 0};
    std::fwrite(&file, 14, 1, f);
    std::fwrite(&head, 40, 1, f);
    std::fwrite(out.data(), 1, out.size(), f);
    return std::fclose(f) == 0;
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
        if (!renderer.render(context.Get(), {&hand, 1}, window, {0, 0, 0}, style, 1, target.Get(), desc.Format, size) ||
            !save(device.Get(), context.Get(), target.Get(), size, folder + "/" + v.name + ".bmp")) {
            std::printf("FEHLER: %s\n", v.name);
            return 3;
        }
        QueryPerformanceCounter(&end);
        std::printf("%-14s %6.0f ms samt Abholen\n", v.name, ms(start, end));
    }
    std::printf("%zu Bilder geschrieben\n", std::size(views));
    return 0;
}
