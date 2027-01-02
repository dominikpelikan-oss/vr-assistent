#include "win/hand_overlay.h"

#include "core/grip.h"

namespace vra {

bool HandOverlay::init(const XrApi& api, XrInstance instance, XrSession session, XrViewConfigurationType viewType,
                       ID3D11Device* device, const HandMesh& mesh) {
    m_device = device;
    m_api = &api;
    m_instance = instance;
    m_session = session;
    m_viewType = viewType;
    XrReferenceSpaceCreateInfo info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    info.poseInReferenceSpace = toXr({});
    info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XrResult result = api.CreateReferenceSpace(session, &info, &m_local);
    if (XR_SUCCEEDED(result)) {
        info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        result = api.CreateReferenceSpace(session, &info, &m_view);
    }
    if (XR_FAILED(result)) {
        logLine("Hände: xrCreateReferenceSpace: %d", result);
        destroy();
        return false;
    }
    if (!m_renderer.init(device, mesh) || !m_shadowMap.init(device) || !m_shadow.init(device)) {
        destroy();
        return false;
    }
    return true;
}

void HandOverlay::destroy() {
    for (Slot& slot : m_slots) {
        for (Swapchain& s : slot.images) s.destroy();
    }
    for (Swapchain& s : m_outline) s.destroy();
    for (Swapchain& s : m_shadowImages) s.destroy();
    if (m_view != XR_NULL_HANDLE) m_api->DestroySpace(m_view);
    if (m_local != XR_NULL_HANDLE) m_api->DestroySpace(m_local);
    m_view = m_local = XR_NULL_HANDLE;
}

bool HandOverlay::locate(XrTime displayTime, float predictionMs, Vec3 (&eyes)[2], Pose& headAtSample) {
    XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO};
    info.viewConfigurationType = m_viewType;
    info.displayTime = displayTime;
    info.space = m_local;
    XrViewState state{XR_TYPE_VIEW_STATE};
    XrView views[4] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}, {XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t count = 0;
    constexpr XrViewStateFlags kValid = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
    if (XR_FAILED(m_api->LocateViews(m_session, &info, &state, 4, &count, views)) || count < 2 ||
        (state.viewStateFlags & kValid) != kValid) {
        return false;
    }
    eyes[0] = fromXr(views[0].pose.position);
    eyes[1] = fromXr(views[1].pose.position);

    // Der Sensor misst relativ zum Kopf. Für die Lage im Raum zählt deshalb, wo der Kopf im
    // Moment der Messung war, nicht wo er bei der Anzeige sein wird.
    XrTime sampleTime = displayTime;
    if (m_api->ConvertWin32PerformanceCounterToTimeKHR) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        XrTime t = 0;
        if (XR_SUCCEEDED(m_api->ConvertWin32PerformanceCounterToTimeKHR(m_instance, &now, &t))) {
            sampleTime = std::min<XrTime>(t + static_cast<XrTime>(predictionMs * 1e6f), displayTime);
        }
    } else {
        // Auch ohne die Erweiterung zählen Laufzeiten unter Windows meist die Nanosekunden derselben Uhr.
        const auto t = static_cast<XrTime>(clockSeconds() * 1e9);
        if (t < displayTime && displayTime - t < 150'000'000) sampleTime = std::min<XrTime>(t + static_cast<XrTime>(predictionMs * 1e6f), displayTime);
    }
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    constexpr XrSpaceLocationFlags kLocated = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if (XR_FAILED(m_api->LocateSpace(m_view, m_local, sampleTime, &location)) ||
        (location.locationFlags & kLocated) != kLocated) {
        return false;
    }
    headAtSample = fromXr(location.pose);
    return true;
}

std::optional<Pose> HandOverlay::spacePose(XrTime displayTime, XrSpace space) const {
    if (space == XR_NULL_HANDLE || m_local == XR_NULL_HANDLE) return std::nullopt;
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    constexpr XrSpaceLocationFlags kLocated = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if (XR_FAILED(m_api->LocateSpace(space, m_local, displayTime, &location)) || (location.locationFlags & kLocated) != kLocated) return std::nullopt;
    return fromXr(location.pose);
}

Pose HandOverlay::gamePose(XrTime displayTime, XrSpace gameSpace) {
    const std::optional<Pose> located = spacePose(displayTime, gameSpace);
    if (!located) return {};
    const Pose game{upright(located->q), located->p};
    if (!m_loggedSpace) {
        const Quat& q = located->q;
        logLine("Bezugsraum des Spiels bei %.2f %.2f %.2f m, gedreht %.3f %.3f %.3f %.3f%s", game.p.x, game.p.y, game.p.z, q.x, q.y, q.z, q.w,
                rotate(q, {0, 1, 0}).y < 0.7f ? ", wird aufgerichtet" : "");
        m_loggedSpace = true;
    }
    return length(game.p) < 0.6f ? game : Pose{};
}

std::optional<HandOverlay::LocatedWheel> HandOverlay::locateWheel(XrTime displayTime, const Config& config, const WheelInput& input) {
    if (input.car < 0 || input.car >= static_cast<int>(config.wheel.cars.size())) return std::nullopt;
    const WheelPlacement& placement = config.wheel.cars[input.car];
    if (!placement.shape || (!placement.enabled && !config.wheel.outline)) return std::nullopt;
    if (m_loggedCar != placement.car) {
        logLine("Lenkrad: %s%s", placement.shape->name.c_str(), placement.found ? " (im Spiel gefunden)" : "");
        m_loggedCar = placement.car;
    }
    const Pose game = gamePose(displayTime, input.space);
    return LocatedWheel{{placement.shape, game * wheelPose(placement, input.steering), placement.sizePercent * 0.01f, 0}, game * wheelPose(placement, 0)};
}

// Ein Kopf springt nicht. Tut er es doch, hat das Spiel oder die Laufzeit neu zentriert.
void HandOverlay::watchHead(const Pose& head, float dt) {
    if (m_headKnown && dt > 0 && dt < 0.05f) {
        const Pose change = head * inverse(m_head);
        const float turned = 2 * std::acos(clampf(std::fabs(change.q.w), 0, 1));
        if (length(head.p - m_head.p) > 0.02f + 1.5f * dt || turned > radians(3 + 300 * dt)) m_recentered = change;
    }
    m_head = head;
    m_headKnown = true;
}

void HandOverlay::takeSample(const HandFrame& frame, const Pose& head, float dt) {
    SteerSample sample;
    sample.head = head;
    const Hand* hands[2] = {};
    for (int i = 0; i < frame.count; ++i) {
        // Was nicht gemessen ist, taugt nicht zum Kalibrieren.
        if (frame.hands[i].confidence > 0.9f) hands[frame.hands[i].left ? 0 : 1] = &frame.hands[i];
    }
    for (int side = 0; side < 2; ++side) {
        sample.hands[side].grip = m_grips[side].update(hands[side], dt);
        if (hands[side]) sample.hands[side].point = handFrame(*hands[side]).p;
    }
    m_sinceSample += dt;
    if (m_sinceSample < 0.045f || !(sample.hands[0].grip || sample.hands[1].grip)) return;
    m_sinceSample = 0;
    m_sample = sample;
}

std::optional<Vec3> HandOverlay::pointingFinger(Vec3 expected) const {
    std::optional<Vec3> best;
    float least = 1e9f;
    for (const Slot& slot : m_slots) {
        if (!slot.seen) continue;
        const auto& finger = slot.hand.live().joints[1];
        float bones = 1e-4f;
        for (int i = 1; i < kFingerBones; ++i) bones += length(finger[i + 1] - finger[i]);
        const float straight = length(finger[kFingerJoints - 1] - finger[1]) / bones;
        // Eine Hand am Lenkrad drückt keine Taste, und ein tippender Finger ist eher gestreckt.
        const float cost = length(finger[kFingerJoints - 1] - expected) + (slot.hand.holding() ? 1.0f : 0.0f) + 0.3f * (1 - straight);
        if (cost >= least) continue;
        least = cost;
        best = finger[kFingerJoints - 1];
    }
    return best;
}

int HandOverlay::pressingSide(const KeyPress& press, const WheelHold& hold, const Pose& toGame) const {
    for (const Slot& slot : m_slots) {
        if (slot.seen && length(slot.hand.live().joints[1][kFingerJoints - 1] - press.tip) < 0.12f) return -1;
    }
    if (m_slots[0].seen != m_slots[1].seen) return m_slots[0].seen ? 1 : 0;
    if (m_slots[0].seen) return -1;
    return transform(toGame, press.tip).x > transform(toGame, hold.wheel.p).x ? 1 : 0;
}

bool HandOverlay::submit(ID3D11DeviceContext* context, std::span<const Hand> hands, const HoloWindow& window,
                         Swapchain (&images)[2], const Vec3 (&eyes)[2], const HandStyle& style, float alpha,
                         const WheelView* wheel, const WheelInput& input, const SceneLight& light, std::vector<XrCompositionLayerQuad>& layers) {
    const bool stereo = style.mode == HandMode::Stereo;
    // Mit Unterarm ist das Bild breiter, hat aber etwa gleich viele Bildpunkte.
    const auto size = static_cast<uint32_t>(style.resolution);
    const uint32_t width = window.aspect > 1 ? size / 4 * 6 : size, height = window.aspect > 1 ? size / 4 * 3 : size;
    for (int eye = 0; eye < (stereo ? 2 : 1); ++eye) {
        // Liegt die Tiefe des Spiels vor, verdeckt sie die Hand genauer als das nachgebaute Lenkrad.
        const std::span<const DepthView> depth = input.depth && style.gameDepth ? input.depth->eye(eye) : std::span<const DepthView>{};
        const WheelView* shown = depth.empty() || (wheel && wheel->opacity > 0) ? wheel : nullptr;
        Swapchain& image = images[eye];
        if ((image.width() != width || image.height() != height || !image.valid()) && !image.create(*m_api, m_session, width, height)) return false;
        ID3D11Texture2D* target = image.acquire();
        if (!target ||
            !m_renderer.render(context, hands, window, eyes[eye], style, alpha, target, image.format(), width, height, shown, light, depth, &m_shadowMap) ||
            !image.release()) {
            return false;
        }
        XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        quad.space = m_local;
        quad.eyeVisibility = !stereo ? XR_EYE_VISIBILITY_BOTH : (eye == 0 ? XR_EYE_VISIBILITY_LEFT : XR_EYE_VISIBILITY_RIGHT);
        quad.subImage = image.subImage();
        quad.pose = toXr(window.pose);
        quad.size = {window.halfWidth() * 2, window.halfSize * 2};
        layers.push_back(quad);
    }
    return true;
}

bool HandOverlay::submitShadows(ID3D11DeviceContext* context, std::span<const Hand> hands, const Vec3 (&eyes)[2], const HandStyle& style,
                                const ShadowLight& light, const WheelInput& input, std::vector<XrCompositionLayerQuad>& layers) {
    // Worauf sie fallen, sagt das Tiefenbild des Spiels. Ohne das bleibt nur die Buttonbox.
    const bool depth = input.depth && style.gameDepth && !input.depth->eye(0).empty() && !input.depth->eye(1).empty();
    if (hands.empty() || !input.shadows || style.mode != HandMode::Stereo || !(depth || input.panel) || light.strength * style.shadows < kFaintShadow) {
        m_shadowWindow.halfSize = 0;
        return true;
    }
    updateShadowWindow(m_shadowWindow, hands, light, style.forearms, eyes);
    // Weiche Schatten brauchen weniger Bildpunkte als die Hände.
    const auto height = static_cast<uint32_t>(style.resolution) / 8 * 4, width = height / 2 * 3;
    for (int eye = 0; eye < 2; ++eye) {
        Swapchain& image = m_shadowImages[eye];
        if ((image.width() != width || image.height() != height || !image.valid()) && !image.create(*m_api, m_session, width, height)) return false;
        ID3D11Texture2D* target = image.acquire();
        if (!target ||
            !m_shadow.render(context, m_shadowMap, light, m_shadowWindow, eyes[eye], target, image.format(), width, height,
                             depth ? input.depth->eye(eye) : std::span<const DepthView>{}, input.panel) ||
            !image.release()) {
            return false;
        }
        XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        quad.space = m_local;
        quad.eyeVisibility = eye == 0 ? XR_EYE_VISIBILITY_LEFT : XR_EYE_VISIBILITY_RIGHT;
        quad.subImage = image.subImage();
        quad.pose = toXr(m_shadowWindow.pose);
        quad.size = {m_shadowWindow.halfWidth() * 2, m_shadowWindow.halfSize * 2};
        layers.push_back(quad);
    }
    return true;
}

void HandOverlay::render(ID3D11DeviceContext* context, XrTime displayTime, LeapSource& leap, const Config& config,
                         std::vector<XrCompositionLayerQuad>& layers, const WheelInput& input) {
    m_visibleHands = 0;
    for (Slot& slot : m_slots) slot.seen = false;
    m_sample.reset();
    m_recentered.reset();
    if (m_failed || m_local == XR_NULL_HANDLE) return;
    const float dt = m_lastTime ? clampf(static_cast<float>(displayTime - m_lastTime) * 1e-9f, 0, 0.1f) : 0;
    m_lastTime = displayTime;

    const std::optional<LocatedWheel> located = locateWheel(displayTime, config, input);
    const WheelView* wheel = located ? &located->view : nullptr;
    const bool outline = wheel && config.wheel.outline;
    std::optional<WheelHold> hold;
    if (wheel && config.wheel.cars[input.car].enabled) hold = {wheel->shape.get(), wheel->pose, located->column, wheel->scale};
    // Ganz ohne Sensor erscheinen auch keine Hände am Lenkrad, sonst fiele nicht auf, dass er fehlt.
    m_sensorReady |= leap.state() == LeapState::Ready;
    const DriverHand::Options options{config.hands.enabled && config.hands.keepOnWheel && m_sensorReady, config.hands.shiftPaddles};
    const int shift = m_shifts.update(input.car >= 0, input.gear, dt);
    if (shift && hold) m_slots[shift > 0 ? 1 : 0].hand.pullPaddle();  // rechts hoch, links herunter
    // Im Auto wird auch bei ausgeblendeten Händen gemessen, für die Selbstkalibrierung.
    const HandFrame frame = config.hands.enabled || input.driving ? leap.sample(config.hands.predictionMs) : HandFrame{};
    m_visibleHands = frame.count;
    m_headKnown &= input.driving;
    if (!frame.count && m_slots[0].alpha <= 0 && m_slots[1].alpha <= 0 && !outline && !(hold && options.keep) && !input.driving) return;

    Vec3 eyes[2];
    Pose head;
    if (!locate(displayTime, config.hands.predictionMs, eyes, head)) return;
    if (config.hands.mode != HandMode::Stereo) eyes[0] = eyes[1] = lerp(eyes[0], eyes[1], 0.5f);

    const Pose game = gamePose(displayTime, input.space), toGame = inverse(game);
    if (input.driving) {
        watchHead(toGame * head, dt);
        takeSample(frame, m_head, dt);
    }
    const Pose wanted = handCorrection(config.wheel, input.car).value_or(Pose{});
    m_correction = m_corrected ? blend(m_correction, wanted, 1 - std::exp(-dt / 0.15f)) : wanted;
    m_corrected = true;
    SceneLight light = input.light;
    light.toSun = rotate(game.q, light.toSun);

    const Pose mounted = config.mount.type == MountType::Headset ? head * sensorPose(config.mount) : game * sensorPose(config.mount);
    const Pose sensor = game * m_correction * toGame * mounted;
    std::optional<Hand> measured[2];
    for (int i = 0; i < frame.count && config.hands.enabled; ++i) measured[frame.hands[i].left ? 0 : 1] = transformHand(sensor, frame.hands[i]);
    for (int side = 0; side < 2; ++side) m_slots[side].seen = measured[side].has_value();
    // Eine einmal begonnene Bewegung zur Taste bleibt bei ihrer Hand, bis der Sensor sie sieht.
    const bool pressing = input.press && hold;
    if (!pressing || input.press->key != m_pressKey) {
        const int side = pressing ? pressingSide(*input.press, *hold, toGame) : -1;
        const bool same = pressing && m_pressSide >= 0 && side >= 0 && !m_slots[m_pressSide].seen;
        if (!same) m_pressSide = side;
        m_pressKey = pressing ? input.press->key : -1;
    } else if (m_pressSide >= 0 && m_slots[m_pressSide].seen) {
        m_pressSide = -1;
    }
    bool shown[2];
    for (int side = 0; side < 2; ++side) {
        Slot& slot = m_slots[side];
        shown[side] = slot.hand.update(side == 0, slot.seen ? &*measured[side] : nullptr, hold ? &*hold : nullptr, options, dt,
                                        side == m_pressSide ? &*input.press : nullptr);
    }

    HandStyle style = config.hands;
    style.suit = input.suit;
    if (style.suitColor && input.suitColor >= 0) {
        for (int i = 0; i < 3; ++i) style.color[i] = static_cast<float>(input.suitColor >> (16 - 8 * i) & 255) / 255;
    }
    // Die Hände sollen höchstens etwa ein Zwölftel der Zeit je Bild kosten.
    if (const std::optional<float> spent = m_timer.poll(context)) {
        m_gpuMs = *spent;
        const int frames = std::exchange(m_timedFrame, m_frames);
        const float seconds = m_frameTime * static_cast<float>(m_frames - frames);
        if (style.autoResolution && m_governor.add(*spent, m_frameTime * 1000 / 12, seconds)) {
            logLine("Hände: Auflösung %d, zuletzt %.2f ms je Bild", m_governor.size(), *spent);
        }
    }
    if (style.autoResolution) style.resolution = m_governor.size();
    m_resolution = style.resolution;
    if (dt > 0) m_frameTime += (dt - m_frameTime) * 0.02f;
    const bool timed = ++m_frames % 8 == 0 && (shown[0] || shown[1]);
    if (timed) m_timer.begin(m_device, context);

    const size_t before = layers.size();
    bool ok = true;
    if (outline) {
        HoloWindow window;
        window.pose.p = wheel->pose.p;
        const Vec3 z = normalizeOr(lerp(eyes[0], eyes[1], 0.5f) - window.pose.p, {0, 0, 1});
        const Vec3 x = normalizeOr(cross({0, 1, 0}, z), {1, 0, 0});
        window.pose.q = fromAxes(x, cross(z, x), z);
        window.halfSize = 0.2f * wheel->scale;
        WheelView traced = *wheel;
        traced.opacity = 0.6f;
        traced.color[1] = 0.8f;  // grün, das kommt im Cockpit sonst kaum vor
        m_shadowMap.clear();
        ok = submit(context, {}, window, m_outline, eyes, style, 1, &traced, input, light, layers);
    }
    Hand visible[2];
    float alphas[2];
    size_t count = 0;
    for (int side = 0; side < 2; ++side) {
        Slot& slot = m_slots[side];
        slot.alpha = clampf(slot.alpha + (shown[side] ? dt / 0.10f : -dt / 0.20f), 0, 1);
        if (slot.alpha <= 0) {
            slot.window.halfSize = 0;
            if (!shown[side]) slot.hand.reset();
            continue;
        }
        visible[count] = transformHand({{}, rotate(game.q, input.shake) * config.hands.shake}, slot.hand.shown());
        alphas[count++] = slot.alpha;
    }
    // Erst die Schatten, darüber die Hände
    const ShadowLight sun = shadowLight(light);
    ok = ok && m_shadowMap.cast(context, m_renderer, {visible, count}, {alphas, count}, sun, style.shadows, style);
    ok = ok && submitShadows(context, {visible, count}, eyes, style, sun, input, layers);
    for (size_t i = 0; i < count && ok; ++i) {
        Slot& slot = m_slots[visible[i].left ? 0 : 1];
        slot.window.update(visible[i], eyes, style.forearms);
        ok = submit(context, {&visible[i], 1}, slot.window, slot.images, eyes, style, slot.alpha, wheel, input, light, layers);
    }
    if (timed) m_timer.end(context);
    if (!ok) {
        logLine("Hände: Darstellung abgebrochen, bleibt für diese Sitzung aus");
        m_failed = true;
        m_visibleHands = 0;
        layers.resize(before);
        return;
    }
    // Bildinhalt vor der Übergabe an die Laufzeit abschicken.
    context->Flush();
}

}  // namespace vra
