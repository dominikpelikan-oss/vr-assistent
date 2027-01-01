#include "app/menu_session.h"

#include <dxgi1_2.h>
#include <winrt/base.h>

#include <cstring>

#include "app/scene_renderer.h"
#include "win/hand_overlay.h"

namespace vra {
namespace {

using Clock = std::chrono::steady_clock;

std::string describe(const char* call, XrResult result) {
    switch (result) {
        case XR_ERROR_RUNTIME_UNAVAILABLE:
            return "Keine OpenXR-Laufzeit gefunden. In Pimax Play als OpenXR-Laufzeit \"Pimax OpenXR\" wählen.";
        case XR_ERROR_FORM_FACTOR_UNAVAILABLE:
            return "Brille nicht erreichbar. Läuft Pimax Play und ist die Crystal eingeschaltet?";
        case XR_ERROR_FILE_ACCESS_ERROR:
            return "Eine installierte OpenXR-Layer lässt sich nicht laden.";
        case XR_ERROR_LIMIT_REACHED:
            return "Die Brille wird gerade von einem anderen Programm benutzt.";
        default:
            return std::string("OpenXR-Fehler bei ") + call + " (" + std::to_string(result) + ")";
    }
}

}  // namespace

// Alles, was während einer VR-Sitzung existiert. Abbau in umgekehrter Reihenfolge.
struct MenuSession::Xr {
    XrApi api;
    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace local = XR_NULL_HANDLE;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    SceneRenderer scene;
    HandOverlay hands;
    Swapchain room[2];
    Swapchain panel;
    bool panelReady = false;  // Leinwand enthält mindestens ein Bild

    ~Xr() {
        hands.destroy();
        panel.destroy();
        for (Swapchain& s : room) s.destroy();
        if (local != XR_NULL_HANDLE) api.DestroySpace(local);
        if (session != XR_NULL_HANDLE) api.DestroySession(session);
        if (instance != XR_NULL_HANDLE) xrDestroyInstance(instance);
    }
};

MenuSession::MenuSession(LeapSource& leap, const HandMesh& mesh) : m_leap(leap), m_mesh(mesh) {
    m_thread = std::thread([this] { threadMain(); });
}

MenuSession::~MenuSession() {
    m_quit = true;
    m_wake.notify_all();
    m_thread.join();
}

void MenuSession::setWanted(bool wanted) {
    if (m_wanted.exchange(wanted) != wanted) m_wake.notify_all();
}

void MenuSession::setConfig(const Config& config) {
    const std::lock_guard lock(m_mutex);
    m_config = config;
}

void MenuSession::setTarget(const CaptureTarget& target) {
    const std::lock_guard lock(m_mutex);
    m_target = target;
}

MenuStatus MenuSession::status() const {
    const std::lock_guard lock(m_mutex);
    return m_status;
}

void MenuSession::setStatus(MenuStatus::State state, const std::string& message) {
    const std::lock_guard lock(m_mutex);
    if (m_status.message != message && !message.empty()) logLine("Menü: %s", message.c_str());
    m_status.state = state;
    m_status.message = message;
    if (state != MenuStatus::State::Running) m_status.visible = m_status.captureFailed = false;
}

void MenuSession::threadMain() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    while (!m_quit) {
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, [this] { return m_quit || m_wanted; });
        }
        if (m_quit) break;
        std::string error;
        try {
            error = runOnce();
        } catch (const winrt::hresult_error& e) {
            error = "Unerwarteter Fehler: " + winrt::to_string(e.message());
        } catch (const std::exception& e) {
            error = std::string("Unerwarteter Fehler: ") + e.what();
        }
        if (error.empty()) {
            setStatus(MenuStatus::State::Off, "");
            continue;
        }
        setStatus(MenuStatus::State::Waiting, error);
        std::unique_lock lock(m_mutex);
        m_wake.wait_for(lock, std::chrono::seconds(3), [this] { return m_quit || !m_wanted; });
        if (!m_wanted) m_status = {};
    }
    winrt::uninit_apartment();
}

std::string MenuSession::runOnce() {
    Xr xr;
    if (const std::string error = connect(xr); !error.empty()) return error;
    logLine("Menü: Brille übernommen");
    setStatus(MenuStatus::State::Running, "");
    const std::string error = frameLoop(xr);
    logLine("Menü: Brille freigegeben");
    return error;
}

std::string MenuSession::connect(Xr& xr) {
    uint32_t count = 0;
    XrResult result = xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr);
    if (XR_FAILED(result)) return describe("xrEnumerateInstanceExtensionProperties", result);
    std::vector<XrExtensionProperties> available(count, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, count, &count, available.data());
    std::string offered;
    for (const auto& e : available) offered += std::string(" ") + e.extensionName;
    if (std::exchange(m_offered, offered) != offered) logLine("Erweiterungen der Laufzeit:%s", offered.c_str());
    const auto supported = [&](const char* name) {
        return std::any_of(available.begin(), available.end(),
                           [&](const auto& e) { return !std::strcmp(e.extensionName, name); });
    };
    std::vector<const char*> extensions{XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    if (supported(XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME)) {
        extensions.push_back(XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME);
    }

    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(info.applicationInfo.applicationName, "VR-Assistent");
    info.applicationInfo.applicationVersion = 1;
    info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.enabledExtensionNames = extensions.data();
    result = xrCreateInstance(&info, &xr.instance);
    if (XR_FAILED(result)) {
        xr.instance = XR_NULL_HANDLE;
        return describe("xrCreateInstance", result);
    }
    if (!xr.api.load(xr.instance, xrGetInstanceProcAddr)) return "Die OpenXR-Laufzeit ist unvollständig.";

    XrInstanceProperties runtime{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_SUCCEEDED(xrGetInstanceProperties(xr.instance, &runtime))) {
        const std::lock_guard lock(m_mutex);
        m_status.runtime = runtime.runtimeName;
    }

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    result = xrGetSystem(xr.instance, &systemInfo, &xr.system);
    if (XR_FAILED(result)) return describe("xrGetSystem", result);
    XrSystemProperties system{XR_TYPE_SYSTEM_PROPERTIES};
    if (XR_SUCCEEDED(xr.api.GetSystemProperties(xr.instance, xr.system, &system))) {
        const std::lock_guard lock(m_mutex);
        m_status.headset = system.systemName;
    }

    // Die Laufzeit bestimmt, auf welcher Grafikkarte gerendert werden muss.
    PFN_xrGetD3D11GraphicsRequirementsKHR getRequirements = nullptr;
    xrGetInstanceProcAddr(xr.instance, "xrGetD3D11GraphicsRequirementsKHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&getRequirements));
    XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    result = getRequirements ? getRequirements(xr.instance, xr.system, &requirements) : XR_ERROR_FUNCTION_UNSUPPORTED;
    if (XR_FAILED(result)) return describe("xrGetD3D11GraphicsRequirementsKHR", result);

    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter, chosen;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return "Direct3D ist nicht verfügbar.";
    for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        if (!std::memcmp(&desc.AdapterLuid, &requirements.adapterLuid, sizeof(LUID))) chosen = adapter;
    }
    if (!chosen) return "Die Grafikkarte der Brille wurde nicht gefunden.";
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const HRESULT hr = D3D11CreateDevice(chosen.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                         levels, 2, D3D11_SDK_VERSION, &xr.device, nullptr, &xr.context);
    if (FAILED(hr)) return "Direct3D 11 konnte nicht gestartet werden.";
    ComPtr<ID3D10Multithread> multithread;  // die Bildschirmübertragung nutzt das Gerät mit
    if (SUCCEEDED(xr.device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);

    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    binding.device = xr.device.Get();
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding};
    sessionInfo.systemId = xr.system;
    result = xr.api.CreateSession(xr.instance, &sessionInfo, &xr.session);
    if (XR_FAILED(result)) {
        xr.session = XR_NULL_HANDLE;
        return describe("xrCreateSession", result);
    }
    XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    space.poseInReferenceSpace = toXr({});
    result = xr.api.CreateReferenceSpace(xr.session, &space, &xr.local);
    if (XR_FAILED(result)) return describe("xrCreateReferenceSpace", result);

    XrViewConfigurationView views[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    result = xr.api.EnumerateViewConfigurationViews(xr.instance, xr.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2,
                                                    &count, views);
    if (XR_FAILED(result) || count < 2) return describe("xrEnumerateViewConfigurationViews", result);
    for (int eye = 0; eye < 2; ++eye) {
        // Der Raum ist nur Kulisse, halbe Auflösung genügt.
        if (!xr.room[eye].create(xr.api, xr.session, std::max(views[eye].recommendedImageRectWidth / 2, 64u),
                                 std::max(views[eye].recommendedImageRectHeight / 2, 64u))) {
            return "Bildpuffer für die Brille konnten nicht angelegt werden.";
        }
    }
    if (!xr.scene.init(xr.device.Get())) return "Shader konnten nicht geladen werden.";
    // Ohne Hände funktioniert das Menü trotzdem, daher kein Abbruch bei Fehlern.
    xr.hands.init(xr.api, xr.instance, xr.session, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, xr.device.Get(), m_mesh);
    return {};
}

std::string MenuSession::frameLoop(Xr& xr) {
    Capture capture;
    CaptureTarget captured;
    Clock::time_point retryCapture{};
    Pose anchor;            // Kopfposition und Blickrichtung beim letzten Zentrieren
    bool place = true;
    bool running = false;   // zwischen xrBeginSession und xrEndSession
    bool leaving = false;
    Clock::time_point deadline{};
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;

    while (true) {
        if (!leaving && (m_quit || !m_wanted)) {
            leaving = true;
            // iRacing startet gerade: höchstens kurz auf das geordnete Ende warten.
            deadline = Clock::now() + std::chrono::milliseconds(700);
            if (running) xr.api.RequestExitSession(xr.session);
        }
        if (leaving && (!running || Clock::now() > deadline)) return {};

        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        while (xr.api.PollEvent(xr.instance, &event) == XR_SUCCESS) {
            if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) return "Die OpenXR-Laufzeit wurde beendet.";
            if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                state = reinterpret_cast<const XrEventDataSessionStateChanged&>(event).state;
                if (state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                    begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    const XrResult result = xr.api.BeginSession(xr.session, &begin);
                    if (XR_FAILED(result)) return describe("xrBeginSession", result);
                    running = true;
                } else if (state == XR_SESSION_STATE_FOCUSED) {
                    place = true;  // Brille (wieder) aufgesetzt: Leinwand vor den Fahrer holen
                } else if (state == XR_SESSION_STATE_STOPPING) {
                    xr.api.EndSession(xr.session);
                    running = false;
                } else if (state == XR_SESSION_STATE_EXITING) {
                    return leaving ? "" : "Die Anzeige wurde von der Brille beendet.";
                } else if (state == XR_SESSION_STATE_LOSS_PENDING) {
                    return "Verbindung zur Brille verloren.";
                }
                const std::lock_guard lock(m_mutex);
                m_status.visible = state == XR_SESSION_STATE_VISIBLE || state == XR_SESSION_STATE_FOCUSED;
            }
            event = {XR_TYPE_EVENT_DATA_BUFFER};
        }
        if (!running) {
            Sleep(10);
            continue;
        }

        XrFrameState frame{XR_TYPE_FRAME_STATE};
        XrResult result = xr.api.WaitFrame(xr.session, nullptr, &frame);
        if (XR_FAILED(result)) return describe("xrWaitFrame", result);
        result = xr.api.BeginFrame(xr.session, nullptr);
        if (XR_FAILED(result)) return describe("xrBeginFrame", result);

        Config config;
        CaptureTarget target;
        {
            const std::lock_guard lock(m_mutex);
            config = m_config;
            target = m_target;
        }

        XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
        locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locate.displayTime = frame.predictedDisplayTime;
        locate.space = xr.local;
        XrViewState viewState{XR_TYPE_VIEW_STATE};
        XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        uint32_t viewCount = 0;
        const bool located =
            XR_SUCCEEDED(xr.api.LocateViews(xr.session, &locate, &viewState, 2, &viewCount, views)) && viewCount == 2 &&
            (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT);

        std::vector<const XrCompositionLayerBaseHeader*> layers;
        XrCompositionLayerProjection room{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        XrCompositionLayerProjectionView roomViews[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                         {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
        XrCompositionLayerQuad panel{XR_TYPE_COMPOSITION_LAYER_QUAD};
        std::vector<XrCompositionLayerQuad> hands;

        if (frame.shouldRender && located) {
            // Raum
            bool roomOk = true;
            for (int eye = 0; eye < 2; ++eye) {
                ID3D11Texture2D* texture = xr.room[eye].acquire();
                if (!texture) {
                    roomOk = false;
                    break;
                }
                const XrFovf& fov = views[eye].fov;
                xr.scene.drawRoom(xr.context.Get(), fromXr(views[eye].pose),
                                  {fov.angleLeft, fov.angleRight, fov.angleUp, fov.angleDown}, texture,
                                  xr.room[eye].format(), xr.room[eye].width(), xr.room[eye].height());
                xr.room[eye].release();
                roomViews[eye].pose = views[eye].pose;
                roomViews[eye].fov = fov;
                roomViews[eye].subImage = xr.room[eye].subImage();
            }
            if (roomOk) {
                room.space = xr.local;
                room.viewCount = 2;
                room.views = roomViews;
                layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&room));
            }

            // Leinwand
            if (target != captured || capture.closed()) {
                capture.stop();
                captured = target;
                retryCapture = {};
            }
            if (captured && !capture.running() && Clock::now() > retryCapture) {
                const bool ok = capture.start(xr.device.Get(), captured);
                if (!ok) retryCapture = Clock::now() + std::chrono::seconds(2);
                const std::lock_guard lock(m_mutex);
                m_status.captureFailed = !ok;
            }
            uint32_t width = 0, height = 0;
            if (const auto image = capture.nextFrame(width, height)) {
                const float scale = std::min(1.0f, 4096.0f / static_cast<float>(std::max(width, height)));
                const auto w = std::max(static_cast<uint32_t>(width * scale), 1u);
                const auto h = std::max(static_cast<uint32_t>(height * scale), 1u);
                if (!xr.panel.valid() || xr.panel.width() != w || xr.panel.height() != h) {
                    xr.panelReady = false;
                    xr.panel.create(xr.api, xr.session, w, h);
                }
                if (ID3D11Texture2D* texture = xr.panel.acquire()) {
                    xr.scene.copyImage(xr.context.Get(), image.Get(), width, height, texture, xr.panel.format(), w, h);
                    xr.panelReady = xr.panel.release();
                }
            }
            const bool positionValid = viewState.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT;
            if ((m_recenter.exchange(false) || place) && positionValid) {
                const Vec3 forward = rotate(fromXr(views[0].pose).q, {0, 0, -1});
                anchor.p = lerp(fromXr(views[0].pose.position), fromXr(views[1].pose.position), 0.5f);
                anchor.q = axisAngle({0, 1, 0}, std::atan2(-forward.x, -forward.z));
                place = false;
            }
            if (xr.panelReady) {
                panel.space = xr.local;
                panel.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                panel.subImage = xr.panel.subImage();
                panel.pose = toXr(anchor * Pose{{}, {0, config.panel.heightM, -config.panel.distanceM}});
                panel.size = {config.panel.widthM,
                              config.panel.widthM * static_cast<float>(xr.panel.height()) / xr.panel.width()};
                layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&panel));
            }

            // Hände, mit exakt demselben Code wie später im Rennen
            xr.hands.render(xr.context.Get(), frame.predictedDisplayTime, m_leap, config, hands);
            for (const auto& quad : hands) {
                layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad));
            }
        }

        XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
        end.displayTime = frame.predictedDisplayTime;
        end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        end.layerCount = static_cast<uint32_t>(layers.size());
        end.layers = layers.data();
        result = xr.api.EndFrame(xr.session, &end);
        if (XR_FAILED(result)) return describe("xrEndFrame", result);
    }
}

}  // namespace vra
