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

// Was das Spiel verlangt. Fragt die Laufzeit absichtlich nichts, denn das Spiel startet gerade erst.
std::string describeGame(const XrInstanceCreateInfo& info);
std::string describeRuntime(XrInstance instance, PFN_xrGetInstanceProcAddr next);
std::string describeViews(const XrApi& api, XrInstance instance, XrSystemId system, XrViewConfigurationType type);
std::string describeSwapchain(const XrSwapchainCreateInfo& info);

}  // namespace vra
