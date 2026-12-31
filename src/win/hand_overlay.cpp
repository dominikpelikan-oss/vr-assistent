#include "win/hand_overlay.h"

namespace vra {

bool HandOverlay::init(const XrApi& api, XrInstance instance, XrSession session, XrViewConfigurationType viewType,
                       ID3D11Device* device, const HandMesh& mesh) {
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
    if (!m_renderer.init(device, mesh)) {
        destroy();
        return false;
    }
    return true;
}

void HandOverlay::destroy() {
    for (Slot& slot : m_slots) {
        for (Swapchain& s : slot.images) s.destroy();
    }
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

void HandOverlay::render(ID3D11DeviceContext* context, XrTime displayTime, LeapSource& leap, const Config& config,
                         std::vector<XrCompositionLayerQuad>& layers) {
    m_visibleHands = 0;
    if (m_failed || m_local == XR_NULL_HANDLE) return;
    const float dt = m_lastTime ? clampf(static_cast<float>(displayTime - m_lastTime) * 1e-9f, 0, 0.1f) : 0;
    m_lastTime = displayTime;

    const HandFrame frame = config.hands.enabled ? leap.sample(config.hands.predictionMs) : HandFrame{};
    if (!frame.count && m_slots[0].alpha <= 0 && m_slots[1].alpha <= 0) return;

    Vec3 eyes[2];
    Pose head;
    if (!locate(displayTime, config.hands.predictionMs, eyes, head)) return;

    const Pose sensor = config.mount.type == MountType::Headset ? head * sensorPose(config.mount) : sensorPose(config.mount);
    bool seen[2] = {};
    for (int i = 0; i < frame.count; ++i) {
        const int side = frame.hands[i].left ? 0 : 1;
        m_slots[side].hand = transformHand(sensor, frame.hands[i]);
        seen[side] = true;
    }

    const bool stereo = config.hands.mode == HandMode::Stereo;
    if (!stereo) eyes[0] = eyes[1] = lerp(eyes[0], eyes[1], 0.5f);
    const auto size = static_cast<uint32_t>(config.hands.resolution);
    const size_t before = layers.size();

    for (int side = 0; side < 2; ++side) {
        Slot& slot = m_slots[side];
        slot.alpha = clampf(slot.alpha + (seen[side] ? dt / 0.10f : -dt / 0.20f), 0, 1);
        if (slot.alpha <= 0) {
            slot.window.halfSize = 0;
            continue;
        }
        ++m_visibleHands;
        slot.window.update(slot.hand, eyes);

        for (int eye = 0; eye < (stereo ? 2 : 1); ++eye) {
            Swapchain& images = slot.images[eye];
            if (images.width() != size || !images.valid()) {
                if (!images.create(*m_api, m_session, size, size)) m_failed = true;
            }
            ID3D11Texture2D* target = m_failed ? nullptr : images.acquire();
            if (!target ||
                !m_renderer.render(context, {&slot.hand, 1}, slot.window, eyes[eye], config.hands, slot.alpha, target,
                                   images.format(), size) ||
                !images.release()) {
                logLine("Hände: Darstellung abgebrochen, bleibt für diese Sitzung aus");
                m_failed = true;
                m_visibleHands = 0;
                layers.resize(before);
                return;
            }
            XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
            quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            quad.space = m_local;
            quad.eyeVisibility = !stereo ? XR_EYE_VISIBILITY_BOTH
                                         : (eye == 0 ? XR_EYE_VISIBILITY_LEFT : XR_EYE_VISIBILITY_RIGHT);
            quad.subImage = images.subImage();
            quad.pose = toXr(slot.window.pose);
            quad.size = {slot.window.halfSize * 2, slot.window.halfSize * 2};
            layers.push_back(quad);
        }
    }
    // Bildinhalt vor der Übergabe an die Laufzeit abschicken.
    context->Flush();
}

}  // namespace vra
