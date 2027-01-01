#include "layer/drive_report.h"

#include <share.h>

namespace vra {

std::string formatted(const char* format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return text;
}

DriveReport::~DriveReport() {
    if (m_file) std::fclose(m_file);
}

void DriveReport::open() {
    const auto path = dataFolder() / L"testfahrt.txt";
    std::error_code ec;
    std::filesystem::rename(path, dataFolder() / L"testfahrt-vorher.txt", ec);
    m_file = _wfsopen(path.c_str(), L"w", _SH_DENYWR);
}

void DriveReport::write(std::string_view text) {
    constexpr size_t kLargest = 4 << 20;
    if (!m_file || text.empty() || m_written > kLargest) return;
    std::fwrite(text.data(), 1, text.size(), m_file);
    if (text.back() != '\n') std::fputc('\n', m_file);
    std::fflush(m_file);
    m_written += text.size() + 1;
}

std::string describeGame(const XrInstanceCreateInfo& info) {
    std::string out = formatted("Spiel: %s, Engine %s, OpenXR %u.%u\n", info.applicationInfo.applicationName, info.applicationInfo.engineName,
                                XR_VERSION_MAJOR(info.applicationInfo.apiVersion), XR_VERSION_MINOR(info.applicationInfo.apiVersion));
    out += "Vom Spiel benutzte Erweiterungen:";
    for (uint32_t i = 0; i < info.enabledExtensionCount; ++i) out += std::string(" ") + info.enabledExtensionNames[i];
    out += "\nVom Spiel verlangte Layer:";
    for (uint32_t i = 0; i < info.enabledApiLayerCount; ++i) out += std::string(" ") + info.enabledApiLayerNames[i];
    return out + "\n";
}

std::string describeRuntime(XrInstance instance, PFN_xrGetInstanceProcAddr next) {
    PFN_xrVoidFunction function = nullptr;
    XrInstanceProperties p{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_FAILED(next(instance, "xrGetInstanceProperties", &function)) || !function ||
        XR_FAILED(reinterpret_cast<PFN_xrGetInstanceProperties>(function)(instance, &p))) {
        return "Laufzeit: unbekannt\n";
    }
    return formatted("Laufzeit: %s %u.%u.%u\n", p.runtimeName, XR_VERSION_MAJOR(p.runtimeVersion), XR_VERSION_MINOR(p.runtimeVersion),
                     XR_VERSION_PATCH(p.runtimeVersion));
}

std::string describeViews(const XrApi& api, XrInstance instance, XrSystemId system, XrViewConfigurationType type) {
    uint32_t count = 0;
    std::string out = formatted("Ansichten: Typ %d", type);
    if (XR_FAILED(api.EnumerateViewConfigurationViews(instance, system, type, 0, &count, nullptr))) return out + "\n";
    std::vector<XrViewConfigurationView> views(count, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    api.EnumerateViewConfigurationViews(instance, system, type, count, &count, views.data());
    for (const auto& v : views) out += formatted(", %ux%u (%u Abtastungen)", v.recommendedImageRectWidth, v.recommendedImageRectHeight, v.recommendedSwapchainSampleCount);
    return out + "\n";
}

std::string describeSwapchain(const XrSwapchainCreateInfo& info) {
    return formatted("%ux%u, Format %lld, %u Abtastungen, %u Schichten, Nutzung 0x%llX", info.width, info.height, static_cast<long long>(info.format),
                     info.sampleCount, info.arraySize, static_cast<unsigned long long>(info.usageFlags));
}

}  // namespace vra
