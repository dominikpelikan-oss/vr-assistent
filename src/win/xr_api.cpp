#include "win/xr_api.h"

namespace vra {

bool XrApi::load(XrInstance instance, PFN_xrGetInstanceProcAddr getProcAddr) {
    GetInstanceProcAddr = getProcAddr;
    bool ok = true;
#define X(name)                                                                                          \
    if (XR_FAILED(getProcAddr(instance, "xr" #name, reinterpret_cast<PFN_xrVoidFunction*>(&name)))) {    \
        logLine("OpenXR: xr" #name " fehlt");                                                            \
        ok = false;                                                                                      \
    }
    VRA_XR_FUNCTIONS(X)
#undef X
    if (XR_FAILED(getProcAddr(instance, "xrConvertWin32PerformanceCounterToTimeKHR",
                              reinterpret_cast<PFN_xrVoidFunction*>(&ConvertWin32PerformanceCounterToTimeKHR)))) {
        ConvertWin32PerformanceCounterToTimeKHR = nullptr;
    }
    return ok;
}

bool Swapchain::create(const XrApi& api, XrSession session, uint32_t width, uint32_t height) {
    destroy();
    m_api = &api;

    uint32_t count = 0;
    if (XR_FAILED(api.EnumerateSwapchainFormats(session, 0, &count, nullptr))) return false;
    std::vector<int64_t> formats(count);
    if (XR_FAILED(api.EnumerateSwapchainFormats(session, count, &count, formats.data()))) return false;
    m_format = DXGI_FORMAT_UNKNOWN;
    for (const DXGI_FORMAT wanted : {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB}) {
        if (std::find(formats.begin(), formats.end(), static_cast<int64_t>(wanted)) != formats.end()) {
            m_format = wanted;
            break;
        }
    }
    if (m_format == DXGI_FORMAT_UNKNOWN) {
        logLine("OpenXR: Laufzeit bietet kein passendes Bildformat an");
        return false;
    }

    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                      XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    info.format = m_format;
    info.sampleCount = 1;
    info.width = width;
    info.height = height;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    XrResult result = api.CreateSwapchain(session, &info, &m_handle);
    if (XR_FAILED(result)) {
        logLine("OpenXR: xrCreateSwapchain %ux%u: %d", width, height, result);
        m_handle = XR_NULL_HANDLE;
        return false;
    }
    m_width = width;
    m_height = height;
    api.EnumerateSwapchainImages(m_handle, 0, &count, nullptr);
    m_images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
    result = api.EnumerateSwapchainImages(m_handle, count, &count,
                                          reinterpret_cast<XrSwapchainImageBaseHeader*>(m_images.data()));
    if (XR_FAILED(result) || m_images.empty()) {
        logLine("OpenXR: xrEnumerateSwapchainImages: %d", result);
        destroy();
        return false;
    }
    return true;
}

void Swapchain::destroy() {
    if (m_handle != XR_NULL_HANDLE) m_api->DestroySwapchain(m_handle);
    m_handle = XR_NULL_HANDLE;
    m_images.clear();
}

ID3D11Texture2D* Swapchain::acquire() {
    if (!valid()) return nullptr;
    uint32_t index = 0;
    const XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrResult result = m_api->AcquireSwapchainImage(m_handle, &acquireInfo, &index);
    if (XR_FAILED(result) || index >= m_images.size()) {
        logLine("OpenXR: xrAcquireSwapchainImage: %d", result);
        return nullptr;
    }
    XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    waitInfo.timeout = 100'000'000;  // 100 ms: das Spiel darf nie dauerhaft hängen
    result = m_api->WaitSwapchainImage(m_handle, &waitInfo);
    if (result != XR_SUCCESS) {
        logLine("OpenXR: xrWaitSwapchainImage: %d", result);
        return nullptr;
    }
    return m_images[index].texture;
}

bool Swapchain::release() {
    const XrSwapchainImageReleaseInfo info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    return XR_SUCCEEDED(m_api->ReleaseSwapchainImage(m_handle, &info));
}

}  // namespace vra
