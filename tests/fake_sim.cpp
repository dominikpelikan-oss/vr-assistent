// Attrappe von iRacing (wird als iRacingSim64DX11.exe gebaut): kleine OpenXR-Anwendung mit
// Direct3D 11. Prüft nebenbei, dass die Layer den Direct3D-Zustand des Spiels nicht verändert.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/telemetry.h"
#include "sim_scene.h"
#include "test_hands.h"
#include "win/xr_api.h"

using namespace vra;

static FILE* g_out = stdout;
static int g_failures = 0;

#define EXPECT(cond, ...)                      \
    do {                                       \
        if (!(cond)) {                         \
            std::fprintf(g_out, "FEHLER: ");   \
            std::fprintf(g_out, __VA_ARGS__);  \
            std::fputc('\n', g_out);           \
            std::fflush(g_out);                \
            ++g_failures;                      \
        }                                      \
    } while (0)

#define REQUIRE_XR(call)                                                            \
    do {                                                                            \
        const XrResult r = (call);                                                  \
        if (XR_FAILED(r)) {                                                         \
            std::fprintf(g_out, "ABBRUCH: %s = %d\n", #call, r);                    \
            std::fclose(g_out);                                                     \
            std::_Exit(2);                                                          \
        }                                                                           \
    } while (0)

// Hört wie ein Spiel auf Tastatur und Befehle. Tasten kommen auf zwei Wegen an: als Nachricht an das
// Fenster und als Rohdaten (raw input); ersetzte Tasten dürfen auf keinem davon durchrutschen.
static std::string g_messages, g_raw, g_commands;
static UINT g_broadcast = 0;
// Auftrag für den Boxenstopp, von den Befehlen verändert wie in iRacing. Anfangs ist Tanken angewählt.
static int g_services = 0x10;
static float g_fuel = 40;
static bool g_pitChanged = false;

static void pitCommand(int mode, int value) {
    constexpr int kSet[] = {0, 0x20, 0x10, 0x01, 0x02, 0x04, 0x08, 0, 0x40}, kClear[] = {0x7F, 0, 0, 0, 0, 0, 0, 0x0F, 0, 0x20, 0x40, 0x10};
    if (mode < static_cast<int>(std::size(kSet))) g_services |= kSet[mode];
    if (mode < static_cast<int>(std::size(kClear))) g_services &= ~kClear[mode];
    if (mode == 2 && value > 0) g_fuel = static_cast<float>(std::min(value, 110));
    g_pitChanged = true;
}

static LRESULT CALLBACK listen(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    const auto note = [](std::string& log, UINT key, bool down) { log += " " + std::to_string(key) + (down ? "" : "-"); };
    if (message == WM_KEYDOWN || message == WM_KEYUP) {
        if (message == WM_KEYUP || !(lparam & 1 << 30)) note(g_messages, static_cast<UINT>(wparam), message == WM_KEYDOWN);
    } else if (message == WM_INPUT) {
        RAWINPUT input{};
        UINT size = sizeof(input);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            input.header.dwType == RIM_TYPEKEYBOARD) {
            note(g_raw, input.data.keyboard.VKey, !(input.data.keyboard.Flags & RI_KEY_BREAK));
        }
    } else if (message == g_broadcast && g_broadcast) {
        g_commands += " " + std::to_string(LOWORD(wparam)) + "/" + std::to_string(HIWORD(wparam)) + "/" + std::to_string(LOWORD(lparam));
        if (LOWORD(wparam) == 9) pitCommand(HIWORD(wparam), LOWORD(lparam));
    }
    // Alt allein öffnet sonst das Systemmenü, und das hält die Attrappe an, bis jemand etwas auswählt.
    if (message == WM_SYSCOMMAND && (wparam & 0xFFF0) == SC_KEYMENU) return 0;
    return DefWindowProcW(window, message, wparam, lparam);
}

static void press(const char* key, bool down) {
    const BYTE code = static_cast<BYTE>(std::atoi(key));
    keybd_event(code, static_cast<BYTE>(MapVirtualKeyW(code, MAPVK_VK_TO_VSC)), down ? 0 : KEYEVENTF_KEYUP, 0);
}

int main(int argc, char** argv) {
    const int frames = argc > 1 ? std::atoi(argv[1]) : 90;
    if (argc > 2) g_out = std::fopen(argv[2], "w");
    if (!g_out) return 3;
    // Wie iRacing beim Laden: Die ersten Bilder kommen langsam.
    const char* loading = std::getenv("SIM_LOADING_MS");
    const int loadingFrames = 30, loadingPause = loading ? std::atoi(loading) / loadingFrames : 0;

    // Telemetrie wie iRacing: Auto aus SIM_CAR, Lenkrad etwas nach links gedreht.
    // SIM_STEER: Das Auto steht, und der Fahrer lenkt (siehe test_hands.h). SIM_STOP: Ende, sobald es diese Datei gibt.
    const bool steer = std::getenv("SIM_STEER");
    const char* stopFile = std::getenv("SIM_STOP");
    const auto drive = [steer](int gear) {
        return test::telemetry(std::getenv("SIM_CAR"), steer ? test::steeringAt(clockSeconds()) : 0.2f, true, g_services, g_fuel, gear,
                               {{"Speed", std::getenv("SIM_KERB") ? 40.0f : 0.0f}, {"TireRF_RumblePitch", std::getenv("SIM_KERB") ? 13.0f : 0.0f},
                                {"dcTractionControl", static_cast<float>(gear + 2)}, {"dcBrakeBias", 52.5f}, {"SolarAltitude", 0.5f}, {"SolarAzimuth", 1.0f}, {"YawNorth", 0.7f}, {"Skies", 1.0f}, {"Precipitation", 0.0f},
                                {"FuelLevel", 30.0f}, {"FuelLevelPct", 0.25f}},
                               "   SuitDesignStr: 3,111111,ffcc00,ffffff\n");
    };
    void* telemetry = nullptr;
    if (std::getenv("SIM_CAR")) {
        const std::vector<uint8_t> data = drive(1);
        const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                  static_cast<DWORD>(data.size()), kTelemetryMapping);
        telemetry = mapping ? MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0) : nullptr;
        EXPECT(telemetry, "Telemetrie");
        if (telemetry) std::memcpy(telemetry, data.data(), data.size());
    }
    // Wie iRacing im eigenen Takt, unabhängig von den Bildern.
    std::atomic<bool> steering = steer && telemetry;
    std::thread wheel([&] {
        while (steering) {
            const std::vector<uint8_t> data = drive(1);
            std::memcpy(telemetry, data.data(), data.size());
            Sleep(8);
        }
    });
    // SIM_LOSE: ab diesem Bild sieht der Sensor keine Hände mehr. SIM_SHIFT: ab hier mit jedem Bild hochschalten.
    const auto frameFrom = [](const char* name) { return std::getenv(name) ? std::atoi(std::getenv(name)) : 1 << 30; };
    const int lose = frameFrom("SIM_LOSE"), shift = frameFrom("SIM_SHIFT");

    // SIM_KEYS: Fenster im Vordergrund; ab Bild 60 diese Tasten nacheinander je 8 Bilder lang drücken.
    std::vector<std::string> keys;
    HWND window = nullptr;
    // SIM_LISTEN: nur das Fenster, ohne Tasten.
    if (const char* list = std::getenv("SIM_KEYS"); list || std::getenv("SIM_LISTEN")) {
        for (const char* at = list; at; at = std::strchr(at, ',')) keys.emplace_back(*at == ',' ? ++at : at);
        WNDCLASSW type{};
        type.lpfnWndProc = listen;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"iRacingAttrappe";
        RegisterClassW(&type);
        g_broadcast = RegisterWindowMessageW(L"IRSDK_BROADCASTMSG");
        window = CreateWindowW(type.lpszClassName, L"iRacing-Attrappe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 200, nullptr,
                               nullptr, type.hInstance, nullptr);
        const RAWINPUTDEVICE keyboard{1, 6, 0, window};
        EXPECT(window && RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard)), "Fenster");
    }

    // SIM_DEPTH: Cockpit zeichnen und der Laufzeit auch seine Tiefe geben.
    const bool withDepth = std::getenv("SIM_DEPTH");
    const char* extensions[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME, XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME};
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strcpy(info.applicationInfo.applicationName, "iRacing-Attrappe");
    info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    info.enabledExtensionCount = withDepth ? 2 : 1;
    info.enabledExtensionNames = extensions;
    XrInstance instance;
    REQUIRE_XR(xrCreateInstance(&info, &instance));
    XrApi api;
    EXPECT(api.load(instance, xrGetInstanceProcAddr), "Funktionen fehlen");

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system;
    REQUIRE_XR(xrGetSystem(instance, &systemInfo, &system));
    PFN_xrGetD3D11GraphicsRequirementsKHR requirements;
    REQUIRE_XR(xrGetInstanceProcAddr(instance, "xrGetD3D11GraphicsRequirementsKHR",
                                     reinterpret_cast<PFN_xrVoidFunction*>(&requirements)));
    XrGraphicsRequirementsD3D11KHR required{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    REQUIRE_XR(requirements(instance, system, &required));

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = E_FAIL;
    for (const auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    }
    if (FAILED(hr)) {
        std::fprintf(g_out, "ABBRUCH: Direct3D 0x%08lX\n", hr);
        std::fclose(g_out);
        std::_Exit(2);
    }

    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    binding.device = device.Get();
    // SIM_OTHER_GRAPHICS: Für die Layer sieht es aus wie Direct3D 12, die nachgebaute Laufzeit schaut nicht so genau hin.
    if (std::getenv("SIM_OTHER_GRAPHICS")) binding.type = XR_TYPE_GRAPHICS_BINDING_D3D12_KHR;
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding};
    sessionInfo.systemId = system;
    XrSession session;
    REQUIRE_XR(api.CreateSession(instance, &sessionInfo, &session));
    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace = toXr({});
    XrSpace space;
    REQUIRE_XR(api.CreateReferenceSpace(session, &spaceInfo, &space));
    {
        Swapchain eyes[2];
        for (Swapchain& s : eyes) EXPECT(s.create(api, session, 512, 512), "Swapchain");

        ComPtr<ID3D11Query> drawn;
        const CD3D11_QUERY_DESC query(D3D11_QUERY_EVENT);
        EXPECT(SUCCEEDED(device->CreateQuery(&query, &drawn)), "Abfrage");

        // Die Tiefe beider Augen liegt in zwei Schichten derselben Swapchain.
        test::SimScene scene;
        XrSwapchain depthChain = XR_NULL_HANDLE;
        std::vector<XrSwapchainImageD3D11KHR> depthImages;
        if (withDepth) {
            const std::string car = std::getenv("SIM_CAR") ? std::getenv("SIM_CAR") : "";
            EXPECT(scene.init(device.Get(), carFromPath(car) >= 0 ? wheelShape(carFromPath(car)) : test::roundWheel(), 512, eyes[0].format()), "Cockpit");
            XrSwapchainCreateInfo create{XR_TYPE_SWAPCHAIN_CREATE_INFO};
            create.usageFlags = XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            create.format = DXGI_FORMAT_D32_FLOAT;
            create.sampleCount = create.faceCount = create.mipCount = 1;
            create.width = create.height = 512;
            create.arraySize = 2;
            REQUIRE_XR(api.CreateSwapchain(session, &create, &depthChain));
            uint32_t images = 0;
            REQUIRE_XR(api.EnumerateSwapchainImages(depthChain, 0, &images, nullptr));
            depthImages.assign(images, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
            REQUIRE_XR(api.EnumerateSwapchainImages(depthChain, images, &images, reinterpret_cast<XrSwapchainImageBaseHeader*>(depthImages.data())));
        }

        // Auffälliger Zustand, der nach xrEndFrame unverändert sein muss.
        ComPtr<ID3D11Texture2D> own;
        ComPtr<ID3D11RenderTargetView> ownView;
        ComPtr<ID3D11Buffer> ownBuffer;
        const CD3D11_TEXTURE2D_DESC ownDesc(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 32, 1, 1, D3D11_BIND_RENDER_TARGET);
        device->CreateTexture2D(&ownDesc, nullptr, &own);
        device->CreateRenderTargetView(own.Get(), nullptr, &ownView);
        const CD3D11_BUFFER_DESC bufferDesc(256, D3D11_BIND_CONSTANT_BUFFER | 0);
        device->CreateBuffer(&bufferDesc, nullptr, &ownBuffer);

        bool running = false, done = false;
        int submitted = 0;
        while (!done) {
            XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
            while (api.PollEvent(instance, &event) == XR_SUCCESS) {
                if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                    const auto state = reinterpret_cast<const XrEventDataSessionStateChanged&>(event).state;
                    if (state == XR_SESSION_STATE_READY) {
                        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                        begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                        REQUIRE_XR(api.BeginSession(session, &begin));
                        running = true;
                    } else if (state == XR_SESSION_STATE_STOPPING) {
                        api.EndSession(session);
                        running = false;
                    } else if (state == XR_SESSION_STATE_EXITING) {
                        done = true;
                    }
                }
                event = {XR_TYPE_EVENT_DATA_BUFFER};
            }
            if (!running) {
                Sleep(5);
                continue;
            }
            XrFrameState frame{XR_TYPE_FRAME_STATE};
            REQUIRE_XR(api.WaitFrame(session, nullptr, &frame));
            REQUIRE_XR(api.BeginFrame(session, nullptr));

            // SIM_KEY: diese Taste abwechselnd 20 Bilder lang halten und loslassen.
            if (const char* key = std::getenv("SIM_KEY"); key && submitted % 20 == 0) press(key, submitted % 40 == 0);
            if (const size_t turn = static_cast<size_t>(std::max(submitted - 60, 0)) / 16; submitted >= 60 && turn < keys.size()) {
                if (submitted == 60) {
                    EXPECT(GetForegroundWindow() == window && GetFocus() == window, "Fenster ist nicht im Vordergrund");
                    g_messages.clear();
                    g_raw.clear();
                }
                if (submitted % 16 == 60 % 16) press(keys[turn].c_str(), true);
                if (submitted % 16 == (60 + 8) % 16) press(keys[turn].c_str(), false);
            }
            if (submitted == lose) SetEnvironmentVariableA("LEAP_LOST", "1");
            if (std::exchange(g_pitChanged, false) && telemetry) {
                const std::vector<uint8_t> data = drive(1);
                std::memcpy(telemetry, data.data(), data.size());
            }
            if (submitted >= shift && telemetry) {
                const std::vector<uint8_t> data = drive(2 + submitted - shift);
                std::memcpy(telemetry, data.data(), data.size());
            }
            if (window && submitted == 40) {
                // Ein Programm darf nur nach vorne, wenn es zuletzt eine Eingabe hatte.
                keybd_event(VK_MENU, 0, 0, 0);
                SetForegroundWindow(window);
                keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
                SetFocus(window);
            }
            for (MSG msg; PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&msg);

            XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
            locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            locate.displayTime = frame.predictedDisplayTime;
            locate.space = space;
            XrViewState viewState{XR_TYPE_VIEW_STATE};
            XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            uint32_t count = 0;
            REQUIRE_XR(api.LocateViews(session, &locate, &viewState, 2, &count, views));

            XrCompositionLayerProjectionView layerViews[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                              {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
            XrCompositionLayerDepthInfoKHR depthInfo[2] = {{XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR}, {XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR}};
            uint32_t depthImage = 0;
            if (withDepth) {
                REQUIRE_XR(api.AcquireSwapchainImage(depthChain, nullptr, &depthImage));
                XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wait.timeout = XR_INFINITE_DURATION;
                REQUIRE_XR(api.WaitSwapchainImage(depthChain, &wait));
            }
            const float angle = !telemetry ? 0 : steer ? test::steeringAt(clockSeconds()) : 0.2f;
            for (int i = 0; i < 2; ++i) {
                ID3D11Texture2D* texture = eyes[i].acquire();
                EXPECT(texture, "kein Bild");
                const CD3D11_RENDER_TARGET_VIEW_DESC desc(D3D11_RTV_DIMENSION_TEXTURE2D, eyes[i].format());
                ComPtr<ID3D11RenderTargetView> view;
                device->CreateRenderTargetView(texture, &desc, &view);
                const float cockpit[4] = {0.10f, 0.13f, 0.11f, 1};
                context->ClearRenderTargetView(view.Get(), cockpit);
                if (withDepth) {
                    view.Reset();
                    scene.draw(context.Get(), texture, depthImages[depthImage].texture, i, views[i].pose, views[i].fov, wheelPose(test::gameWheel(), angle));
                    auto& d = depthInfo[i];
                    d.subImage = {depthChain, {{0, 0}, {512, 512}}, static_cast<uint32_t>(i)};
                    d.minDepth = 0, d.maxDepth = 1;
                    d.nearZ = INFINITY, d.farZ = test::SimScene::kNear;  // umgekehrt, wie in vielen Spielen
                    layerViews[i].next = &d;
                }
                eyes[i].release();
                layerViews[i].pose = views[i].pose;
                layerViews[i].fov = views[i].fov;
                layerViews[i].subImage = eyes[i].subImage();
            }
            if (withDepth) EXPECT(XR_SUCCEEDED(api.ReleaseSwapchainImage(depthChain, nullptr)), "Tiefenbild zurückgeben");
            XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            projection.space = space;
            projection.viewCount = 2;
            projection.views = layerViews;
            const XrCompositionLayerBaseHeader* layers[] = {reinterpret_cast<XrCompositionLayerBaseHeader*>(&projection)};

            const D3D11_VIEWPORT viewport{3, 5, 17, 19, 0.25f, 0.75f};
            context->RSSetViewports(1, &viewport);
            context->OMSetRenderTargets(1, ownView.GetAddressOf(), nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
            context->PSSetConstantBuffers(0, 1, ownBuffer.GetAddressOf());

            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
            end.displayTime = frame.predictedDisplayTime;
            end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            end.layerCount = 1;
            end.layers = layers;
            const XrResult result = api.EndFrame(session, &end);
            EXPECT(XR_SUCCEEDED(result), "xrEndFrame = %d", result);
            EXPECT(end.layerCount == 1 && end.layers == layers, "XrFrameEndInfo des Spiels wurde verändert");

            D3D11_VIEWPORT after{};
            UINT viewports = 1;
            context->RSGetViewports(&viewports, &after);
            ComPtr<ID3D11RenderTargetView> target;
            context->OMGetRenderTargets(1, &target, nullptr);
            D3D11_PRIMITIVE_TOPOLOGY topology;
            context->IAGetPrimitiveTopology(&topology);
            ComPtr<ID3D11Buffer> buffer;
            context->PSGetConstantBuffers(0, 1, &buffer);
            EXPECT(!std::memcmp(&after, &viewport, sizeof(after)), "Viewport verändert (Bild %d)", submitted);
            EXPECT(target == ownView, "Renderziel verändert (Bild %d)", submitted);
            EXPECT(topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP, "Topologie verändert (Bild %d)", submitted);
            EXPECT(buffer == ownBuffer, "Konstantenpuffer verändert (Bild %d)", submitted);
            if (withDepth) {
                // Wie ein Spiel nicht weiter vorauseilen, als die Grafik hinterherkommt.
                context->End(drawn.Get());
                while (context->GetData(drawn.Get(), nullptr, 0, 0) == S_FALSE) Sleep(1);
            }
            if (submitted < loadingFrames) Sleep(loadingPause);
            if (stopFile && submitted % 10 == 0 && GetFileAttributesA(stopFile) != INVALID_FILE_ATTRIBUTES) submitted = frames - 1;
            if (++submitted == frames) REQUIRE_XR(api.RequestExitSession(session));
        }
        if (depthChain != XR_NULL_HANDLE) EXPECT(XR_SUCCEEDED(api.DestroySwapchain(depthChain)), "Tiefenbild freigeben");
        std::fprintf(g_out, "Bilder: %d\n", submitted);
        if (window) {
            std::fprintf(g_out, "Nachrichten:%s\nRohdaten:%s\nBefehle:%s\n", g_messages.c_str(), g_raw.c_str(), g_commands.c_str());
        }
    }
    steering = false;
    wheel.join();
    api.DestroySpace(space);
    EXPECT(XR_SUCCEEDED(api.DestroySession(session)), "xrDestroySession");
    EXPECT(XR_SUCCEEDED(xrDestroyInstance(instance)), "xrDestroyInstance");
    std::fprintf(g_out, g_failures ? "%d Fehler\n" : "OK\n", g_failures);
    std::fclose(g_out);
    return g_failures ? 1 : 0;
}
