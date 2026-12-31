// Überträgt ein Fenster oder einen Bildschirm samt Mauszeiger (Windows.Graphics.Capture).
#pragma once

#include <memory>

#include "win/common.h"

namespace vra {

struct CaptureTarget {
    HWND window = nullptr;      // entweder ein Fenster ...
    HMONITOR monitor = nullptr; // ... oder ein ganzer Bildschirm
    bool operator==(const CaptureTarget&) const = default;
    explicit operator bool() const { return window || monitor; }
};

// Sichtbarer Bereich des Ziels auf dem Desktop.
RECT targetRect(const CaptureTarget& target);

class Capture {
public:
    Capture();
    ~Capture();

    // Der aufrufende Thread braucht ein initialisiertes COM-Apartment (MTA).
    bool start(ID3D11Device* device, const CaptureTarget& target);
    void stop();
    bool running() const { return m_impl != nullptr; }
    // true, sobald das Ziel nicht mehr existiert (Fenster geschlossen).
    bool closed() const;

    // Neues Bild seit dem letzten Aufruf oder nullptr. width/height: gültiger Bildbereich.
    ComPtr<ID3D11Texture2D> nextFrame(uint32_t& width, uint32_t& height);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace vra
