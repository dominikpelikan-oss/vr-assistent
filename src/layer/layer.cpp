// OpenXR-API-Layer: zeichnet im Rennen die Hände und auf Wunsch das Nummernpad als Buttonbox über
// das Bild von iRacing.
//
// Die Layer benutzt ausschließlich den offiziellen OpenXR-Mechanismus. Sie hängt in xrEndFrame
// zusätzliche Bildebenen an und verändert keinerlei Daten des Spiels. Auto und Lenkwinkel liest
// sie aus der offiziellen Telemetrie. In allen anderen Programmen reicht sie jeden Aufruf
// unverändert durch.

#include <openxr/openxr_loader_negotiation.h>

#include <condition_variable>
#include <future>
#include <cstring>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>

#include "win/hand_overlay.h"
#include "win/layer_info.h"
#include "win/pad_input.h"
#include "win/pad_overlay.h"
#include "win/telemetry_source.h"

namespace vra {
namespace {

struct Instance {
    XrInstance handle = XR_NULL_HANDLE;
    bool active = false;  // nur in iRacing
    XrApi next;
};

LayerStatus* g_status = nullptr;

void publish(LayerState state) {
    if (g_status) g_status->state = static_cast<int32_t>(state);
}

// Kein C++-Fehler darf in das Spiel durchschlagen.
template <class Fn>
bool guarded(const char* where, Fn&& fn) {
    try {
        fn();
        return true;
    } catch (const std::exception& e) {
        logLine("%s: %s", where, e.what());
    } catch (...) {
        logLine("%s: unbekannter Fehler", where);
    }
    return false;
}

// Alles, was an einer VR-Sitzung hängt.
class Session {
public:
    Session(std::shared_ptr<Instance> instance, XrSession session, ID3D11Device* device, uint32_t maxLayers)
        : m_instance(std::move(instance)), m_session(session), m_maxLayers(maxLayers) {
        m_device = device;
        device->GetImmediateContext(&m_context);
        createContextState();
        m_config = std::make_shared<Config>(loadConfig());
        m_leap.setMountType(m_config->mount.type);
        m_leap.start();
        // Handmodell berechnen und Einstellungen beobachten: beides abseits des Spieltakts.
        m_worker = std::thread([this] { work(); });
    }

    ~Session() {
        {
            const std::lock_guard lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        m_worker.join();
        m_leap.stop();
        if (m_overlayReady) withOwnState([this] {
            m_pad.destroy();
            m_overlay.destroy();
        });
    }

    void setViewType(XrViewConfigurationType type) { m_viewType = type; }
    const XrApi& next() const { return m_instance->next; }
    XrInstance instance() const { return m_instance->handle; }

    XrResult endFrame(const XrFrameEndInfo* info) {
        m_quads.clear();
        if (m_contextState && !m_disabled && info && info->layerCount > 0) {
            withOwnState([&] {
                if (guarded("Hände", [&] { render(*info); })) return;
                m_quads.clear();
                m_disabled = true;
                publish(LayerState::Failed);
            });
        }
        if (m_quads.empty() || info->layerCount + m_quads.size() > m_maxLayers) {
            return next().EndFrame(m_session, info);
        }

        m_layers.assign(info->layers, info->layers + info->layerCount);
        for (const auto& quad : m_quads) {
            m_layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad));
        }
        XrFrameEndInfo extended = *info;
        extended.layerCount = static_cast<uint32_t>(m_layers.size());
        extended.layers = m_layers.data();
        const XrResult result = next().EndFrame(m_session, &extended);
        if (XR_SUCCEEDED(result) || result == XR_ERROR_SESSION_LOST || result == XR_ERROR_INSTANCE_LOST) return result;

        // Lehnt die Laufzeit unsere Ebenen ab, bekommt sie das unveränderte Bild des Spiels.
        logLine("xrEndFrame mit Händen abgelehnt (%d), Hände werden abgeschaltet", result);
        m_disabled = true;
        publish(LayerState::Failed);
        return next().EndFrame(m_session, info);
    }

private:
    void createContextState() {
        ComPtr<ID3D11Device1> device1;
        if (FAILED(m_device.As(&device1)) || FAILED(m_context.As(&m_context1))) return;
        const D3D_FEATURE_LEVEL level = m_device->GetFeatureLevel();
        const UINT flags = (m_device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                               ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        const HRESULT hr = device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION,
                                                             __uuidof(ID3D11Device1), nullptr, &m_contextState);
        if (FAILED(hr)) logLine("CreateDeviceContextState: 0x%08lX", hr);
    }

    // Führt fn mit eigenem Direct3D-Zustand aus, damit der des Spiels unangetastet bleibt.
    template <class Fn>
    void withOwnState(Fn&& fn) {
        ComPtr<ID3DDeviceContextState> gameState;
        m_context1->SwapDeviceContextState(m_contextState.Get(), &gameState);
        fn();
        m_context1->SwapDeviceContextState(gameState.Get(), nullptr);
    }

    void render(const XrFrameEndInfo& info) {
        std::shared_ptr<const Config> current;
        std::shared_ptr<const PadImage> padImage;
        {
            const std::lock_guard lock(m_mutex);
            if (!m_mesh) return;
            current = m_config;
            padImage = m_padImage;
        }
        const Config& config = *current;
        if (!m_overlayReady) {
            if (!m_overlay.init(next(), m_instance->handle, m_session, m_viewType, m_device.Get(), *m_mesh)) {
                m_disabled = true;
                publish(LayerState::Failed);
                return;
            }
            m_overlayReady = true;
            publish(LayerState::Running);
            logLine("Hände bereit (View-Konfiguration %d)", m_viewType);
        }
        const CarState car = m_telemetry.read();
        WheelInput wheel{car.driving ? car.car : -1, car.steering, car.gear};
        for (uint32_t i = 0; i < info.layerCount && wheel.space == XR_NULL_HANDLE; ++i) {
            if (info.layers[i] && info.layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) wheel.space = info.layers[i]->space;
        }
        // Das Pad kommt zuerst, damit die Hände davor zu sehen sind.
        const Pose game = config.pad.enabled ? m_overlay.gamePose(info.displayTime, wheel.space) : Pose{};
        const uint32_t keys = !config.pad.enabled ? 0
                              : config.pad.align ? pressedPadKeys()
                                                 : pressedPadKeys(config.pad, g_status ? g_status->padPressed : 0);
        if (config.pad.enabled) {
            m_pad.render(next(), m_session, m_device.Get(), m_context.Get(), m_overlay.space(), game * padPose(config.pad.place),
                         config.pad.place.sizePercent * 0.01f, padImage, keys, m_quads);
        }
        m_overlay.render(m_context.Get(), info.displayTime, m_leap, config, m_quads, wheel);
        if (config.pad.align) reportTaps(config.pad.place, game, keys & ~m_padKeys);
        m_padKeys = keys;
        if (m_overlay.failed()) {
            m_disabled = true;
            publish(LayerState::Failed);
        }
        if (g_status) {
            g_status->visibleHands = m_overlay.visibleHands();
            g_status->leapState = static_cast<int32_t>(m_leap.state());
            g_status->car = wheel.car;
        }
    }

    // Beim Ausrichten erfährt das Programm, wo der Finger war, als eine Zifferntaste gedrückt wurde.
    void reportTaps(const PadPlacement& place, const Pose& game, uint32_t pressed) {
        if (!g_status || !pressed || (GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000) return;
        for (int key = 0; key < kPadEnter; ++key) {
            if (!(pressed >> key & 1)) continue;
            const auto tip = m_overlay.pointingFinger(transform(game, padKeyPoint(place, key)));
            if (!tip) continue;
            const Vec3 p = transform(inverse(game), *tip);
            g_status->taps[g_status->tapCount % kLayerTaps] = {key, p.x, p.y, p.z};
            MemoryBarrier();
            g_status->tapCount = g_status->tapCount + 1;
        }
    }

    void work() {
        auto shaders = std::async(std::launch::async, HandRenderer::prepare);
        auto mesh = std::make_unique<HandMesh>(buildHandMesh());
        shaders.get();  // erst danach gilt das Modell als fertig, siehe render()
        m_telemetry.refresh();
        uint64_t stamp = configTimestamp();
        auto padImage = std::make_shared<const PadImage>(drawPad(m_config->pad));
        std::unique_lock lock(m_mutex);
        m_mesh = std::move(mesh);
        m_padImage = padImage;
        int ticks = 0;
        // Beim Ausrichten sollen Änderungen sofort zu sehen sein.
        const auto aligning = [this] { return m_config->wheel.outline || m_config->pad.align; };
        while (!m_wake.wait_for(lock, std::chrono::milliseconds(aligning() ? 50 : 500), [this] { return m_stop; })) {
            const int wait = aligning() ? 10 : 1;
            const std::shared_ptr<const Config> old = m_config;
            lock.unlock();
            if (++ticks % wait == 0) m_telemetry.refresh();
            const uint64_t current = configTimestamp();
            std::shared_ptr<const Config> config = old;
            if (current != stamp) {
                config = std::make_shared<const Config>(loadConfig());
                stamp = current;
                m_leap.setMountType(config->mount.type);
                if (!samePadImage(config->pad, old->pad)) padImage = std::make_shared<const PadImage>(drawPad(config->pad));
            }
            lock.lock();
            m_config = config;
            m_padImage = padImage;
        }
    }

    std::shared_ptr<Instance> m_instance;
    XrSession m_session;
    uint32_t m_maxLayers;
    XrViewConfigurationType m_viewType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<ID3D11DeviceContext1> m_context1;
    ComPtr<ID3DDeviceContextState> m_contextState;

    LeapSource m_leap;
    TelemetrySource m_telemetry;
    HandOverlay m_overlay;
    PadOverlay m_pad;
    uint32_t m_padKeys = 0;
    bool m_overlayReady = false;
    bool m_disabled = false;
    std::vector<XrCompositionLayerQuad> m_quads;
    std::vector<const XrCompositionLayerBaseHeader*> m_layers;

    std::thread m_worker;
    std::mutex m_mutex;  // schützt m_stop, m_config, m_mesh, m_padImage
    std::condition_variable m_wake;
    bool m_stop = false;
    std::shared_ptr<const Config> m_config;
    std::unique_ptr<HandMesh> m_mesh;
    std::shared_ptr<const PadImage> m_padImage;
};

// ---------------------------------------------------------------------------------------------
// Verwaltung der Handles

std::shared_mutex g_mutex;
// Absichtlich nie freigegeben: Beendet sich das Spiel ohne Aufräumen, ist die Laufzeit beim
// Abbau statischer Objekte womöglich schon entladen.
auto& g_instances = *new std::unordered_map<XrInstance, std::shared_ptr<Instance>>;
auto& g_sessions = *new std::unordered_map<XrSession, std::shared_ptr<Session>>;

std::shared_ptr<Instance> findInstance(XrInstance handle) {
    const std::shared_lock lock(g_mutex);
    const auto it = g_instances.find(handle);
    return it == g_instances.end() ? nullptr : it->second;
}

std::shared_ptr<Session> findSession(XrSession handle) {
    const std::shared_lock lock(g_mutex);
    const auto it = g_sessions.find(handle);
    return it == g_sessions.end() ? nullptr : it->second;
}

bool isSimulation() {
    static const bool result = [] {
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        const wchar_t* slash = wcsrchr(path, L'\\');
        return _wcsnicmp(slash ? slash + 1 : path, kSimPrefix, wcslen(kSimPrefix)) == 0;
    }();
    return result;
}

void openStatus() {
    static HANDLE mapping = nullptr;
    if (mapping) return;
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(LayerStatus),
                                 kLayerStatusMapping);
    if (!mapping) return;
    g_status = static_cast<LayerStatus*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LayerStatus)));
    if (!g_status) return;
    g_status->version = kLayerStatusVersion;
    g_status->processId = GetCurrentProcessId();
    g_status->leapState = 0;
    g_status->visibleHands = 0;
    g_status->car = -1;
    g_status->tapCount = 0;
    g_status->padPressed = 0;
    publish(LayerState::Loaded);
}

// ---------------------------------------------------------------------------------------------
// Abgefangene OpenXR-Funktionen

XrResult XRAPI_CALL layerDestroyInstance(XrInstance handle) {
    const auto instance = findInstance(handle);
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    std::vector<std::shared_ptr<Session>> orphans;  // Sitzungen, die das Spiel nicht selbst beendet hat
    {
        const std::unique_lock lock(g_mutex);
        g_instances.erase(handle);
        for (auto it = g_sessions.begin(); it != g_sessions.end();) {
            if (it->second->instance() == handle) {
                orphans.push_back(std::move(it->second));
                it = g_sessions.erase(it);
            } else {
                ++it;
            }
        }
    }
    orphans.clear();
    return instance->next.DestroyInstance(handle);
}

XrResult XRAPI_CALL layerCreateSession(XrInstance handle, const XrSessionCreateInfo* info, XrSession* session) {
    const auto instance = findInstance(handle);
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    const XrResult result = instance->next.CreateSession(handle, info, session);
    if (XR_FAILED(result) || !info) return result;

    ID3D11Device* device = nullptr;
    for (auto* p = static_cast<const XrBaseInStructure*>(info->next); p; p = p->next) {
        if (p->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
            device = reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(p)->device;
        }
    }
    if (!device) {
        logLine("Sitzung ohne Direct3D 11, Hände nicht möglich");
        publish(LayerState::UnsupportedGraphics);
        return result;
    }
    uint32_t maxLayers = XR_MIN_COMPOSITION_LAYERS_SUPPORTED;
    XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
    if (XR_SUCCEEDED(instance->next.GetSystemProperties(handle, info->systemId, &properties))) {
        maxLayers = std::max(maxLayers, properties.graphicsProperties.maxLayerCount);
    }
    logLine("Sitzung erstellt (%s, bis zu %u Ebenen)", properties.systemName, maxLayers);
    guarded("Sitzung", [&] {
        auto created = std::make_shared<Session>(instance, *session, device, maxLayers);
        const std::unique_lock lock(g_mutex);
        g_sessions[*session] = std::move(created);
    });
    return result;
}

XrResult XRAPI_CALL layerDestroySession(XrSession handle) {
    auto session = findSession(handle);
    if (!session) return XR_ERROR_HANDLE_INVALID;
    const PFN_xrDestroySession next = session->next().DestroySession;
    {
        const std::unique_lock lock(g_mutex);
        g_sessions.erase(handle);
    }
    session.reset();  // gibt unsere Swapchains frei, solange die Sitzung noch existiert
    logLine("Sitzung beendet");
    publish(LayerState::Loaded);
    return next(handle);
}

XrResult XRAPI_CALL layerBeginSession(XrSession handle, const XrSessionBeginInfo* info) {
    const auto session = findSession(handle);
    if (!session) return XR_ERROR_HANDLE_INVALID;
    if (info) session->setViewType(info->primaryViewConfigurationType);
    return session->next().BeginSession(handle, info);
}

XrResult XRAPI_CALL layerEndFrame(XrSession handle, const XrFrameEndInfo* info) {
    const auto session = findSession(handle);
    if (!session) return XR_ERROR_HANDLE_INVALID;
    return session->endFrame(info);
}

XrResult XRAPI_CALL layerGetInstanceProcAddr(XrInstance handle, const char* name, PFN_xrVoidFunction* function) {
    const auto instance = findInstance(handle);
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    const XrResult result = instance->next.GetInstanceProcAddr(handle, name, function);
    if (XR_FAILED(result) || !instance->active) return result;

    static const struct { const char* name; PFN_xrVoidFunction function; } kHooks[] = {
        {"xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction>(layerDestroyInstance)},
        {"xrCreateSession", reinterpret_cast<PFN_xrVoidFunction>(layerCreateSession)},
        {"xrDestroySession", reinterpret_cast<PFN_xrVoidFunction>(layerDestroySession)},
        {"xrBeginSession", reinterpret_cast<PFN_xrVoidFunction>(layerBeginSession)},
        {"xrEndFrame", reinterpret_cast<PFN_xrVoidFunction>(layerEndFrame)},
    };
    for (const auto& hook : kHooks) {
        if (std::strcmp(name, hook.name) == 0) *function = hook.function;
    }
    return result;
}

XrResult XRAPI_CALL layerCreateInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layerInfo,
                                        XrInstance* handle) {
    if (!info || !layerInfo || !layerInfo->nextInfo || !handle) return XR_ERROR_INITIALIZATION_FAILED;
    const XrApiLayerNextInfo* nextInfo = layerInfo->nextInfo;
    XrApiLayerCreateInfo nextLayerInfo = *layerInfo;
    nextLayerInfo.nextInfo = nextInfo->next;

    XrResult result = XR_ERROR_EXTENSION_NOT_PRESENT;
    const bool simulation = isSimulation();
    if (simulation) {
        // Für die Umrechnung "Uhrzeit -> OpenXR-Zeit"; geht zur Not auch ohne.
        std::vector<const char*> extensions(info->enabledExtensionNames,
                                            info->enabledExtensionNames + info->enabledExtensionCount);
        const char* wanted = XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME;
        if (std::none_of(extensions.begin(), extensions.end(), [&](const char* e) { return !std::strcmp(e, wanted); })) {
            extensions.push_back(wanted);
        }
        XrInstanceCreateInfo extended = *info;
        extended.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        extended.enabledExtensionNames = extensions.data();
        result = nextInfo->nextCreateApiLayerInstance(&extended, &nextLayerInfo, handle);
    }
    if (result == XR_ERROR_EXTENSION_NOT_PRESENT) {
        result = nextInfo->nextCreateApiLayerInstance(info, &nextLayerInfo, handle);
    }
    if (XR_FAILED(result)) return result;

    auto instance = std::make_shared<Instance>();
    instance->handle = *handle;
    instance->next.GetInstanceProcAddr = nextInfo->nextGetInstanceProcAddr;
    if (simulation) {
        openLog(L"layer.log");
        openStatus();
        logLine("Layer " VRA_VERSION " geladen in \"%s\"", info->applicationInfo.applicationName);
        instance->active = instance->next.load(*handle, nextInfo->nextGetInstanceProcAddr);
        if (!instance->active) publish(LayerState::Failed);
    }
    const std::unique_lock lock(g_mutex);
    g_instances[*handle] = std::move(instance);
    return result;
}

}  // namespace
}  // namespace vra

// Einziger Einstiegspunkt, wird vom OpenXR-Loader aufgerufen.
extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo* loaderInfo, const char* layerName, XrNegotiateApiLayerRequest* request) {
    if (!loaderInfo || !request || loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
        loaderInfo->structSize != sizeof(XrNegotiateLoaderInfo) ||
        request->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST ||
        request->structSize != sizeof(XrNegotiateApiLayerRequest) ||
        loaderInfo->minInterfaceVersion > XR_CURRENT_LOADER_API_LAYER_VERSION ||
        loaderInfo->maxInterfaceVersion < XR_CURRENT_LOADER_API_LAYER_VERSION ||
        (layerName && std::strcmp(layerName, vra::kLayerName) != 0)) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    request->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    request->layerApiVersion = XR_API_VERSION_1_0;
    request->getInstanceProcAddr = vra::layerGetInstanceProcAddr;
    request->createApiLayerInstance = vra::layerCreateInstance;
    return XR_SUCCESS;
}
