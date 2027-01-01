// Protokoll der Fahrt: hält fest, was iRacing und die Laufzeit wirklich liefern. Nur technische
// Angaben, keine Namen von Fahrern. Liegt als testfahrt.txt neben den übrigen Protokollen.
#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>
#include <string_view>

#include "win/xr_api.h"

namespace vra {

class DriveReport {
public:
    ~DriveReport();
    void open();  // Das Protokoll der vorigen Fahrt bleibt als testfahrt-vorher.txt erhalten.
    bool isOpen() const { return m_file != nullptr; }
    void write(std::string_view text);

private:
    FILE* m_file = nullptr;
    size_t m_written = 0;
};

std::string formatted(const char* format, ...);

// Laufzeit und Erweiterungen. next: nächstes Glied der Layer-Kette
std::string describeInstance(XrInstance instance, PFN_xrGetInstanceProcAddr next, const XrInstanceCreateInfo& info);
std::string describeViews(const XrApi& api, XrInstance instance, XrSystemId system, XrViewConfigurationType type);
std::string describeSwapchain(const XrSwapchainCreateInfo& info);

}  // namespace vra
