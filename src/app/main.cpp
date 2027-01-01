// VR-Assistent: Fenster mit Einstellungen, Tastenkürzel und Steuerung der Menü-Sitzung.
#include "win/common.h"

#include <shellapi.h>

#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>
#include <imgui.h>

#include <chrono>
#include <future>

#include "app/menu_session.h"
#include "app/resource.h"
#include "app/system.h"
#include "win/hand_renderer.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace vra {
namespace {

using Clock = std::chrono::steady_clock;

constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kPreviewSize = 560;
enum Hotkey { kHotkeyCenter = 1, kHotkeySource, kHotkeyHands, kHotkeyHeadset };

constexpr ImVec4 kGood{0.35f, 0.85f, 0.45f, 1}, kWarn{0.98f, 0.75f, 0.25f, 1}, kBad{0.95f, 0.40f, 0.35f, 1},
    kIdle{0.60f, 0.62f, 0.68f, 1};

class App {
public:
    int run(HINSTANCE instance, bool startInTray);

private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT handle(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

    bool createWindow(HINSTANCE instance);
    bool createDevice();
    void createBackBuffer();
    void setupStyle();

    void watch();                 // Prozesse, Ziel und Sitzung abgleichen (4x pro Sekunde)
    void updateMouseCage();
    void hotkey(int id);
    void fetchMouse();
    void show();
    void trayMenu();

    void draw();
    void drawStatus();
    void drawMenuTab();
    void drawHandsTab();
    void drawSensorTab();
    void drawHelpTab();
    void drawPreview();
    void renderPreview();
    void statusLine(const char* label, const ImVec4& color, const std::string& text);
    void changeLayer(const wchar_t* argument);
    void changed();

    HWND m_window = nullptr;
    UINT m_showMessage = 0, m_taskbarMessage = 0;
    NOTIFYICONDATAW m_tray{};
    bool m_quit = false;
    bool m_cage = false;  // Maus wird gerade im Bild gehalten

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<IDXGISwapChain> m_swapchain;
    ComPtr<ID3D11RenderTargetView> m_backBuffer;

    Config m_config;
    bool m_unsaved = false;
    Clock::time_point m_changedAt{};

    [[maybe_unused]] std::future<void> m_shaders = std::async(std::launch::async, HandRenderer::prepare);  // läuft neben dem Modell
    HandMesh m_mesh = buildHandMesh();
    LeapSource m_leap;
    std::unique_ptr<MenuSession> m_menu;
    IRacingProcesses m_iracing;
    CaptureTarget m_target;
    std::optional<bool> m_override;  // Strg+Alt+V: Automatik übersteuern
    bool m_wanted = false;
    Clock::time_point m_simulationSince{};
    std::optional<LayerStatus> m_layerStatus;
    bool m_layerSilent = false;      // letztes Rennen: Layer hat sich nicht gemeldet
    LayerInstall m_layerInstall = LayerInstall::Missing;
    std::string m_layerMessage;
    bool m_autostart = false;

    HandRenderer m_previewRenderer;
    bool m_previewOk = false;
    ComPtr<ID3D11Texture2D> m_preview;
    ComPtr<ID3D11ShaderResourceView> m_previewView;
    int m_previewHands = 0;
};

App* g_app = nullptr;

// ---------------------------------------------------------------------------------------------
// Ablaufsteuerung

void App::changed() {
    m_menu->setConfig(m_config);
    m_leap.setMountType(m_config.mount.type);
    m_unsaved = true;
    m_changedAt = Clock::now();
}

void App::watch() {
    const DWORD before = m_iracing.simulation;
    m_iracing = findIRacing();
    if (m_iracing.simulation && !before) {
        m_override.reset();
        m_simulationSince = Clock::now();
        m_layerStatus.reset();
        m_layerSilent = false;
    }

    m_wanted = !m_iracing.simulation && m_override.value_or(m_config.panel.automatic && m_iracing.ui);
    m_menu->setWanted(m_wanted);

    // Im Rennen liest die Layer den Sensor selbst aus, das Programm ruht dann.
    if (m_iracing.simulation) {
        if (m_leap.state() != LeapState::Off) m_leap.stop();
        if (const auto status = readLayerStatus(m_iracing.simulation)) {
            m_layerStatus = status;
            m_layerSilent = false;
        } else if (!m_layerStatus && Clock::now() - m_simulationSince > std::chrono::seconds(45)) {
            m_layerSilent = true;
        }
    } else {
        m_leap.start();
    }

    CaptureTarget target;
    if (m_config.panel.source == PanelSource::IRacing && m_iracing.uiWindow && !IsIconic(m_iracing.uiWindow)) {
        target.window = m_iracing.uiWindow;
    } else {
        const POINT origin{};
        target.monitor = m_iracing.uiWindow ? MonitorFromWindow(m_iracing.uiWindow, MONITOR_DEFAULTTOPRIMARY)
                                            : MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    }
    m_target = target;
    m_menu->setTarget(target);
    updateMouseCage();

    if (m_unsaved && Clock::now() - m_changedAt > std::chrono::milliseconds(250)) {
        m_unsaved = !saveConfig(m_config);
    }
}

void App::updateMouseCage() {
    // Nur einsperren, solange das gezeigte Fenster vorne ist: Alt+Tab befreit die Maus immer.
    const bool active = m_config.panel.keepMouseInside && m_menu->status().visible && m_target &&
                        (m_target.monitor || GetForegroundWindow() == m_target.window);
    if (active) {
        const RECT rect = targetRect(m_target);
        ClipCursor(&rect);
    } else if (m_cage) {
        ClipCursor(nullptr);
    }
    m_cage = active;
}

void App::fetchMouse() {
    if (m_config.panel.source == PanelSource::IRacing && m_iracing.uiWindow) {
        if (IsIconic(m_iracing.uiWindow)) ShowWindow(m_iracing.uiWindow, SW_RESTORE);
        SetForegroundWindow(m_iracing.uiWindow);
        m_target = {m_iracing.uiWindow, nullptr};
    }
    const RECT rect = targetRect(m_target);
    if (rect.right > rect.left) SetCursorPos((rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2);
}

void App::hotkey(int id) {
    switch (id) {
        case kHotkeyCenter:
            if (m_iracing.simulation) return;
            m_menu->recenter();
            fetchMouse();
            break;
        case kHotkeySource:
            m_config.panel.source =
                m_config.panel.source == PanelSource::IRacing ? PanelSource::Desktop : PanelSource::IRacing;
            changed();
            break;
        case kHotkeyHands:
            m_config.hands.enabled = !m_config.hands.enabled;
            changed();
            break;
        case kHotkeyHeadset:
            if (!m_iracing.simulation) m_override = !m_wanted;
            break;
    }
    watch();
}

void App::changeLayer(const wchar_t* argument) {
    const bool ok = runElevated(m_window, argument);
    m_layerInstall = layerInstallState();
    m_layerMessage = ok ? "" : "Das hat nicht geklappt. iRacing beenden und die Windows-Rückfrage mit \"Ja\" bestätigen.";
    if (ok) m_layerSilent = false;
}

// ---------------------------------------------------------------------------------------------
// Oberfläche

void App::statusLine(const char* label, const ImVec4& color, const std::string& text) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(label);
    ImGui::TableNextColumn();
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void App::drawStatus() {
    if (!ImGui::BeginTable("status", 2, ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 9);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);

    statusLine("iRacing", m_iracing.simulation || m_iracing.ui ? kGood : kIdle,
               m_iracing.simulation ? "Simulation läuft" : (m_iracing.ui ? "Hauptmenü ist offen" : "nicht gestartet"));

    const MenuStatus menu = m_menu->status();
    const std::string device = menu.headset.empty() ? menu.runtime : menu.headset + " über " + menu.runtime;
    if (m_iracing.simulation) {
        statusLine("Brille", kGood, "gehört jetzt iRacing");
    } else if (menu.state == MenuStatus::State::Running) {
        statusLine("Brille", menu.visible ? kGood : kWarn,
                   (menu.visible ? "zeigt das Menü (" : "verbunden, wartet auf Anzeige (") + device + ")");
    } else if (menu.state == MenuStatus::State::Waiting) {
        statusLine("Brille", kBad, menu.message);
    } else {
        statusLine("Brille", kIdle, m_wanted ? "wird verbunden ..." : "frei (Strg+Alt+V zeigt den Bildschirm in der Brille)");
    }
    if (menu.captureFailed) {
        statusLine("", kBad, "Windows überträgt kein Bild vom gewählten Fenster. Strg+Alt+D wechselt zum ganzen Bildschirm.");
    }
    if (!menu.runtime.empty() && menu.runtime.find("imax") == std::string::npos) {
        statusLine("", kWarn, "Aktive OpenXR-Laufzeit ist \"" + menu.runtime +
                                  "\". Für die Crystal in Pimax Play \"Pimax OpenXR\" auswählen.");
    }

    const auto leapText = [](LeapState state) -> std::pair<ImVec4, const char*> {
        switch (state) {
            case LeapState::SoftwareMissing: return {kBad, "Ultraleap-Software nicht gefunden (Ultraleap Hand Tracking installieren)"};
            case LeapState::ServiceMissing: return {kBad, "Ultraleap-Dienst läuft nicht"};
            case LeapState::SensorMissing: return {kBad, "kein Sensor angeschlossen"};
            case LeapState::Ready: return {kGood, "Sensor bereit"};
            default: return {kIdle, "inaktiv"};
        }
    };
    if (m_iracing.simulation && m_layerStatus) {
        const auto [color, text] = leapText(static_cast<LeapState>(m_layerStatus->leapState));
        statusLine("Ultraleap", color, text);
    } else {
        const auto [color, text] = leapText(m_leap.state());
        statusLine("Ultraleap", color, text);
    }

    if (m_layerInstall == LayerInstall::Missing) {
        statusLine("Hände in iRacing", kWarn, "nicht eingerichtet (Reiter \"Hände\")");
    } else if (m_iracing.simulation && m_layerStatus) {
        switch (static_cast<LayerState>(m_layerStatus->state)) {
            case LayerState::Running:
                statusLine("Hände in iRacing", kGood, "aktiv, sichtbare Hände: " + std::to_string(m_layerStatus->visibleHands));
                break;
            case LayerState::UnsupportedGraphics:
                statusLine("Hände in iRacing", kBad, "iRacing benutzt nicht Direct3D 11, das wird nicht unterstützt");
                break;
            case LayerState::Failed:
                statusLine("Hände in iRacing", kBad, "Fehler, Einzelheiten stehen in layer.log");
                break;
            default: statusLine("Hände in iRacing", kWarn, "geladen, wartet auf das VR-Bild"); break;
        }
    } else if (m_layerSilent) {
        statusLine("Hände in iRacing", kBad,
                   "Die Layer hat sich in iRacing nicht gemeldet. Entweder lief iRacing nicht im OpenXR-Modus oder der "
                   "Anti-Cheat hat sie blockiert. Startet iRacing nicht mehr in VR, bitte die Layer entfernen (Reiter \"Hände\").");
    } else {
        statusLine("Hände in iRacing", m_layerInstall == LayerInstall::Outdated ? kWarn : kGood,
                   m_layerInstall == LayerInstall::Outdated ? "eingerichtet, aber ältere Version (Reiter \"Hände\")" : "eingerichtet");
    }
    ImGui::EndTable();
}

void App::drawMenuTab() {
    auto& p = m_config.panel;
    bool c = false;
    c |= ImGui::Checkbox("Menü automatisch in der Brille zeigen, sobald iRacing läuft", &p.automatic);
    ImGui::SeparatorText("Bildinhalt");
    int source = static_cast<int>(p.source);
    c |= ImGui::RadioButton("iRacing-Fenster", &source, 0);
    ImGui::SameLine();
    c |= ImGui::RadioButton("Ganzer Bildschirm", &source, 1);
    p.source = static_cast<PanelSource>(source);
    ImGui::TextDisabled("Ist das iRacing-Fenster nicht offen, wird der Bildschirm gezeigt.");
    ImGui::SeparatorText("Leinwand");
    c |= ImGui::SliderFloat("Abstand", &p.distanceM, 0.5f, 5.0f, "%.2f m");
    c |= ImGui::SliderFloat("Breite", &p.widthM, 0.4f, 6.0f, "%.2f m");
    c |= ImGui::SliderFloat("Höhe", &p.heightM, -1.5f, 1.5f, "%.2f m");
    if (ImGui::Button("Vor mir zentrieren")) m_menu->recenter();
    ImGui::SeparatorText("Maus");
    c |= ImGui::Checkbox("Maus im gezeigten Bild festhalten", &p.keepMouseInside);
    ImGui::TextDisabled("Hilft bei mehreren Bildschirmen. Alt+Tab gibt die Maus wieder frei.");
    ImGui::Spacing();
    if (ImGui::Checkbox("Mit Windows starten", &m_autostart)) setAutostart(m_autostart);
    if (c) changed();
}

void App::drawPreview() {
    if (!m_previewOk) return;
    renderPreview();  // nur, solange ein Reiter mit Vorschau offen ist
    ImGui::SeparatorText("Vorschau aus Sicht des Fahrers");
    const float side = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 20);
    ImGui::Image(reinterpret_cast<ImTextureID>(m_previewView.Get()), {side, side});
    if (!m_previewHands) ImGui::TextDisabled("Keine Hände im Sichtfeld des Sensors.");
}

void App::drawHandsTab() {
    ImGui::TextWrapped("Damit die Hände im Rennen erscheinen, wird einmalig eine OpenXR-Layer eingerichtet. "
                       "iRacing lädt sie dann selbst.");
    ImGui::BeginDisabled(m_iracing.simulation != 0);
    if (m_layerInstall != LayerInstall::Installed) {
        if (ImGui::Button(m_layerInstall == LayerInstall::Missing ? "Layer einrichten" : "Layer aktualisieren")) {
            changeLayer(L"--install-layer");
        }
        if (m_layerInstall == LayerInstall::Outdated) ImGui::SameLine();
    }
    if (m_layerInstall != LayerInstall::Missing && ImGui::Button("Layer entfernen")) changeLayer(L"--uninstall-layer");
    ImGui::EndDisabled();
    if (!m_layerMessage.empty()) ImGui::TextColored(kBad, "%s", m_layerMessage.c_str());

    auto& h = m_config.hands;
    bool c = false;
    ImGui::SeparatorText("Darstellung");
    c |= ImGui::Checkbox("Hände anzeigen", &h.enabled);
    int mode = static_cast<int>(h.mode);
    c |= ImGui::RadioButton("Räumlich", &mode, 0);
    ImGui::SameLine();
    c |= ImGui::RadioButton("Flach (falls Hände doppelt erscheinen)", &mode, 1);
    h.mode = static_cast<HandMode>(mode);
    c |= ImGui::ColorEdit3("Akzentfarbe", h.color);
    c |= ImGui::SliderFloat("Helligkeit", &h.brightness, 0.05f, 2.0f, "%.2f");
    c |= ImGui::SliderFloat("Deckkraft", &h.opacity, 0.1f, 1.0f, "%.2f");
    c |= ImGui::SliderFloat("Vorhersage", &h.predictionMs, 0.0f, 50.0f, "%.0f ms");
    ImGui::SetItemTooltip("Gleicht die Verzögerung bei schnellen Bewegungen aus. Zu hohe Werte zittern.");
    const int sizes[] = {512, 768, 1024, 1536};
    if (ImGui::BeginCombo("Auflösung", std::to_string(h.resolution).c_str())) {
        for (const int size : sizes) {
            if (ImGui::Selectable(std::to_string(size).c_str(), size == h.resolution)) {
                h.resolution = size;
                c = true;
            }
        }
        ImGui::EndCombo();
    }
    if (c) changed();
    drawPreview();
}

void App::drawSensorTab() {
    auto& m = m_config.mount;
    bool c = false;
    ImGui::TextUnformatted("Wo ist der Sensor befestigt?");
    int type = static_cast<int>(m.type);
    if (ImGui::RadioButton("Vorne an der Brille", &type, 0) || ImGui::RadioButton("Auf dem Tisch / am Rig, Blick nach oben", &type, 1)) {
        if (type != static_cast<int>(m.type)) {
            m = MountConfig{};
            m.type = static_cast<MountType>(type);
            if (m.type == MountType::Desk) {
                m.yMm = -450;
                m.zMm = -350;
            }
            c = true;
        }
    }
    const bool headset = m.type == MountType::Headset;
    ImGui::SeparatorText(headset ? "Lage relativ zur Augenmitte" : "Lage relativ zum zentrierten Kopf");
    ImGui::TextWrapped("Hände ans Lenkrad legen und die Regler verschieben, bis die virtuellen Hände dort sind, wo du "
                       "deine echten spürst.");
    float forward = -m.zMm;
    c |= ImGui::SliderFloat("nach vorne", &forward, headset ? -50.0f : -300.0f, headset ? 250.0f : 1200.0f, "%.0f mm");
    m.zMm = -forward;
    c |= ImGui::SliderFloat("nach oben", &m.yMm, headset ? -150.0f : -1200.0f, headset ? 150.0f : 300.0f, "%.0f mm");
    c |= ImGui::SliderFloat("nach rechts", &m.xMm, headset ? -150.0f : -600.0f, headset ? 150.0f : 600.0f, "%.0f mm");
    c |= ImGui::SliderFloat("Neigung nach unten", &m.tiltDownDeg, -45.0f, 45.0f, "%.1f°");
    c |= ImGui::SliderFloat("Drehung", &m.yawDeg, -45.0f, 45.0f, "%.1f°");
    c |= ImGui::SliderFloat("Verkippung", &m.rollDeg, -45.0f, 45.0f, "%.1f°");
    c |= ImGui::Checkbox("Sensor ist um 180° gedreht montiert", &m.flipped);
    if (c) changed();
    drawPreview();
}

void App::drawHelpTab() {
    if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
        const char* rows[][2] = {
            {"Strg+Alt+C", "Leinwand vor mir zentrieren und Maus dorthin holen"},
            {"Strg+Alt+D", "Zwischen iRacing-Fenster und ganzem Bildschirm wechseln"},
            {"Strg+Alt+H", "Hände ein- und ausblenden (auch im Rennen)"},
            {"Strg+Alt+V", "Bild in der Brille zeigen oder Brille für andere Programme freigeben"},
        };
        for (const auto& row : rows) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row[0]);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", row[1]);
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (ImGui::Button("Protokoll-Ordner öffnen")) {
        ShellExecuteW(nullptr, L"open", dataFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    ImGui::TextDisabled("VR-Assistent " VRA_VERSION);
}

void App::draw() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::Begin("main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    drawStatus();
    ImGui::Spacing();
    if (ImGui::BeginTabBar("tabs")) {
        const std::pair<const char*, void (App::*)()> tabs[] = {{"Menü in der Brille", &App::drawMenuTab},
                                                                {"Hände", &App::drawHandsTab},
                                                                {"Sensor", &App::drawSensorTab},
                                                                {"Tasten und Hilfe", &App::drawHelpTab}};
        for (const auto& [name, function] : tabs) {
            if (!ImGui::BeginTabItem(name)) continue;
            ImGui::BeginChild("content", {}, ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PushItemWidth(ImGui::GetFontSize() * 14);
            (this->*function)();
            ImGui::PopItemWidth();
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void App::renderPreview() {
    // Festes "Fenster" im Blickfeld eines gedachten, geradeaus schauenden Fahrers.
    HoloWindow view;
    view.pose.p = {0, -0.18f, -0.45f};
    view.halfSize = 0.36f;
    HandFrame frame = m_leap.sample(0);
    m_previewHands = frame.count;
    const Pose sensor = sensorPose(m_config.mount);
    for (Hand& hand : frame.hands) hand = transformHand(sensor, hand);
    m_previewRenderer.render(m_context.Get(), {frame.hands, static_cast<size_t>(frame.count)}, view, {0, 0, 0},
                             m_config.hands, 1.0f, m_preview.Get(), DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, kPreviewSize);
}

// ---------------------------------------------------------------------------------------------
// Fenster und Direct3D

void App::createBackBuffer() {
    ComPtr<ID3D11Texture2D> texture;
    if (SUCCEEDED(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&texture)))) {
        m_device->CreateRenderTargetView(texture.Get(), nullptr, &m_backBuffer);
    }
}

bool App::createDevice() {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = m_window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = E_FAIL;
    for (const D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (FAILED(hr)) {
            hr = D3D11CreateDeviceAndSwapChain(nullptr, type, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &desc,
                                               &m_swapchain, &m_device, nullptr, &m_context);
        }
    }
    if (FAILED(hr)) return false;
    createBackBuffer();

    D3D11_TEXTURE2D_DESC preview{};
    preview.Width = preview.Height = kPreviewSize;
    preview.MipLevels = preview.ArraySize = 1;
    preview.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    preview.SampleDesc.Count = 1;
    preview.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    // ImGui rechnet in sRGB-Werten, daher ohne Umwandlung lesen.
    const CD3D11_SHADER_RESOURCE_VIEW_DESC view(D3D11_SRV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM);
    m_previewOk = SUCCEEDED(m_device->CreateTexture2D(&preview, nullptr, &m_preview)) &&
                  SUCCEEDED(m_device->CreateShaderResourceView(m_preview.Get(), &view, &m_previewView)) &&
                  m_previewRenderer.init(m_device.Get(), m_mesh);
    return true;
}

void App::setupStyle() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    const float scale = ImGui_ImplWin32_GetDpiScaleForHwnd(m_window);
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    style.FrameRounding = style.GrabRounding = 4 * scale;
    style.WindowPadding = {14 * scale, 12 * scale};
    style.FramePadding = {8 * scale, 5 * scale};
    style.ItemSpacing = {8 * scale, 7 * scale};
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    const auto font = std::filesystem::path(windows) / L"Fonts" / L"segoeui.ttf";
    std::error_code ec;
    if (std::filesystem::exists(font, ec)) io.Fonts->AddFontFromFileTTF(font.string().c_str(), 18.0f);
    ImGui_ImplWin32_Init(m_window);
    ImGui_ImplDX11_Init(m_device.Get(), m_context.Get());
}

bool App::createWindow(HINSTANCE instance) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"VrAssistentWindow";
    RegisterClassExW(&wc);
    const float scale = static_cast<float>(GetDpiForSystem()) / 96.0f;
    m_window = CreateWindowExW(0, wc.lpszClassName, L"VR-Assistent", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                               static_cast<int>(720 * scale), static_cast<int>(860 * scale), nullptr, nullptr, instance, nullptr);
    return m_window != nullptr;
}

void App::show() {
    ShowWindow(m_window, IsIconic(m_window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(m_window);
    m_layerInstall = layerInstallState();
}

void App::trayMenu() {
    const HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"Öffnen");
    AppendMenuW(menu, MF_STRING, 2, L"Beenden");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(m_window);
    const int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, m_window, nullptr);
    DestroyMenu(menu);
    if (choice == 1) show();
    if (choice == 2) m_quit = true;
}

LRESULT CALLBACK App::windowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    return g_app->handle(window, message, wparam, lparam);
}

LRESULT App::handle(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(window, message, wparam, lparam)) return 1;
    if (message == m_showMessage && message) {
        show();
        return 0;
    }
    if (message == m_taskbarMessage && message) {  // Explorer wurde neu gestartet
        Shell_NotifyIconW(NIM_ADD, &m_tray);
        return 0;
    }
    switch (message) {
        case WM_SIZE:
            if (m_swapchain && wparam != SIZE_MINIMIZED) {
                m_backBuffer.Reset();
                m_swapchain->ResizeBuffers(0, LOWORD(lparam), HIWORD(lparam), DXGI_FORMAT_UNKNOWN, 0);
                createBackBuffer();
            }
            return 0;
        case WM_HOTKEY: hotkey(static_cast<int>(wparam)); return 0;
        case WM_CLOSE:  // Schließen legt das Programm in den Infobereich
            ShowWindow(window, SW_HIDE);
            return 0;
        case WM_ENDSESSION:
            if (wparam && m_unsaved) saveConfig(m_config);
            return 0;
        case WM_DESTROY: m_quit = true; return 0;
        case kTrayMessage:
            if (LOWORD(lparam) == WM_LBUTTONUP) show();
            if (LOWORD(lparam) == WM_RBUTTONUP) trayMenu();
            return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

int App::run(HINSTANCE instance, bool startInTray) {
    g_app = this;
    m_showMessage = RegisterWindowMessageW(L"VrAssistentShow");
    m_taskbarMessage = RegisterWindowMessageW(L"TaskbarCreated");
    if (!createWindow(instance) || !createDevice()) {
        MessageBoxW(nullptr, L"Direct3D 11 konnte nicht gestartet werden. Bitte den Grafiktreiber aktualisieren.",
                    L"VR-Assistent", MB_ICONERROR);
        return 1;
    }
    setupStyle();

    m_tray.cbSize = sizeof(m_tray);
    m_tray.hWnd = m_window;
    m_tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_tray.uCallbackMessage = kTrayMessage;
    m_tray.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wcscpy_s(m_tray.szTip, L"VR-Assistent");
    Shell_NotifyIconW(NIM_ADD, &m_tray);

    const std::pair<int, UINT> keys[] = {{kHotkeyCenter, 'C'}, {kHotkeySource, 'D'}, {kHotkeyHands, 'H'}, {kHotkeyHeadset, 'V'}};
    for (const auto& [id, key] : keys) {
        if (!RegisterHotKey(m_window, id, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, key)) {
            logLine("Tastenkürzel Strg+Alt+%c ist schon belegt", static_cast<char>(key));
        }
    }

    m_config = loadConfig();
    m_autostart = autostartEnabled();
    m_layerInstall = layerInstallState();
    m_leap.setMountType(m_config.mount.type);
    m_menu = std::make_unique<MenuSession>(m_leap, m_mesh);
    m_menu->setConfig(m_config);
    watch();
    if (!startInTray) show();

    Clock::time_point nextWatch{}, nextDraw{};
    while (!m_quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const auto now = Clock::now();
        if (now >= nextWatch) {
            watch();
            nextWatch = now + std::chrono::milliseconds(250);
        }
        const bool visible = IsWindowVisible(m_window) && !IsIconic(m_window) && m_backBuffer;
        if (visible && now >= nextDraw) {
            // Während des Rennens reicht ein träges Fenster, die Grafikkarte gehört dem Spiel.
            nextDraw = now + std::chrono::milliseconds(m_iracing.simulation ? 250 : 16);
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            draw();
            ImGui::Render();
            const float clear[4] = {0.06f, 0.06f, 0.07f, 1};
            m_context->OMSetRenderTargets(1, m_backBuffer.GetAddressOf(), nullptr);
            m_context->ClearRenderTargetView(m_backBuffer.Get(), clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            m_swapchain->Present(0, 0);
        }
        const auto next = visible ? std::min(nextWatch, nextDraw) : nextWatch;
        const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(next - Clock::now()).count();
        if (wait > 0) MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(wait), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }

    if (m_cage) ClipCursor(nullptr);
    if (m_unsaved) saveConfig(m_config);
    m_menu.reset();
    m_leap.stop();
    Shell_NotifyIconW(NIM_DELETE, &m_tray);
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return 0;
}

}  // namespace
}  // namespace vra

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    using namespace vra;
    openLog(L"app.log");
    const std::wstring_view args = commandLine;
    if (args == L"--install-layer") return installLayer() ? 0 : 1;
    if (args == L"--uninstall-layer") return uninstallLayer() ? 0 : 1;

    const HANDLE mutex = CreateMutexW(nullptr, FALSE, L"VrAssistentSingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        AllowSetForegroundWindow(ASFW_ANY);
        PostMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"VrAssistentShow"), 0, 0);
        return 0;
    }
    logLine("VR-Assistent " VRA_VERSION " gestartet");
    auto app = std::make_unique<App>();
    const int result = app->run(instance, args.find(L"--tray") != std::wstring_view::npos);
    logLine("VR-Assistent beendet");
    return result;
}
