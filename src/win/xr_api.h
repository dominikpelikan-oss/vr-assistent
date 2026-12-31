// Funktionstabelle für OpenXR. Das Programm füllt sie über den Loader, die Layer über das
// nächste Glied der Layer-Kette. Dadurch läuft in beiden Fällen derselbe Zeichen-Code.
#pragma once

#include "win/common.h"

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <vector>

#include "core/math.h"

namespace vra {

#define VRA_XR_FUNCTIONS(X)        \
    X(DestroyInstance)             \
    X(GetSystemProperties)         \
    X(PollEvent)                   \
    X(CreateSession)               \
    X(DestroySession)              \
    X(BeginSession)                \
    X(EndSession)                  \
    X(RequestExitSession)          \
    X(CreateReferenceSpace)        \
    X(DestroySpace)                \
    X(LocateSpace)                 \
    X(LocateViews)                 \
    X(WaitFrame)                   \
    X(BeginFrame)                  \
    X(EndFrame)                    \
    X(EnumerateSwapchainFormats)   \
    X(CreateSwapchain)             \
    X(DestroySwapchain)            \
    X(EnumerateSwapchainImages)    \
    X(AcquireSwapchainImage)       \
    X(WaitSwapchainImage)          \
    X(ReleaseSwapchainImage)       \
    X(EnumerateViewConfigurationViews)

struct XrApi {
    PFN_xrGetInstanceProcAddr GetInstanceProcAddr = nullptr;
#define X(name) PFN_xr##name name = nullptr;
    VRA_XR_FUNCTIONS(X)
#undef X
    PFN_xrConvertWin32PerformanceCounterToTimeKHR ConvertWin32PerformanceCounterToTimeKHR = nullptr;  // optional

    bool load(XrInstance instance, PFN_xrGetInstanceProcAddr getProcAddr);
};

// Farb-Swapchain mit sRGB-Format, in deren Bilder direkt gerendert wird.
class Swapchain {
public:
    Swapchain() = default;
    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;
    ~Swapchain() { destroy(); }

    bool create(const XrApi& api, XrSession session, uint32_t width, uint32_t height);
    void destroy();
    // Holt das nächste freie Bild; nullptr bei Fehler oder Zeitüberschreitung.
    ID3D11Texture2D* acquire();
    bool release();

    XrSwapchainSubImage subImage() const {
        return {m_handle, {{0, 0}, {static_cast<int32_t>(m_width), static_cast<int32_t>(m_height)}}, 0};
    }
    bool valid() const { return m_handle != XR_NULL_HANDLE; }
    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }
    DXGI_FORMAT format() const { return m_format; }

private:
    const XrApi* m_api = nullptr;
    XrSwapchain m_handle = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageD3D11KHR> m_images;
    uint32_t m_width = 0, m_height = 0;
    DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
};

inline Vec3 fromXr(XrVector3f v) { return {v.x, v.y, v.z}; }
inline Pose fromXr(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, fromXr(p.position)};
}
inline XrPosef toXr(const Pose& p) { return {{p.q.x, p.q.y, p.q.z, p.q.w}, {p.p.x, p.p.y, p.p.z}}; }

}  // namespace vra
