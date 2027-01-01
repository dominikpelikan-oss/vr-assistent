// Nutzt das Tiefenbild, das das Spiel der Laufzeit mitgibt (XR_KHR_composition_layer_depth): damit das
// Cockpit die Hände verdeckt und damit sich das Lenkrad darin finden lässt.
#pragma once

#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/wheel_finder.h"
#include "win/xr_api.h"

namespace vra {

// Ansicht des Spiels, gegen deren Tiefe die Hände geprüft werden. Siehe glove_shader.h.
struct DepthView {
    ComPtr<ID3D11ShaderResourceView> texture;
    Mat34 toPixel;   // Raum -> (x * w, y * w, w), w = Abstand entlang der Blickrichtung
    float invNear = 0, invScale = 0;  // 1 / Abstand = invNear + invScale * Tiefenwert
    int slice = 0;
    int left = 0, top = 0, right = 0, bottom = 0;  // Ausschnitt, right und bottom gehören nicht mehr dazu
};

class GameDepth {
public:
    enum class State { None, Unusable, Implausible, Ready };  // None: das Spiel gibt keine Tiefe ab

    // Aufrufe des Spiels, aus beliebigen Threads.
    void created(XrSwapchain handle, const XrSwapchainCreateInfo& info);
    void destroyed(const XrApi& api, XrSwapchain handle);
    void acquiring(const XrApi& api, XrSwapchain handle) { releaseHeld(api, handle); }
    void acquired(XrSwapchain handle, uint32_t index);
    // Das Spiel gibt das Bild zurück. Wird es noch gebraucht, geschieht das erst nach dem Zeichnen: true.
    bool hold(XrSwapchain handle);
    void releaseHeld(const XrApi& api, XrSwapchain only = XR_NULL_HANDLE);

    // In jedem Bild: sucht die Tiefe zu den Ansichten des Spiels. space: Lage seines Bezugsraums.
    void update(const XrApi& api, ID3D11Device* device, ID3D11DeviceContext* context, const XrFrameEndInfo& info, const Pose& space);
    State state() const { return m_state; }
    // Je Auge erst die schärfere Ansicht, falls das Spiel vier abgibt. Leer, solange nicht nutzbar.
    std::span<const DepthView> eye(int eye) const;

    // Verkleinertes Bild des linken Auges holen. Es kommt ein paar Bilder später an. image: Lenkwinkel
    // und Lage des Spiels sind schon eingetragen.
    bool capture(ID3D11Device* device, ID3D11DeviceContext* context, const Pose& toGame, float steering, float steeringSpeed);
    std::optional<DepthImage> captured(ID3D11DeviceContext* context);

    static constexpr UINT kCapture = 384;
    static void prepare();  // übersetzt den Shader vorab

private:
    struct Chain {
        XrSwapchainCreateInfo info{};
        uint32_t current = 0;  // zuletzt angefordertes Bild
        bool held = false;
        bool used = false;     // wird als Tiefe abgegeben
        std::vector<ComPtr<ID3D11Texture2D>> images;
        std::vector<ComPtr<ID3D11ShaderResourceView>> views;
        ComPtr<ID3D11Texture2D> copy;  // falls sich die Bilder nicht direkt lesen lassen
        bool failed = false;
    };
    ComPtr<ID3D11ShaderResourceView> view(const XrApi& api, ID3D11Device* device, ID3D11DeviceContext* context, XrSwapchain handle, uint32_t slice);
    bool open(const XrApi& api, ID3D11Device* device, XrSwapchain handle, Chain& chain);

    std::mutex m_mutex;  // schützt m_chains
    std::unordered_map<XrSwapchain, Chain> m_chains;
    State m_state = State::None;
    bool m_plausible = false, m_judged = false;
    std::vector<DepthView> m_eyes[2];
    struct Source {
        Pose eye;  // in space()
        XrFovf fov{};
    } m_left;

    struct Shot {
        ComPtr<ID3D11Texture2D> staging;
        DepthImage image;
        bool pending = false;
    };
    Shot m_shots[3];
    int m_nextShot = 0;
    ComPtr<ID3D11Texture2D> m_small;
    ComPtr<ID3D11RenderTargetView> m_smallView;
    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader> m_ps;
    ComPtr<ID3D11Buffer> m_constants;
    bool m_captureFailed = false;
};

}  // namespace vra
