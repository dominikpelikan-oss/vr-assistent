// OpenXR-Laufzeit für Tests ohne Brille.
//  - prüft die Regeln des Standards, gegen die eine echte Laufzeit empfindlich wäre
//  - setzt ausgewählte Bilder für beide Augen zusammen und speichert sie als BMP
//
// Umgebungsvariablen:
//   MOCK_OUT     Ordner für Protokoll und Bilder
//   MOCK_SHOTS   Bildnummern, z. B. "40,80"
//   MOCK_PHOTO   Datei, die jederzeit ein Bild auslöst, siehe unten
//   MOCK_NAME    Vorsilbe der Dateinamen
//   MOCK_STILL   "1": Kopf stillhalten, damit sich Bilder vergleichen lassen
//   MOCK_LOOK    "1": Kopf bewegt sich wie beim Kalibrieren (test_hands.h)
//   MOCK_RECENTER  Sobald es diese Datei gibt, ist die Sicht neu zentriert
//   MOCK_REJECT  "1": Bilder mit Quad-Ebenen ablehnen (Fehlerfall der Layer)
#include "win/common.h"

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <dxgi1_2.h>
#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "core/math.h"
#include "test_hands.h"

using namespace vra;

namespace {

constexpr XrDuration kFrame = 11'111'111;
constexpr int kShotSize = 700;

struct MockSwapchain {
    XrSwapchainCreateInfo info;
    std::vector<ComPtr<ID3D11Texture2D>> images;
    std::deque<uint32_t> acquired;
    bool waited = false;
    int next = 0, released = -1;
};

std::recursive_mutex g_mutex;
FILE* g_log = nullptr;
std::string g_out, g_name;
std::set<int> g_shots;
bool g_depthUnreadable = false;  // MOCK_DEPTH_COPY: Tiefenbilder lassen sich nur kopieren
bool g_reject = false, g_still = false, g_look = false, g_recentered = false;
std::string g_recenterFile, g_photoFile;

bool g_session = false, g_running = false;
ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;
std::deque<XrSessionState> g_events;
std::map<uint64_t, XrReferenceSpaceType> g_spaces;
std::map<uint64_t, std::unique_ptr<MockSwapchain>> g_swapchains;
uint64_t g_nextHandle = 100;
int g_frames = 0, g_begun = 0, g_waited = 0, g_violations = 0, g_handFrames = 0;
XrTime g_nextDisplay = 0;

void print(const char* format, ...) {
    if (!g_log) return;
    va_list args;
    va_start(args, format);
    std::vfprintf(g_log, format, args);
    va_end(args);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}

#define RULE(cond, ...)                       \
    do {                                      \
        if (!(cond)) {                        \
            ++g_violations;                   \
            print("VERSTOSS: " __VA_ARGS__);  \
        }                                     \
    } while (0)

std::string env(const char* name) {
    char buffer[1024] = {};
    GetEnvironmentVariableA(name, buffer, sizeof(buffer));
    return buffer;
}

XrTime clockNow() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<XrTime>(static_cast<double>(t.QuadPart) * 1e9 / static_cast<double>(f.QuadPart));
}

XrPosef xr(const Pose& p) { return {{p.q.x, p.q.y, p.q.z, p.q.w}, {p.p.x, p.p.y, p.p.z}}; }
Pose pose(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, {p.position.x, p.position.y, p.position.z}};
}

// Kopf schwankt leicht und blickt etwas nach unten, wie beim Fahren.
Pose headAt(XrTime time) {
    if (g_look) {
        const Pose head = test::lookingHead(static_cast<double>(time) * 1e-9);
        return g_recentered ? Pose{axisAngle({0, 1, 0}, 0.15f), {-0.08f, 0, 0}} * head : head;
    }
    const double t = g_still ? 0 : static_cast<double>(time) * 1e-9;
    return {axisAngle({0, 1, 0}, 0.12f * static_cast<float>(std::sin(t * 1.3))) * axisAngle({1, 0, 0}, -0.22f),
            {0.02f * static_cast<float>(std::sin(t * 0.9)), 0.01f * static_cast<float>(std::sin(t * 1.7)), 0.0f}};
}
Pose spaceToWorld(XrSpace space, XrTime time) {
    const auto it = g_spaces.find(reinterpret_cast<uint64_t>(space));
    return it != g_spaces.end() && it->second == XR_REFERENCE_SPACE_TYPE_VIEW ? headAt(time) : Pose{};
}
Pose eyeAt(int eye, XrTime time) { return headAt(time) * Pose{{}, {eye == 0 ? -0.032f : 0.032f, 0, 0}}; }

// ---------------------------------------------------------------------------------------------
// Bildzusammensetzung

struct Image {
    int width = 0, height = 0;
    std::vector<float> rgba;  // linear, vormultipliziert
    void sample(float u, float v, float (&out)[4]) const {
        const float x = clampf(u * width - 0.5f, 0, width - 1.001f), y = clampf(v * height - 0.5f, 0, height - 1.001f);
        const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
        const int x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
        const float fx = x - x0, fy = y - y0;
        for (int c = 0; c < 4; ++c) {
            const auto at = [&](int px, int py) { return rgba[(static_cast<size_t>(py) * width + px) * 4 + c]; };
            out[c] = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
        }
    }
};

Image readImage(const XrSwapchainSubImage& sub) {
    const MockSwapchain& chain = *g_swapchains.at(reinterpret_cast<uint64_t>(sub.swapchain));
    D3D11_TEXTURE2D_DESC desc;
    chain.images[chain.released]->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    Image image;
    if (FAILED(g_device->CreateTexture2D(&desc, nullptr, &staging))) return image;
    g_context->CopyResource(staging.Get(), chain.images[chain.released].Get());
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(g_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return image;
    image.width = static_cast<int>(desc.Width);
    image.height = static_cast<int>(desc.Height);
    image.rgba.resize(static_cast<size_t>(desc.Width) * desc.Height * 4);
    const bool bgra = chain.info.format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    for (UINT y = 0; y < desc.Height; ++y) {
        const auto* row = static_cast<const uint8_t*>(map.pData) + static_cast<size_t>(y) * map.RowPitch;
        for (UINT x = 0; x < desc.Width; ++x) {
            float* out = &image.rgba[(static_cast<size_t>(y) * desc.Width + x) * 4];
            for (int c = 0; c < 3; ++c) {
                const float s = row[x * 4 + (bgra ? 2 - c : c)] / 255.0f;
                out[c] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
            }
            out[3] = row[x * 4 + 3] / 255.0f;
        }
    }
    g_context->Unmap(staging.Get(), 0);
    return image;
}

void writeBmp(const std::string& path, const std::vector<uint8_t>& bgr, int width, int height) {
    const std::string partial = path + ".teil";
    FILE* f = std::fopen(partial.c_str(), "wb");
    if (!f) return;
    BITMAPFILEHEADER file{0x4D42, static_cast<DWORD>(54 + bgr.size()), 0, 0, 54};
    BITMAPINFOHEADER head{40, width, -height, 1, 24, BI_RGB, 0, 0, 0, 0, 0};
    std::fwrite(&file, 14, 1, f);
    std::fwrite(&head, 40, 1, f);
    std::fwrite(bgr.data(), 1, bgr.size(), f);
    std::fclose(f);
    MoveFileExA(partial.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);  // erst vollständig sichtbar machen
}

void saveShot(const XrFrameEndInfo& info, const std::string& tag) {
    struct Prepared {
        const XrCompositionLayerBaseHeader* header;
        Image images[2];
    };
    std::vector<Prepared> layers;
    for (uint32_t i = 0; i < info.layerCount; ++i) {
        Prepared p{info.layers[i]};
        if (p.header->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const auto& l = *reinterpret_cast<const XrCompositionLayerProjection*>(p.header);
            for (int e = 0; e < 2; ++e) p.images[e] = readImage(l.views[e].subImage);
        } else {
            p.images[0] = readImage(reinterpret_cast<const XrCompositionLayerQuad*>(p.header)->subImage);
        }
        layers.push_back(std::move(p));
    }
    // Beide Augen nebeneinander, je 100° Sichtfeld.
    const int w = kShotSize * 2, h = kShotSize;
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 3);
    const float extent = std::tan(radians(50));
    for (int eye = 0; eye < 2; ++eye) {
        const Pose view = eyeAt(eye, info.displayTime);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < kShotSize; ++x) {
                const Vec3 ray = rotate(view.q, {((x + 0.5f) / kShotSize * 2 - 1) * extent,
                                                 (1 - (y + 0.5f) / kShotSize * 2) * extent, -1});
                float color[3] = {};
                for (const Prepared& p : layers) {
                    float s[4] = {};
                    bool hit = false, blend = false;
                    if (p.header->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                        const auto& v = reinterpret_cast<const XrCompositionLayerProjection*>(p.header)->views[eye];
                        const Vec3 d = rotate(conjugate(pose(v.pose).q), ray);
                        if (d.z < 0) {
                            const float l = std::tan(v.fov.angleLeft), r = std::tan(v.fov.angleRight);
                            const float u = std::tan(v.fov.angleUp), b = std::tan(v.fov.angleDown);
                            const float tx = (d.x / -d.z - l) / (r - l), ty = (d.y / -d.z - u) / (b - u);
                            hit = tx >= 0 && tx <= 1 && ty >= 0 && ty <= 1;
                            if (hit) p.images[eye].sample(tx, ty, s);
                        }
                    } else {
                        const auto& q = *reinterpret_cast<const XrCompositionLayerQuad*>(p.header);
                        blend = q.layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                        if (q.eyeVisibility == (eye == 0 ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_LEFT)) continue;
                        const Pose toQuad = inverse(spaceToWorld(q.space, info.displayTime) * pose(q.pose));
                        const Vec3 o = transform(toQuad, view.p), d = rotate(toQuad.q, ray);
                        if (o.z > 0 && d.z < 0) {
                            const Vec3 at = o + d * (o.z / -d.z);
                            const float tx = at.x / q.size.width + 0.5f, ty = 0.5f - at.y / q.size.height;
                            hit = tx >= 0 && tx <= 1 && ty >= 0 && ty <= 1;
                            if (hit) p.images[0].sample(tx, ty, s);
                        }
                    }
                    if (!hit) continue;
                    const float keep = blend ? 1 - s[3] : 0;
                    for (int c = 0; c < 3; ++c) color[c] = s[c] + color[c] * keep;
                }
                uint8_t* px = &out[(static_cast<size_t>(y) * w + eye * kShotSize + x) * 3];
                for (int c = 0; c < 3; ++c) {
                    const float v = clampf(color[2 - c], 0, 1);
                    px[c] = static_cast<uint8_t>(255 * (v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f) + 0.5f);
                }
            }
        }
    }
    writeBmp(g_out + "\\" + g_name + "_" + tag + ".bmp", out, w, h);
}

// ---------------------------------------------------------------------------------------------
// OpenXR-Funktionen

XrResult XRAPI_CALL mockEnumerateInstanceExtensionProperties(const char*, uint32_t capacity, uint32_t* count, XrExtensionProperties* out) {
    const char* names[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME, XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME, XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME};
    *count = 3;
    for (uint32_t i = 0; i < std::min(capacity, 3u); ++i) {
        strcpy_s(out[i].extensionName, names[i]);
        out[i].extensionVersion = 1;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockCreateInstance(const XrInstanceCreateInfo* info, XrInstance* instance) {
    g_out = env("MOCK_OUT");
    g_name = env("MOCK_NAME").empty() ? "bild" : env("MOCK_NAME");
    g_reject = env("MOCK_REJECT") == "1";
    g_photoFile = env("MOCK_PHOTO");
    g_still = env("MOCK_STILL") == "1";
    g_look = env("MOCK_LOOK") == "1";
    g_recenterFile = env("MOCK_RECENTER");
    g_depthUnreadable = !env("MOCK_DEPTH_COPY").empty();
    g_shots.clear();
    const std::string shots = env("MOCK_SHOTS");
    for (size_t p = 0; p < shots.size(); p = shots.find(',', p) == std::string::npos ? shots.size() : shots.find(',', p) + 1) {
        g_shots.insert(std::atoi(shots.c_str() + p));
    }
    if (!g_out.empty() && !g_log) g_log = std::fopen((g_out + "\\" + g_name + "_laufzeit.log").c_str(), "a");  // je Sitzung wird die Laufzeit neu geladen
    print("Instanz fuer %s, %u Erweiterungen", info->applicationInfo.applicationName, info->enabledExtensionCount);
    *instance = reinterpret_cast<XrInstance>(1);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockDestroyInstance(XrInstance) {
    RULE(!g_session, "Sitzung beim Beenden noch offen");
    print("ENDE: %d Bilder, davon %d mit Haenden, %d Verstoesse", g_frames, g_handFrames, g_violations);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockGetInstanceProperties(XrInstance, XrInstanceProperties* p) {
    strcpy_s(p->runtimeName, "Pimax OpenXR (Test)");
    p->runtimeVersion = 1;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockPollEvent(XrInstance, XrEventDataBuffer* buffer) {
    const std::lock_guard lock(g_mutex);
    if (g_events.empty()) return XR_EVENT_UNAVAILABLE;
    XrEventDataSessionStateChanged event{XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED};
    event.session = reinterpret_cast<XrSession>(2);
    event.state = g_events.front();
    event.time = clockNow();
    g_events.pop_front();
    std::memcpy(buffer, &event, sizeof(event));
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockGetSystem(XrInstance, const XrSystemGetInfo*, XrSystemId* id) {
    *id = 1;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockGetSystemProperties(XrInstance, XrSystemId, XrSystemProperties* p) {
    strcpy_s(p->systemName, "Pimax Crystal (Test)");
    p->graphicsProperties = {16384, 16384, 16};
    p->trackingProperties = {XR_TRUE, XR_TRUE};
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockGetD3D11GraphicsRequirements(XrInstance, XrSystemId, XrGraphicsRequirementsD3D11KHR* r) {
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    factory->EnumAdapters1(0, &adapter);
    DXGI_ADAPTER_DESC1 desc;
    adapter->GetDesc1(&desc);
    r->adapterLuid = desc.AdapterLuid;
    r->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockCreateSession(XrInstance, const XrSessionCreateInfo* info, XrSession* session) {
    const std::lock_guard lock(g_mutex);
    RULE(!g_session, "zweite Sitzung gleichzeitig");
    g_device = static_cast<const XrGraphicsBindingD3D11KHR*>(info->next)->device;
    g_device->GetImmediateContext(&g_context);
    g_session = true;
    g_frames = g_begun = g_waited = 0;
    g_events = {XR_SESSION_STATE_IDLE, XR_SESSION_STATE_READY};
    *session = reinterpret_cast<XrSession>(2);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockDestroySession(XrSession) {
    const std::lock_guard lock(g_mutex);
    RULE(g_swapchains.empty(), "%zu Swapchains nicht freigegeben", g_swapchains.size());
    RULE(g_spaces.empty(), "%zu Spaces nicht freigegeben", g_spaces.size());
    g_swapchains.clear();
    g_spaces.clear();
    g_session = g_running = false;
    g_events.clear();
    g_context.Reset();
    g_device.Reset();
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockBeginSession(XrSession, const XrSessionBeginInfo*) {
    const std::lock_guard lock(g_mutex);
    g_running = true;
    g_events.insert(g_events.end(), {XR_SESSION_STATE_SYNCHRONIZED, XR_SESSION_STATE_VISIBLE, XR_SESSION_STATE_FOCUSED});
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockEndSession(XrSession) {
    const std::lock_guard lock(g_mutex);
    g_running = false;
    g_events.insert(g_events.end(), {XR_SESSION_STATE_IDLE, XR_SESSION_STATE_EXITING});
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockRequestExitSession(XrSession) {
    const std::lock_guard lock(g_mutex);
    if (!g_running) return XR_ERROR_SESSION_NOT_RUNNING;
    g_events.insert(g_events.end(), {XR_SESSION_STATE_VISIBLE, XR_SESSION_STATE_SYNCHRONIZED, XR_SESSION_STATE_STOPPING});
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockCreateReferenceSpace(XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* space) {
    const std::lock_guard lock(g_mutex);
    g_spaces[++g_nextHandle] = info->referenceSpaceType;
    *space = reinterpret_cast<XrSpace>(g_nextHandle);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockDestroySpace(XrSpace space) {
    const std::lock_guard lock(g_mutex);
    return g_spaces.erase(reinterpret_cast<uint64_t>(space)) ? XR_SUCCESS : XR_ERROR_HANDLE_INVALID;
}
XrResult XRAPI_CALL mockLocateSpace(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* location) {
    const std::lock_guard lock(g_mutex);
    RULE(time > 0 && std::llabs(time - clockNow()) < 1'000'000'000, "xrLocateSpace mit unplausibler Zeit");
    location->pose = xr(inverse(spaceToWorld(base, time)) * spaceToWorld(space, time));
    location->locationFlags = 0xF;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockLocateViews(XrSession, const XrViewLocateInfo* info, XrViewState* state, uint32_t capacity,
                                    uint32_t* count, XrView* views) {
    const std::lock_guard lock(g_mutex);
    RULE(info->viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, "falsche View-Konfiguration");
    *count = 2;
    state->viewStateFlags = 0xF;
    for (uint32_t i = 0; i < std::min(capacity, 2u); ++i) {
        views[i].pose = xr(inverse(spaceToWorld(info->space, info->displayTime)) * eyeAt(static_cast<int>(i), info->displayTime));
        const float in = radians(42), out = radians(52);
        views[i].fov = {i == 0 ? -out : -in, i == 0 ? in : out, radians(50), -radians(50)};
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockEnumerateViewConfigurationViews(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t capacity,
                                                        uint32_t* count, XrViewConfigurationView* views) {
    *count = 2;
    for (uint32_t i = 0; i < std::min(capacity, 2u); ++i) {
        views[i].recommendedImageRectWidth = views[i].recommendedImageRectHeight = 1600;
        views[i].maxImageRectWidth = views[i].maxImageRectHeight = 8192;
        views[i].recommendedSwapchainSampleCount = views[i].maxSwapchainSampleCount = 1;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockEnumerateSwapchainFormats(XrSession, uint32_t capacity, uint32_t* count, int64_t* formats) {
    *count = 3;
    if (capacity >= 3) {
        formats[0] = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        formats[1] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        formats[2] = DXGI_FORMAT_D32_FLOAT;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockCreateSwapchain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* swapchain) {
    const std::lock_guard lock(g_mutex);
    auto chain = std::make_unique<MockSwapchain>();
    chain->info = *info;
    // Wie viele echte Laufzeiten: Texturen ohne festes Format.
    CD3D11_TEXTURE2D_DESC desc(info->format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? DXGI_FORMAT_B8G8R8A8_TYPELESS
                                                                              : DXGI_FORMAT_R8G8B8A8_TYPELESS,
                               info->width, info->height, info->arraySize, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    if (info->format == DXGI_FORMAT_D32_FLOAT) {
        desc.Format = DXGI_FORMAT_R32_TYPELESS;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (info->usageFlags & XR_SWAPCHAIN_USAGE_SAMPLED_BIT && !g_depthUnreadable) desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    }
    for (int i = 0; i < 3; ++i) {
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(g_device->CreateTexture2D(&desc, nullptr, &texture))) return XR_ERROR_RUNTIME_FAILURE;
        chain->images.push_back(texture);
    }
    g_swapchains[++g_nextHandle] = std::move(chain);
    *swapchain = reinterpret_cast<XrSwapchain>(g_nextHandle);
    return XR_SUCCESS;
}
MockSwapchain* find(XrSwapchain handle) {
    const auto it = g_swapchains.find(reinterpret_cast<uint64_t>(handle));
    return it == g_swapchains.end() ? nullptr : it->second.get();
}
XrResult XRAPI_CALL mockDestroySwapchain(XrSwapchain handle) {
    const std::lock_guard lock(g_mutex);
    return g_swapchains.erase(reinterpret_cast<uint64_t>(handle)) ? XR_SUCCESS : XR_ERROR_HANDLE_INVALID;
}
XrResult XRAPI_CALL mockEnumerateSwapchainImages(XrSwapchain handle, uint32_t capacity, uint32_t* count, XrSwapchainImageBaseHeader* images) {
    const std::lock_guard lock(g_mutex);
    const MockSwapchain* chain = find(handle);
    if (!chain) return XR_ERROR_HANDLE_INVALID;
    *count = static_cast<uint32_t>(chain->images.size());
    for (uint32_t i = 0; i < std::min(capacity, *count); ++i) {
        reinterpret_cast<XrSwapchainImageD3D11KHR*>(images)[i].texture = chain->images[i].Get();
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockAcquireSwapchainImage(XrSwapchain handle, const XrSwapchainImageAcquireInfo*, uint32_t* index) {
    const std::lock_guard lock(g_mutex);
    MockSwapchain* chain = find(handle);
    if (!chain) return XR_ERROR_HANDLE_INVALID;
    RULE(chain->acquired.empty(), "Bild geholt, obwohl noch eines offen ist");
    *index = static_cast<uint32_t>(chain->next);
    chain->next = (chain->next + 1) % 3;
    chain->acquired.push_back(*index);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockWaitSwapchainImage(XrSwapchain handle, const XrSwapchainImageWaitInfo*) {
    const std::lock_guard lock(g_mutex);
    MockSwapchain* chain = find(handle);
    if (!chain || chain->acquired.empty()) return XR_ERROR_CALL_ORDER_INVALID;
    chain->waited = true;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockReleaseSwapchainImage(XrSwapchain handle, const XrSwapchainImageReleaseInfo*) {
    const std::lock_guard lock(g_mutex);
    MockSwapchain* chain = find(handle);
    if (!chain || chain->acquired.empty() || !chain->waited) {
        RULE(false, "Freigabe ohne Acquire/Wait");
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    chain->released = static_cast<int>(chain->acquired.front());
    chain->acquired.pop_front();
    chain->waited = false;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockWaitFrame(XrSession, const XrFrameWaitInfo*, XrFrameState* state) {
    const XrTime now = clockNow();
    if (g_nextDisplay > now + kFrame * 2) Sleep(static_cast<DWORD>((g_nextDisplay - now - kFrame * 2) / 1'000'000 + 1));
    const XrTime last = g_nextDisplay;
    g_nextDisplay = std::max(g_nextDisplay + kFrame, clockNow() + kFrame);
    // Nicht nach einer Pause: Nach ihr könnte auch ein echter Kopf woanders sein.
    if (!g_recenterFile.empty() && !g_recentered && g_nextDisplay - last < 2 * kFrame && GetFileAttributesA(g_recenterFile.c_str()) != INVALID_FILE_ATTRIBUTES) {
        const std::lock_guard lock(g_mutex);
        g_recentered = true;
    }
    ++g_waited;
    state->predictedDisplayTime = g_nextDisplay;
    state->predictedDisplayPeriod = kFrame;
    state->shouldRender = XR_TRUE;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockBeginFrame(XrSession, const XrFrameBeginInfo*) {
    RULE(g_begun < g_waited, "xrBeginFrame ohne xrWaitFrame");
    g_begun = g_waited;
    return XR_SUCCESS;
}

void checkImage(const XrSwapchainSubImage& sub) {
    const MockSwapchain* chain = find(sub.swapchain);
    RULE(chain, "Ebene mit ungueltiger Swapchain");
    if (!chain) return;
    RULE(chain->released >= 0, "Ebene ohne jemals freigegebenes Bild");
    RULE(chain->acquired.empty(), "Ebene, deren Bild noch nicht freigegeben ist");
    const auto& r = sub.imageRect;
    RULE(r.offset.x >= 0 && r.offset.y >= 0 && r.extent.width > 0 && r.extent.height > 0 &&
             r.offset.x + r.extent.width <= static_cast<int>(chain->info.width) &&
             r.offset.y + r.extent.height <= static_cast<int>(chain->info.height) && sub.imageArrayIndex < chain->info.arraySize,
         "Bildausschnitt ausserhalb der Swapchain");
}

XrResult XRAPI_CALL mockEndFrame(XrSession, const XrFrameEndInfo* info) {
    const std::lock_guard lock(g_mutex);
    ++g_frames;
    RULE(info->layerCount <= 16, "zu viele Ebenen: %u", info->layerCount);
    int hands = 0;
    for (uint32_t i = 0; i < info->layerCount; ++i) {
        const XrCompositionLayerBaseHeader* header = info->layers[i];
        RULE(g_spaces.count(reinterpret_cast<uint64_t>(header->space)), "Ebene mit ungueltigem Space");
        if (header->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const auto& l = *reinterpret_cast<const XrCompositionLayerProjection*>(header);
            RULE(l.viewCount == 2, "Projektionsebene mit %u Ansichten", l.viewCount);
            for (uint32_t v = 0; v < l.viewCount; ++v) {
                checkImage(l.views[v].subImage);
                for (auto* p = static_cast<const XrBaseInStructure*>(l.views[v].next); p; p = p->next) {
                    if (p->type == XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) checkImage(reinterpret_cast<const XrCompositionLayerDepthInfoKHR*>(p)->subImage);
                }
            }
        } else if (header->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            const auto& q = *reinterpret_cast<const XrCompositionLayerQuad*>(header);
            checkImage(q.subImage);
            const auto& o = q.pose.orientation;
            RULE(std::fabs(o.x * o.x + o.y * o.y + o.z * o.z + o.w * o.w - 1) < 0.01f, "Quaternion nicht normiert");
            RULE(q.size.width > 0 && q.size.height > 0, "Quad ohne Groesse");
            if (q.layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT) ++hands;
        } else {
            RULE(false, "unbekannte Ebene %d", header->type);
        }
    }
    if (hands && g_reject) return XR_ERROR_LAYER_INVALID;
    if (hands) ++g_handFrames;
    if (g_shots.count(g_frames)) {
        saveShot(*info, std::to_string(g_frames));
        print("Bild %d: %u Ebenen, %d Hand-Quads", g_frames, info->layerCount, hands);
    }
    // Wer fotografieren will, legt die Datei an. Ihr Inhalt wird Teil des Bildnamens, danach verschwindet sie.
    if (std::FILE* const wish = g_photoFile.empty() ? nullptr : std::fopen(g_photoFile.c_str(), "r")) {
        char tag[32] = {};
        const bool read = std::fscanf(wish, "%31s", tag) == 1;
        std::fclose(wish);
        if (read) {
            saveShot(*info, tag);
            std::remove(g_photoFile.c_str());
        }
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL mockConvertCounter(XrInstance, const LARGE_INTEGER* counter, XrTime* time) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    *time = static_cast<XrTime>(static_cast<double>(counter->QuadPart) * 1e9 / static_cast<double>(f.QuadPart));
    return XR_SUCCESS;
}

XrResult XRAPI_CALL mockGetInstanceProcAddr(XrInstance, const char* name, PFN_xrVoidFunction* function) {
    static const std::map<std::string, void*> table = {
#define F(n) {"xr" #n, reinterpret_cast<void*>(mock##n)}
        F(EnumerateInstanceExtensionProperties), F(CreateInstance), F(DestroyInstance), F(GetInstanceProperties), F(PollEvent),
        F(GetSystem), F(GetSystemProperties), F(CreateSession), F(DestroySession), F(BeginSession), F(EndSession),
        F(RequestExitSession), F(CreateReferenceSpace), F(DestroySpace), F(LocateSpace), F(LocateViews),
        F(EnumerateViewConfigurationViews), F(EnumerateSwapchainFormats), F(CreateSwapchain), F(DestroySwapchain),
        F(EnumerateSwapchainImages), F(AcquireSwapchainImage), F(WaitSwapchainImage), F(ReleaseSwapchainImage),
        F(WaitFrame), F(BeginFrame), F(EndFrame), F(GetInstanceProcAddr),
#undef F
        {"xrGetD3D11GraphicsRequirementsKHR", reinterpret_cast<void*>(mockGetD3D11GraphicsRequirements)},
        {"xrConvertWin32PerformanceCounterToTimeKHR", reinterpret_cast<void*>(mockConvertCounter)},
    };
    const auto it = table.find(name);
    *function = it == table.end() ? nullptr : reinterpret_cast<PFN_xrVoidFunction>(it->second);
    return *function ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
}

}  // namespace

extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo*,
                                                                                       XrNegotiateRuntimeRequest* request) {
    request->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    request->runtimeApiVersion = XR_API_VERSION_1_0;
    request->getInstanceProcAddr = mockGetInstanceProcAddr;
    return XR_SUCCESS;
}
