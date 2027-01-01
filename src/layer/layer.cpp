// OpenXR-API-Layer: zeichnet im Rennen die Hände und auf Wunsch das Nummernpad als Buttonbox über
// das Bild von iRacing.
//
// Die Layer benutzt ausschließlich den offiziellen OpenXR-Mechanismus. Sie hängt in xrEndFrame
// zusätzliche Bildebenen an und verändert keinerlei Daten des Spiels. Auto und Lenkwinkel liest
// sie aus der offiziellen Telemetrie. In allen anderen Programmen reicht sie jeden Aufruf
// unverändert durch.

#include <openxr/openxr_loader_negotiation.h>

#include <atomic>
#include <condition_variable>
#include <future>
#include <cstring>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>

#include "core/road_shake.h"
#include "layer/drive_report.h"
#include "win/game_depth.h"
#include "win/hand_overlay.h"
#include "win/hint_image.h"
#include "win/layer_info.h"
#include "win/pad_input.h"
#include "win/pad_overlay.h"
#include "win/telemetry_source.h"

namespace vra {
namespace {

struct Instance {
    XrInstance handle = XR_NULL_HANDLE;
    bool active = false;  // nur in iRacing
    bool careful = false;  // siehe LayerMode
    XrApi next;
    PFN_xrGetSystem getSystem = nullptr;
    std::string description;  // für das Protokoll der Fahrt
};

LayerStatus* g_status = nullptr;
LayerDepth* g_depth = nullptr;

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
    Session(std::shared_ptr<Instance> instance, XrSession session, XrSystemId system, ID3D11Device* device, uint32_t maxLayers)
        : m_instance(std::move(instance)), m_session(session), m_system(system), m_maxLayers(maxLayers) {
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
            m_hint.destroy();
            m_pad.destroy();
            m_overlay.destroy();
        });
    }

    void setViewType(XrViewConfigurationType type) {
        m_viewType = type;
        note(describeViews(next(), m_instance->handle, m_system, type));
    }
    void swapchainCreated(XrSwapchain handle, const XrSwapchainCreateInfo& info) {
        const std::lock_guard lock(m_mutex);
        m_gameImages[handle] = info;
        m_gameImages[handle].next = nullptr;
        if (!m_instance->careful) m_depth.created(handle, info);
    }
    GameDepth& depth() { return m_depth; }
    void swapchainDestroyed(XrSwapchain handle) {
        m_depth.destroyed(next(), handle);
        const std::lock_guard lock(m_mutex);
        m_gameImages.erase(handle);
    }
    const XrApi& next() const { return m_instance->next; }
    XrInstance instance() const { return m_instance->handle; }

    XrResult endFrame(const XrFrameEndInfo* info) {
        const double begin = clockSeconds();
        m_quads.clear();
        if (m_contextState && !m_disabled && info && info->layerCount > 0) {
            withOwnState([&] {
                if (guarded("Hände", [&] { render(*info); })) return;
                m_quads.clear();
                m_disabled = true;
                publish(LayerState::Failed);
            });
        }
        m_depth.releaseHeld(next());
        m_ownSeconds += clockSeconds() - begin;
        ++m_frames;
        if (m_quads.empty() || info->layerCount + m_quads.size() > m_maxLayers) {
            const XrResult result = next().EndFrame(m_session, info);
            noteResult(result, 0);
            return result;
        }

        m_layers.assign(info->layers, info->layers + info->layerCount);
        for (const auto& quad : m_quads) {
            m_layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad));
        }
        XrFrameEndInfo extended = *info;
        extended.layerCount = static_cast<uint32_t>(m_layers.size());
        extended.layers = m_layers.data();
        const XrResult result = next().EndFrame(m_session, &extended);
        noteResult(result, m_quads.size());
        if (XR_SUCCEEDED(result) || result == XR_ERROR_SESSION_LOST || result == XR_ERROR_INSTANCE_LOST) return result;

        // Lehnt die Laufzeit unsere Ebenen ab, bekommt sie das unveränderte Bild des Spiels.
        logLine("xrEndFrame mit Händen abgelehnt (%d), Hände werden abgeschaltet", result);
        m_disabled = true;
        publish(LayerState::Failed);
        return next().EndFrame(m_session, info);
    }

private:
    // Hält fest, ob überhaupt Bilder ankommen und ob die Laufzeit sie annimmt.
    void noteResult(XrResult result, size_t added) {
        const bool first = m_frameResults == 0, hands = added && !m_loggedHands;
        if ((!first && !hands && result == m_lastResult) || m_frameResults >= 40) return;
        ++m_frameResults;
        m_lastResult = result;
        m_loggedHands |= added > 0;
        logLine("%s, %zu eigene Ebenen: xrEndFrame = %d", first ? "Erstes Bild des Spiels" : hands ? "Erstes Bild mit Händen oder Buttonbox" : "Bild", added, result);
    }

    // Merkt Text für das Protokoll vor. Geschrieben wird er abseits des Bildtakts.
    void note(std::string text) {
        const std::lock_guard lock(m_mutex);
        if (m_notes.size() < 200) m_notes.push_back(std::move(text));
    }

    // Woraus sich das Bild des Spiels zusammensetzt. Kommt nur ins Protokoll, wenn sich etwas ändert.
    void describeFrame(const XrFrameEndInfo& info) {
        uint64_t mark = 14695981039346656037u;
        const auto mix = [&mark](uint64_t v) { mark = (mark ^ v) * 1099511628211u; };
        for (uint32_t i = 0; i < info.layerCount; ++i) {
            const auto* header = info.layers[i];
            if (!header) continue;
            mix(static_cast<uint64_t>(header->type));
            if (header->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) continue;
            const auto& l = *reinterpret_cast<const XrCompositionLayerProjection*>(header);
            for (uint32_t v = 0; v < l.viewCount; ++v) {
                mix(static_cast<uint64_t>(l.views[v].subImage.imageRect.extent.width) << 32 | static_cast<uint32_t>(l.views[v].subImage.imageRect.extent.height));
                for (auto* p = static_cast<const XrBaseInStructure*>(l.views[v].next); p; p = p->next) mix(static_cast<uint64_t>(p->type));
            }
        }
        if (mark == m_frameMark || m_frameKinds >= 20) return;
        m_frameMark = mark;
        ++m_frameKinds;
        std::string out = formatted("Bild des Spiels: %u Ebenen\n", info.layerCount);
        const std::lock_guard lock(m_mutex);
        const auto image = [this](XrSwapchain handle) {
            const auto it = m_gameImages.find(handle);
            return it == m_gameImages.end() ? std::string("unbekannt") : describeSwapchain(it->second);
        };
        for (uint32_t i = 0; i < info.layerCount; ++i) {
            const auto* header = info.layers[i];
            if (!header) continue;
            out += formatted("  Ebene %u: Typ %d\n", i, header->type);
            if (header->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) continue;
            const auto& l = *reinterpret_cast<const XrCompositionLayerProjection*>(header);
            for (uint32_t v = 0; v < l.viewCount; ++v) {
                const auto& view = l.views[v];
                const auto& r = view.subImage.imageRect;
                out += formatted("    Ansicht %u: Ausschnitt %d,%d %dx%d Schicht %u, Winkel %.1f %.1f %.1f %.1f, Textur ", v, r.offset.x, r.offset.y,
                                 r.extent.width, r.extent.height, view.subImage.imageArrayIndex, view.fov.angleLeft * 180 / kPi,
                                 view.fov.angleRight * 180 / kPi, view.fov.angleUp * 180 / kPi, view.fov.angleDown * 180 / kPi) +
                       image(view.subImage.swapchain) + "\n";
                for (auto* p = static_cast<const XrBaseInStructure*>(view.next); p; p = p->next) {
                    if (p->type != XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) {
                        out += formatted("      Zusatz Typ %d\n", p->type);
                        continue;
                    }
                    const auto& d = *reinterpret_cast<const XrCompositionLayerDepthInfoKHR*>(p);
                    out += formatted("      Tiefe: %g bis %g, Ebenen %g bis %g m, Ausschnitt %d,%d %dx%d Schicht %u, Textur ", d.minDepth, d.maxDepth, d.nearZ,
                                     d.farZ, d.subImage.imageRect.offset.x, d.subImage.imageRect.offset.y, d.subImage.imageRect.extent.width,
                                     d.subImage.imageRect.extent.height, d.subImage.imageArrayIndex) +
                           image(d.subImage.swapchain) + "\n";
                }
            }
        }
        m_notes.push_back(std::move(out));
    }

    // Eine Zeile je Sekunde.
    void describeSecond(const CarState& car) {
        const double now = clockSeconds();
        if (now - m_secondBegin < 1) return;
        const float seconds = static_cast<float>(now - m_secondBegin);
        m_secondBegin = now;
        const Pose& head = m_overlay.head();
        const Vec3 view = rotate(head.q, {0, 0, -1}), shift = m_overlay.correction().p;
        const SceneState& s = car.scene;
        note(formatted("%9.1f s | %3.0f Bilder/s, Layer %4.0f us | Auto %s%s %5.1f m/s Lenkung %+6.3f Gang %d | Sonne %+.3f %.3f Kurs %.3f Himmel %d Regen %.2f | "
                       "Sensor %d Haende %d, %d Pixel %.2f ms | Tiefe %d | Kerb %.0f Hz Stoss %.1f | Kopf %+.3f %+.3f %+.3f Blick %+.2f %+.2f | Verschiebung %+.3f %+.3f %+.3f",
                       now, static_cast<float>(m_frames) / seconds, m_ownSeconds * 1e6 / std::max(m_frames, 1), car.car.c_str(), car.driving ? "" : " (aus)", car.speed,
                       car.steering, car.gear, s.sunAltitude, s.sunAzimuth, s.heading, s.skies, s.rain, static_cast<int>(m_leap.state()),
                       m_overlay.visibleHands(), m_overlay.resolution(), m_overlay.gpuMs(), static_cast<int>(m_depth.state()), car.rumbleHz, car.accel.y, head.p.x, head.p.y, head.p.z, std::atan2(view.x, -view.z), view.y, shift.x, shift.y, shift.z));
        m_frames = 0;
        m_ownSeconds = 0;
    }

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
        std::shared_ptr<const PadImage> padImage, hintImage;
        {
            const std::lock_guard lock(m_mutex);
            if (!m_mesh) return;
            current = m_config;
            padImage = m_padImage;
            hintImage = m_hintImage;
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
        const double now = clockSeconds();
        const float dt = clampf(static_cast<float>(now - m_lastRender), 0, 0.1f);
        m_lastRender = now;
        WheelInput wheel;
        wheel.car = car.driving ? config.wheel.indexOf(car.car) : -1;
        wheel.driving = car.driving;
        wheel.steering = config.wheel.steeringReversed ? -car.steering : car.steering;
        wheel.gear = car.gear;
        wheel.suitColor = car.suitColor;
        wheel.suit = car.suit;
        wheel.shake = m_shake.update(car, dt);
        if (config.hands.gameLight) wheel.light = m_sun.update(car, config.wheel.steeringReversed, dt);
        for (uint32_t i = 0; i < info.layerCount && wheel.space == XR_NULL_HANDLE; ++i) {
            if (info.layers[i] && info.layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) wheel.space = info.layers[i]->space;
        }
        // Das Pad kommt zuerst, damit die Hände davor zu sehen sind.
        const Pose place = m_overlay.gamePose(info.displayTime, wheel.space);
        const Pose game = place * m_overlay.correction();
        const uint32_t keys = !config.pad.enabled ? 0
                              : config.pad.align ? pressedPadKeys()
                                                 : pressedPadKeys(config.pad, g_status ? g_status->padPressed : 0);
        if (config.pad.enabled) {
            const ShadowPanel panel{game * padPose(config.pad.place), kPadWidth * 1e-5f * config.pad.place.sizePercent,
                                    kPadHeight * 1e-5f * config.pad.place.sizePercent};
            m_pad.render(next(), m_session, m_device.Get(), m_context.Get(), m_overlay.space(), panel.pose, panel.width, panel.height, padImage, keys, m_quads);
            wheel.panel = panel;
        }
        constexpr uint32_t kMostLayers = 9;  // Buttonbox, Umriss, Hände, Anleitung, dazu die Schatten
        wheel.shadows = info.layerCount + kMostLayers <= m_maxLayers;
        if (const auto space = m_overlay.spacePose(info.displayTime, wheel.space); space && !m_instance->careful) {
            m_depth.update(next(), m_device.Get(), m_context.Get(), info, *space);
            shareDepth(car, place, now);
            wheel.depth = &m_depth;
        }
        const int reached = m_reach.update(keys, dt);
        if (reached >= 0 && config.pad.enabled && config.pad.reach && !config.pad.align) {
            const Pose pad = game * padPose(config.pad.place);
            const Vec3 out = rotate(pad.q, {0, 0, 1});
            wheel.press = KeyPress{reached, transform(game, padKeyPoint(config.pad.place, reached)) + out * kFingerDepth, out, rotate(pad.q, {0, 1, 0}),
                                   (keys >> reached & 1) != 0};
        }
        m_overlay.render(m_context.Get(), info.displayTime, m_leap, config, m_quads, wheel);
        if (config.pad.align) reportTaps(config.pad.place, game, keys & ~m_padKeys);
        m_padKeys = keys;
        if (hintImage) {
            m_hint.render(next(), m_session, m_device.Get(), m_context.Get(), m_overlay.space(), place * Pose{{}, {0, 0.06f, -0.95f}}, kHintWidth,
                          kHintHeight, hintImage, 0, m_quads);
        }
        reportSample(car);
        if (config.report) {
            describeFrame(info);
            describeSecond(car);
        }
        if (m_overlay.failed()) {
            m_disabled = true;
            publish(LayerState::Failed);
        }
        if (g_status) {
            g_status->visibleHands = m_overlay.visibleHands();
            g_status->leapState = static_cast<int32_t>(m_leap.state());
            g_status->depth = static_cast<int32_t>(m_depth.state());
            strncpy_s(g_status->car, car.driving ? car.car.c_str() : "", _TRUNCATE);
            g_status->driving = car.driving;
            g_status->speed = car.speed;
        }
    }

    // Schickt dem Programm verkleinerte Tiefenbilder, solange es das Lenkrad darin sucht. Auch ohne das
    // wird ab und zu eines angesehen, um zu prüfen, ob die Angaben des Spiels stimmen können.
    void shareDepth(const CarState& car, const Pose& place, double now) {
        static_assert(kLayerDepthSize == GameDepth::kCapture);
        if (now - m_steeringTime > 0.1) {
            m_steeringSpeed = static_cast<float>((car.steering - m_lastSteering) / std::max(now - m_steeringTime, 0.1));
            m_lastSteering = car.steering;
            m_steeringTime = now;
        }
        if (const auto image = m_depth.captured(m_context.Get()); image && g_depth) {
            LayerDepth::Image& out = g_depth->images[g_depth->count % kLayerDepthImages];
            const Pose& eye = image->eye;
            const float values[7] = {eye.q.x, eye.q.y, eye.q.z, eye.q.w, eye.p.x, eye.p.y, eye.p.z};
            std::copy(std::begin(values), std::end(values), out.eye);
            out.edges[0] = image->left, out.edges[1] = image->right, out.edges[2] = image->up, out.edges[3] = image->down;
            out.steering = image->steering;
            out.steeringSpeed = image->steeringSpeed;
            for (size_t i = 0; i < image->z.size(); ++i) out.z[i] = image->z[i] < 6.5f ? static_cast<uint16_t>(image->z[i] * 10000 + 0.5f) : 0;
            MemoryBarrier();
            g_depth->count = g_depth->count + 1;
        }
        if (!car.driving || m_depth.state() == GameDepth::State::None) return;
        const bool wanted = g_status && GetTickCount() - g_status->depthTick < 3000 && std::fabs(car.speed) < 1;
        const double pause = wanted ? 0.15 : m_depth.state() == GameDepth::State::Ready ? 30 : 2;
        if (now - m_lastCapture < pause) return;
        if (m_depth.capture(m_device.Get(), m_context.Get(), inverse(place), car.steering, m_steeringSpeed)) m_lastCapture = now;
    }

    // Beim Ausrichten erfährt das Programm, wo der Finger war, als eine Zifferntaste gedrückt wurde.
    void reportTaps(const PadPlacement& place, const Pose& game, uint32_t pressed) {
        if (!g_status || !pressed || (GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000) return;
        for (int key = 1; key < kPadEnter; ++key) {  // ohne die 0, denn 00 sieht genauso aus
            if (!(pressed >> key & 1)) continue;
            const auto tip = m_overlay.pointingFinger(transform(game, padKeyPoint(place, key)));
            if (!tip) continue;
            const Vec3 p = transform(inverse(game), *tip);
            g_status->taps[g_status->tapCount % kLayerTaps] = {key, p.x, p.y, p.z};
            MemoryBarrier();
            g_status->tapCount = g_status->tapCount + 1;
        }
    }

    // Messungen für die Selbstkalibrierung, die das Programm auswertet.
    void reportSample(const CarState& car) {
        if (!g_status || !(m_overlay.sample() || m_overlay.recentered())) return;
        const auto send = [](const LayerSample& sample) {
            g_status->samples[g_status->sampleCount % kLayerSamples] = sample;
            MemoryBarrier();
            g_status->sampleCount = g_status->sampleCount + 1;
        };
        const auto fill = [](float (&to)[7], const Pose& p) { to[0] = p.q.x, to[1] = p.q.y, to[2] = p.q.z, to[3] = p.q.w, to[4] = p.p.x, to[5] = p.p.y, to[6] = p.p.z; };
        LayerSample out{};
        out.seconds = clockSeconds();
        out.steering = car.steering;
        if (const auto& change = m_overlay.recentered()) {
            out.recentered = 1;
            fill(out.head, *change);
            send(out);
            note(formatted("%9.1f s | neu zentriert: %+.3f %+.3f %+.3f", out.seconds, change->p.x, change->p.y, change->p.z));
            return;
        }
        fill(out.head, m_overlay.sample()->head);
        for (int side = 0; side < 2; ++side) {
            const SteerSample::Side& hand = m_overlay.sample()->hands[side];
            out.grip[side] = hand.grip;
            out.point[side][0] = hand.point.x, out.point[side][1] = hand.point.y, out.point[side][2] = hand.point.z;
        }
        send(out);
    }

    // Die Anleitung, die das Programm gerade zeigen will.
    void updateHint() {
        Hint hint = g_status ? static_cast<Hint>(g_status->hint) : Hint::None;
        if (hint < Hint::None || hint > Hint::Outline || GetTickCount() - g_status->hintTick > 3000) hint = Hint::None;
        const int progress = hint == Hint::None ? 0 : g_status->hintProgress / 4;
        if (hint == m_shownHint && progress == m_shownProgress) return;
        m_shownHint = hint;
        m_shownProgress = progress;
        const auto image = hint == Hint::None ? nullptr : std::make_shared<const PadImage>(drawHint(hint, progress * 4));
        const std::lock_guard lock(m_mutex);
        m_hintImage = image;
    }

    void writeReport(bool wanted) {
        std::vector<std::string> notes;
        {
            const std::lock_guard lock(m_mutex);
            notes.swap(m_notes);
        }
        if (!wanted) return;
        if (!m_report.isOpen()) {
            m_report.open();
            m_report.write("VR-Assistent " VRA_VERSION ", Protokoll der letzten Fahrt\n" + m_instance->description);
        }
        for (const std::string& text : notes) m_report.write(text);
        // Alle Werte der Telemetrie einmal, sobald das Auto fährt.
        const CarState car = m_telemetry.read();
        m_drivenTicks += car.driving;
        if (!m_telemetryNoted && car.driving && (car.speed > 5 || m_drivenTicks > 30)) {
            m_telemetryNoted = true;
            m_report.write("Telemetrie:\n" + m_telemetry.describe() + "Ende der Telemetrie\n");
        }
    }

    void work() {
        auto shaders = std::async(std::launch::async, HandRenderer::prepare);
        auto depthShader = std::async(std::launch::async, GameDepth::prepare);
        auto mesh = std::make_unique<HandMesh>(buildHandMesh());
        depthShader.get();
        shaders.get();  // erst danach gilt das Modell als fertig, siehe render()
        m_telemetry.refresh();
        uint64_t stamp = configTimestamp();
        auto padImage = std::make_shared<const PadImage>(drawPad(m_config->pad));
        std::unique_lock lock(m_mutex);
        m_mesh = std::move(mesh);
        m_padImage = padImage;
        int ticks = 0;
        PadTexts texts;
        // Beim Ausrichten und Kalibrieren sollen Änderungen sofort zu sehen sein, Werte auf den Tasten fast so schnell.
        const auto interval = [this] {
            if (m_config->wheel.outline || m_config->pad.align || m_shownHint != Hint::None) return 50;
            return m_config->pad.enabled && m_config->pad.values ? 100 : 500;
        };
        for (int pause = interval(); !m_wake.wait_for(lock, std::chrono::milliseconds(pause), [this] { return m_stop; }); pause = interval()) {
            const std::shared_ptr<const Config> old = m_config;
            lock.unlock();
            if (++ticks >= 500 / pause) {
                ticks = 0;
                m_telemetry.refresh();
                guarded("Protokoll", [&] { writeReport(old->report); });
            }
            updateHint();
            const uint64_t current = configTimestamp();
            std::shared_ptr<const Config> config = old;
            if (current != stamp) {
                config = std::make_shared<const Config>(loadConfig());
                stamp = current;
                m_leap.setMountType(config->mount.type);
            }
            const PadTexts wanted = config->pad.enabled ? padTexts(config->pad, m_telemetry.readDash()) : texts;
            if (wanted != texts || !samePadImage(config->pad, old->pad)) {
                texts = wanted;
                padImage = std::make_shared<const PadImage>(drawPad(config->pad, texts));
            }
            lock.lock();
            m_config = config;
            m_padImage = padImage;
        }
        const bool report = m_config->report;
        lock.unlock();
        guarded("Protokoll", [&] { writeReport(report); });
    }

    std::shared_ptr<Instance> m_instance;
    XrSession m_session;
    XrSystemId m_system;
    uint32_t m_maxLayers;
    XrViewConfigurationType m_viewType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<ID3D11DeviceContext1> m_context1;
    ComPtr<ID3DDeviceContextState> m_contextState;

    LeapSource m_leap;
    TelemetrySource m_telemetry;
    HandOverlay m_overlay;
    RoadShake m_shake;
    KeyReach m_reach;
    PadOverlay m_pad, m_hint;
    SunLight m_sun;
    GameDepth m_depth;
    double m_steeringTime = 0, m_lastCapture = 0;
    float m_lastSteering = 0, m_steeringSpeed = 0;
    double m_lastRender = 0;
    uint32_t m_padKeys = 0;
    int m_frameResults = 0;
    XrResult m_lastResult = XR_SUCCESS;
    bool m_loggedHands = false;
    bool m_overlayReady = false;
    bool m_disabled = false;
    std::vector<XrCompositionLayerQuad> m_quads;
    std::vector<const XrCompositionLayerBaseHeader*> m_layers;

    std::thread m_worker;
    std::mutex m_mutex;  // schützt m_stop, m_config, m_mesh, m_padImage, m_hintImage, m_notes, m_gameImages
    std::condition_variable m_wake;
    bool m_stop = false;
    std::shared_ptr<const Config> m_config;
    std::unique_ptr<HandMesh> m_mesh;
    std::shared_ptr<const PadImage> m_padImage, m_hintImage;
    std::vector<std::string> m_notes;
    std::unordered_map<XrSwapchain, XrSwapchainCreateInfo> m_gameImages;

    // nur im Bildtakt
    uint64_t m_frameMark = 0;
    int m_frameKinds = 0, m_frames = 0;
    double m_secondBegin = 0, m_ownSeconds = 0;
    // nur im Nebenlauf
    DriveReport m_report;
    bool m_telemetryNoted = false;
    int m_drivenTicks = 0;
    Hint m_shownHint = Hint::None;
    int m_shownProgress = 0;
};

// ---------------------------------------------------------------------------------------------
// Verwaltung der Handles

std::shared_mutex g_mutex;
// Absichtlich nie freigegeben: Beendet sich das Spiel ohne Aufräumen, ist die Laufzeit beim
// Abbau statischer Objekte womöglich schon entladen.
auto& g_instances = *new std::unordered_map<XrInstance, std::shared_ptr<Instance>>;
auto& g_sessions = *new std::unordered_map<XrSession, std::shared_ptr<Session>>;
// Auch Sitzungen ohne Direct3D 11, in denen die Layer nichts zeichnet, aber alles durchreichen muss.
auto& g_owners = *new std::unordered_map<XrSession, std::shared_ptr<Instance>>;
struct GameSwapchain {
    std::shared_ptr<Instance> instance;
    XrSession session;
};
auto& g_swapchains = *new std::unordered_map<XrSwapchain, GameSwapchain>;  // nur die des Spiels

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

std::shared_ptr<Instance> findOwner(XrSession handle) {
    const std::shared_lock lock(g_mutex);
    const auto it = g_owners.find(handle);
    return it == g_owners.end() ? nullptr : it->second;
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
    g_status->car[0] = 0;
    g_status->depth = 0;
    g_status->depthTick = GetTickCount() - 60000;
    g_status->tapCount = 0;
    g_status->driving = 0;
    g_status->speed = 0;
    g_status->sampleCount = 0;
    g_status->padPressed = 0;
    g_status->hint = 0;
    publish(LayerState::Loaded);
    const HANDLE depth = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(LayerDepth), kLayerDepthMapping);
    if (depth) g_depth = static_cast<LayerDepth*>(MapViewOfFile(depth, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LayerDepth)));
    if (!g_depth) return;
    g_depth->count = 0;
    g_depth->version = kLayerStatusVersion;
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
    {
        const std::unique_lock lock(g_mutex);
        std::erase_if(g_owners, [&](const auto& entry) { return entry.second == instance; });
        std::erase_if(g_swapchains, [&](const auto& entry) { return entry.second.instance == instance; });
    }
    const XrResult result = instance->next.DestroyInstance(handle);
    logLine("Instanz beendet: %d", result);
    return result;
}

// Nur für das Protokoll: Findet das Spiel die Brille?
XrResult XRAPI_CALL layerGetSystem(XrInstance handle, const XrSystemGetInfo* info, XrSystemId* system) {
    const auto instance = findInstance(handle);
    if (!instance || !instance->getSystem) return XR_ERROR_HANDLE_INVALID;
    const XrResult result = instance->getSystem(handle, info, system);
    static std::atomic<int> last = 1 << 30;
    if (last.exchange(result) != result) logLine("Brille gesucht: %d", result);
    return result;
}

XrResult XRAPI_CALL layerCreateSession(XrInstance handle, const XrSessionCreateInfo* info, XrSession* session) {
    const auto instance = findInstance(handle);
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    logLine("Spiel beginnt eine Sitzung");
    const XrResult result = instance->next.CreateSession(handle, info, session);
    if (XR_FAILED(result)) logLine("Sitzung abgelehnt: %d", result);
    if (XR_FAILED(result) || !info) return result;
    guarded("Protokoll", [&] { instance->description += describeRuntime(handle, instance->next.GetInstanceProcAddr); });
    {
        const std::unique_lock lock(g_mutex);
        g_owners[*session] = instance;
    }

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
        auto created = std::make_shared<Session>(instance, *session, info->systemId, device, maxLayers);
        const std::unique_lock lock(g_mutex);
        g_sessions[*session] = std::move(created);
    });
    return result;
}

XrResult XRAPI_CALL layerDestroySession(XrSession handle) {
    const auto instance = findOwner(handle);
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    auto session = findSession(handle);
    {
        const std::unique_lock lock(g_mutex);
        g_sessions.erase(handle);
        g_owners.erase(handle);
        std::erase_if(g_swapchains, [&](const auto& entry) { return entry.second.session == handle; });
    }
    if (session) publish(LayerState::Loaded);
    session.reset();  // gibt unsere Swapchains frei, solange die Sitzung noch existiert
    logLine("Sitzung beendet");
    return instance->next.DestroySession(handle);
}

XrResult XRAPI_CALL layerBeginSession(XrSession handle, const XrSessionBeginInfo* info) {
    const auto instance = findOwner(handle);
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    const auto session = findSession(handle);
    if (info && session) guarded("Sitzungsbeginn", [&] { session->setViewType(info->primaryViewConfigurationType); });
    const XrResult result = instance->next.BeginSession(handle, info);
    logLine("Sitzung läuft (View-Konfiguration %d): %d", info ? info->primaryViewConfigurationType : 0, result);
    return result;
}

XrResult XRAPI_CALL layerCreateSwapchain(XrSession handle, const XrSwapchainCreateInfo* info, XrSwapchain* swapchain) {
    const auto instance = findOwner(handle);
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    // Ein Tiefenbild soll auch lesbar sein. Lehnt die Laufzeit das ab, bleibt es beim Wunsch des Spiels.
    XrResult result = XR_ERROR_FEATURE_UNSUPPORTED;
    if (info && info->usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT && !instance->careful && findSession(handle)) {
        XrSwapchainCreateInfo readable = *info;
        readable.usageFlags |= XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        result = instance->next.CreateSwapchain(handle, &readable, swapchain);
    }
    if (XR_FAILED(result)) result = instance->next.CreateSwapchain(handle, info, swapchain);
    if (XR_FAILED(result) && info) logLine("Bildpuffer abgelehnt (%s): %d", describeSwapchain(*info).c_str(), result);
    if (XR_FAILED(result) || !info || !swapchain) return result;
    {
        const std::unique_lock lock(g_mutex);
        g_swapchains[*swapchain] = {instance, handle};
    }
    if (const auto session = findSession(handle)) guarded("Swapchain", [&] { session->swapchainCreated(*swapchain, *info); });
    return result;
}

XrResult XRAPI_CALL layerDestroySwapchain(XrSwapchain handle) {
    GameSwapchain known{};
    {
        const std::unique_lock lock(g_mutex);
        const auto it = g_swapchains.find(handle);
        if (it == g_swapchains.end()) return XR_ERROR_HANDLE_INVALID;
        known = it->second;
        g_swapchains.erase(it);
    }
    if (const auto session = findSession(known.session)) session->swapchainDestroyed(handle);
    return known.instance->next.DestroySwapchain(handle);
}

// Zu welcher Sitzung eine Swapchain des Spiels gehört.
GameSwapchain findSwapchain(XrSwapchain handle) {
    const std::shared_lock lock(g_mutex);
    const auto it = g_swapchains.find(handle);
    return it == g_swapchains.end() ? GameSwapchain{} : it->second;
}

XrResult XRAPI_CALL layerAcquireSwapchainImage(XrSwapchain handle, const XrSwapchainImageAcquireInfo* info, uint32_t* index) {
    const GameSwapchain known = findSwapchain(handle);
    if (!known.instance) return XR_ERROR_HANDLE_INVALID;
    const auto session = findSession(known.session);
    if (session) session->depth().acquiring(session->next(), handle);
    const XrResult result = known.instance->next.AcquireSwapchainImage(handle, info, index);
    if (XR_SUCCEEDED(result) && session && index) session->depth().acquired(handle, *index);
    return result;
}

XrResult XRAPI_CALL layerReleaseSwapchainImage(XrSwapchain handle, const XrSwapchainImageReleaseInfo* info) {
    const GameSwapchain known = findSwapchain(handle);
    if (!known.instance) return XR_ERROR_HANDLE_INVALID;
    if (const auto session = findSession(known.session); session && session->depth().hold(handle)) return XR_SUCCESS;
    return known.instance->next.ReleaseSwapchainImage(handle, info);
}

XrResult XRAPI_CALL layerEndFrame(XrSession handle, const XrFrameEndInfo* info) {
    if (const auto session = findSession(handle)) return session->endFrame(info);
    const auto instance = findOwner(handle);
    return instance ? instance->next.EndFrame(handle, info) : XR_ERROR_HANDLE_INVALID;
}

XrResult XRAPI_CALL layerGetInstanceProcAddr(XrInstance handle, const char* name, PFN_xrVoidFunction* function) {
    const auto instance = findInstance(handle);
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    const XrResult result = instance->next.GetInstanceProcAddr(handle, name, function);
    if (XR_FAILED(result) || !instance->active) return result;

    static const struct { const char* name; PFN_xrVoidFunction function; } kHooks[] = {
        {"xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction>(layerDestroyInstance)},
        {"xrGetSystem", reinterpret_cast<PFN_xrVoidFunction>(layerGetSystem)},
        {"xrCreateSession", reinterpret_cast<PFN_xrVoidFunction>(layerCreateSession)},
        {"xrDestroySession", reinterpret_cast<PFN_xrVoidFunction>(layerDestroySession)},
        {"xrBeginSession", reinterpret_cast<PFN_xrVoidFunction>(layerBeginSession)},
        {"xrCreateSwapchain", reinterpret_cast<PFN_xrVoidFunction>(layerCreateSwapchain)},
        {"xrDestroySwapchain", reinterpret_cast<PFN_xrVoidFunction>(layerDestroySwapchain)},
        {"xrAcquireSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(layerAcquireSwapchainImage)},
        {"xrReleaseSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(layerReleaseSwapchainImage)},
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
    LayerMode mode = LayerMode::Full;
    std::string description;
    if (simulation) {
        openLog(L"layer.log");
        guarded("Einstellungen", [&] { mode = loadConfig().layerMode; });
        logLine("Layer " VRA_VERSION " geladen in \"%s\"%s", info->applicationInfo.applicationName,
                mode == LayerMode::Full ? "" : mode == LayerMode::Careful ? ", vorsichtig" : ", reicht nur durch");
        guarded("Protokoll", [&] {
            description = describeGame(*info);
            logLine("%s", description.c_str());
        });
    }
    if (simulation && mode == LayerMode::Full) {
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
        if (XR_FAILED(result)) logLine("Instanz mit eigener Erweiterung abgelehnt: %d", result);
    }
    if (XR_FAILED(result)) {
        result = nextInfo->nextCreateApiLayerInstance(info, &nextLayerInfo, handle);
    }
    if (simulation) logLine("Instanz: %d", result);
    if (XR_FAILED(result)) return result;

    auto instance = std::make_shared<Instance>();
    instance->handle = *handle;
    instance->next.GetInstanceProcAddr = nextInfo->nextGetInstanceProcAddr;
    if (simulation) {
        openStatus();
        instance->description = description;
        instance->careful = mode != LayerMode::Full;
        if (mode == LayerMode::PassThrough) {
            publish(LayerState::PassThrough);
        } else {
            PFN_xrVoidFunction getSystem = nullptr;
            nextInfo->nextGetInstanceProcAddr(*handle, "xrGetSystem", &getSystem);
            instance->getSystem = reinterpret_cast<PFN_xrGetSystem>(getSystem);
            instance->active = instance->next.load(*handle, nextInfo->nextGetInstanceProcAddr) && getSystem;
            if (!instance->active) publish(LayerState::Failed);
        }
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
