// VR-Assistent: Fenster mit Einstellungen, Tastenkürzel und Steuerung der Menü-Sitzung.
#include "win/common.h"

#include <shellapi.h>

#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>
#include <imgui.h>

#include <chrono>
#include <fstream>
#include <future>

#include "app/menu_session.h"
#include "app/pad_keys.h"
#include "app/resource.h"
#include "app/setup.h"
#include "app/system.h"
#include "app/voice_control.h"
#include "app/wheel_button.h"
#include "core/calibration.h"
#include "core/driver_hand.h"
#include "win/hand_renderer.h"
#include "win/pad_image.h"
#include "win/pad_input.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace vra {
namespace {

using Clock = std::chrono::steady_clock;

constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kShowMessage = WM_APP + 2;  // wParam: 0 = Hände, 1 = Buttonbox; lParam: zeigen
constexpr UINT kPreviewSize = 560;
enum Hotkey { kHotkeyCenter = 1, kHotkeySource, kHotkeyHands, kHotkeyHeadset, kHotkeyWheel, kHotkeyPad, kHotkeyPadAlign, kHotkeyCalibrate, kHotkeyNudge = 100 };

// Tasten zum Ausrichten von Lenkrad oder Buttonbox (mit Strg+Alt), nur solange ausgerichtet wird.
struct Nudge {
    UINT key;
    float Placement::*value;
    float step;
};
constexpr Nudge kNudges[] = {
    {VK_LEFT, &Placement::xMm, -5},        {VK_RIGHT, &Placement::xMm, 5},
    {VK_DOWN, &Placement::yMm, -5},        {VK_UP, &Placement::yMm, 5},
    {VK_NEXT, &Placement::zMm, 5},         {VK_PRIOR, &Placement::zMm, -5},
    {VK_END, &Placement::tiltDeg, -1},     {VK_HOME, &Placement::tiltDeg, 1},
    {VK_OEM_MINUS, &Placement::sizePercent, -1}, {VK_OEM_PLUS, &Placement::sizePercent, 1},
    {VK_SUBTRACT, &Placement::sizePercent, -1}, {VK_ADD, &Placement::sizePercent, 1},
};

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
    void drawSetupTab();
    void drawCalibration();
    void drawMenuTab();
    void drawHandsTab();
    void drawSensorTab();
    void drawWheelTab();
    void drawPadTab();
    void drawPadKeys();
    void drawPadFunction();
    void drawPadShelf();
    void drawPadAlign();
    void dragPad(int slot);
    void catchSignal();
    bool updatePadImage();
    void drawVoiceTab();
    void updateVoice();
    void drawHelpTab();
    void drawPreview(bool withWheel = false);
    void renderPreview(bool withWheel);
    void setOutline(bool on);
    void setPadAlign(bool on);
    void updateNudgeKeys();
    void collectTaps();
    void calibrate();
    void startCalibration(bool on);
    void searchWheel();
    void useWheel(const FoundWheel& found);
    void writeReport();
    Placement& alignedPlacement() {
        return m_config.pad.align ? static_cast<Placement&>(m_config.pad.place) : m_config.wheel.cars[m_wheelCar];
    }
    std::string drivenName() const { return m_iracing.simulation && m_layerStatus ? m_layerStatus->car : ""; }
    int drivenCar() const { return m_config.wheel.indexOf(drivenName()); }  // -1: nicht im Auto oder Lenkrad unbekannt
    DepthState depthState() const { return m_iracing.simulation && m_layerStatus ? static_cast<DepthState>(m_layerStatus->depth) : DepthState::None; }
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

    // Punkte im Reiter "Einrichten", sortiert wie dort.
    enum class Fix { None, Layer, Runtime, LeapService, Depth, Arms, Calibrate, Outline, NumLock, Speech };
    struct Check {
        std::string name;
        ImVec4 color;
        std::string text;
        const char* button = nullptr;
        Fix fix = Fix::None;
    };
    std::vector<Check> checks() const;
    void repair(Fix fix);
    SetupFacts m_setup;
    Clock::time_point m_nextSetup{};
    std::string m_busyKeys;   // Tastenkürzel, die ein anderes Programm belegt
    bool m_elevated = false;  // iRacing läuft mit Adminrechten, dieses Programm nicht
    std::string m_repairMessage, m_reportMessage;

    Calibrator m_guide;
    double m_epoch = clockSeconds();
    uint32_t m_samplesSeen = 0;
    float m_standing = 0;     // seit wann das Auto mit sichtbaren Händen steht
    bool m_offered = false;   // in diesem Rennen schon von selbst begonnen
    bool m_confirm = false;   // Der Umriss wurde von der Kalibrierung gesetzt und soll geprüft werden
    Hint m_hint = Hint::None; // steht gerade in der Brille

    // Suche nach dem Lenkrad im Spiel, siehe wheel_finder.h.
    WheelFinder m_finder;
    std::string m_finderCar;      // für dieses Auto
    uint32_t m_depthSeen = 0;
    struct Search {
        std::optional<FoundWheel> found;
        std::string log;
    };
    std::future<Search> m_search;
    Clock::time_point m_nextSearch{};
    int m_searchFails = 0;
    bool m_wheelFound = false;    // in diesem Rennen schon gelungen

    HandRenderer m_previewRenderer;
    bool m_previewOk = false;
    ComPtr<ID3D11Texture2D> m_preview;
    ComPtr<ID3D11ShaderResourceView> m_previewView;
    int m_previewHands = 0;
    DriverHand m_previewHand[2];
    int m_wheelCar = 0;        // im Reiter "Lenkrad" gewähltes Auto
    bool m_nudgeKeys = false;  // Tasten zum Ausrichten sind belegt

    ComPtr<ID3D11ShaderResourceView> m_padViews[2];  // Bild der Buttonbox: normal, alle Tasten gedrückt
    std::optional<PadConfig> m_padDrawn;
    int m_padSlot = 7;  // im Reiter "Buttonbox" gewählte Taste oder Platz in der Ablage
    uint32_t m_padPressed = 0;
    bool m_padFull = false;     // Hinweis: Ablage ist voll
    bool m_padNaming = false;   // neue Funktion: Cursor ins Namensfeld setzen
    bool m_padCatching = false; // wartet auf die Taste, die in iRacing schon belegt ist
    PadKeys m_padKeys;

    VoiceControl m_voice;
    WheelButton m_wheelButton;
    Clock::time_point m_voiceSeen{};  // Reiter "Sprache" zuletzt gezeichnet
    std::vector<PadTap> m_taps;  // seit Beginn des Ausrichtens, je Taste der letzte Druck
    uint32_t m_tapsSeen = 0;
};

App* g_app = nullptr;

// ---------------------------------------------------------------------------------------------
// Ablaufsteuerung

void App::changed() {
    m_menu->setConfig(m_config);
    m_leap.setMountType(m_config.mount.type);
    m_padKeys.update(m_config.pad, m_iracing.simulation);
    updateVoice();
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
        m_guide.clear();
        m_samplesSeen = 0;
        m_offered = false;
        m_elevated = runsElevated(m_iracing.simulation);
        if (m_elevated) logLine("iRacing läuft mit Adminrechten, Tasten kommen hier nicht an");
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

    if (drivenCar() >= 0) m_wheelCar = drivenCar();
    if (before && !m_iracing.simulation && m_config.wheel.outline) setOutline(false);
    if (before && !m_iracing.simulation && m_config.pad.align) setPadAlign(false);
    collectTaps();
    searchWheel();
    calibrate();
    m_padKeys.update(m_config.pad, m_iracing.simulation);
    updateVoice();
    if (!m_iracing.simulation && IsWindowVisible(m_window) && Clock::now() >= m_nextSetup) {
        m_setup = readSetup();
        m_nextSetup = Clock::now() + std::chrono::seconds(3);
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

// Die Erkennung steht bereit, solange ein Rennen läuft oder der Reiter "Sprache" offen ist.
void App::updateVoice() {
    const VoiceConfig& voice = m_config.voice;
    const bool talkKey = std::any_of(std::begin(m_config.pad.buttons), std::begin(m_config.pad.buttons) + kPadKeys, [](const PadButton& b) { return b.command == kPadTalk; });
    const bool open = Clock::now() - m_voiceSeen < std::chrono::seconds(20);
    const bool ready = open || (m_iracing.simulation && (talkKey || !voice.device.empty()));
    m_voice.update(m_config, m_iracing.simulation, ready);
    m_wheelButton.watch(voice.enabled && ready && !voice.device.empty() ? std::optional(WheelKnob{voice.device, voice.deviceName, voice.button}) : std::nullopt);
}

void App::setOutline(bool on) {
    m_config.wheel.outline = on;
    if (on) {
        m_config.wheel.cars[m_wheelCar].enabled = true;
        m_config.pad.align = false;
    }
    changed();
    updateNudgeKeys();
}

void App::setPadAlign(bool on) {
    m_config.pad.align = on;
    if (on) {
        m_config.pad.enabled = true;
        m_config.wheel.outline = false;
        m_taps.clear();
        m_tapsSeen = m_layerStatus ? m_layerStatus->tapCount : 0;
    }
    changed();
    updateNudgeKeys();
}

// Wertet die Tastendrücke aus, die die Layer beim Ausrichten meldet.
void App::collectTaps() {
    if (!m_config.pad.align || !m_layerStatus) return;
    const uint32_t count = m_layerStatus->tapCount;
    if (count == m_tapsSeen) return;
    if (count < m_tapsSeen) m_tapsSeen = 0;  // iRacing wurde neu gestartet
    for (uint32_t n = std::max(m_tapsSeen, count > kLayerTaps ? count - kLayerTaps : 0); n < count; ++n) {
        const LayerTap& t = m_layerStatus->taps[n % kLayerTaps];
        std::erase_if(m_taps, [&](const PadTap& old) { return old.key == t.key; });
        m_taps.push_back({t.key, {t.x, t.y, t.z}});
    }
    m_tapsSeen = count;
    m_config.pad.place = fitPad(m_config.pad.place, m_taps);
    m_config = Config::parse(m_config.serialize());  // begrenzt auf die erlaubten Werte
    changed();
    m_unsaved = !saveConfig(m_config);
}

// Füttert die Selbstkalibrierung mit den Messungen der Layer und sagt dem Fahrer, was er tun soll.
void App::calibrate() {
    Hint wanted = Hint::None;
    if (!m_iracing.simulation || !m_layerStatus) {
        m_guide.stop();
        m_confirm = false;
        m_hint = wanted;
        return;
    }
    const LayerStatus& s = *m_layerStatus;
    const float now = static_cast<float>(clockSeconds() - m_epoch);
    bool moved = false;
    if (s.sampleCount < m_samplesSeen) m_samplesSeen = 0;  // iRacing wurde neu gestartet
    for (uint32_t n = std::max(m_samplesSeen, s.sampleCount > kLayerSamples ? s.sampleCount - kLayerSamples : 0); n < s.sampleCount; ++n) {
        const LayerSample& in = s.samples[n % kLayerSamples];
        const Pose head{{in.head[0], in.head[1], in.head[2], in.head[3]}, {in.head[4], in.head[5], in.head[6]}};
        if (in.recentered) {
            m_guide.recentered(head, m_config);
            moved = true;
            continue;
        }
        SteerSample sample;
        sample.seconds = static_cast<float>(in.seconds - m_epoch);
        sample.steering = in.steering;
        sample.head = head;
        for (int side = 0; side < 2; ++side) sample.hands[side] = {in.grip[side], {in.point[side][0], in.point[side][1], in.point[side][2]}};
        m_guide.add(sample);
    }
    m_samplesSeen = s.sampleCount;

    // Wer noch nicht kalibriert hat und im Auto steht, wird von selbst durchgeführt.
    if (!s.driving || s.speed > 0.5f || !s.visibleHands) m_standing = now;
    if (m_config.offerCalibration && !m_config.wheel.real.known && !m_offered && !m_guide.active() && now - m_standing > 3) {
        logLine("Kalibrierung beginnt von selbst");
        m_guide.start(now, true);
        m_offered = true;
    }
    const Hint before = m_guide.hint();
    const Calibrator::Result result = m_guide.update(m_config, drivenCar(), now);
    if (m_guide.hint() != before && (m_guide.hint() == Hint::Done || m_guide.hint() == Hint::Failed)) {
        const RealWheel& w = m_config.wheel.real;
        logLine("Kalibrierung %s: Lenkrad %.0f %.0f %.0f mm, Neigung %.1f, Drehung %.1f; Sensor %.0f %.0f %.0f mm, %.1f %.1f %.1f%s%s",
                result.finished ? "fertig" : "gescheitert", w.xMm, w.yMm, w.zMm, w.tiltDeg, w.yawDeg, m_config.mount.xMm, m_config.mount.yMm,
                m_config.mount.zMm, m_config.mount.tiltDownDeg, m_config.mount.yawDeg, m_config.mount.rollDeg,
                m_config.mount.flipped ? ", gedreht montiert" : "", m_config.wheel.steeringReversed ? ", Lenkwinkel umgekehrt" : "");
        std::ofstream file(dataFolder() / L"kalibrierung.txt", std::ios::binary);
        file << m_guide.describe();
    }
    if (result.changed || moved) changed();
    constexpr float kRolling = 3;  // m/s
    // Findet das Programm das Lenkrad im Spiel selbst, braucht niemand den Umriss zu prüfen.
    if (result.aligned && s.speed < kRolling && !(m_config.wheel.find && depthState() == DepthState::Ready)) {
        setOutline(true);
        m_confirm = true;
    }
    m_confirm &= m_config.wheel.outline;
    if (m_confirm && s.speed > kRolling) setOutline(false);  // nicht beim Fahren im Blick stehen

    wanted = m_guide.hint();
    if (m_guide.active() && m_guide.patient() && s.speed > kRolling) wanted = Hint::None;
    if (wanted == Hint::None && m_confirm) wanted = Hint::Outline;
    if (wanted != Hint::None || m_hint != Hint::None) sendHint(m_iracing.simulation, static_cast<int>(wanted), m_guide.progress());
    m_hint = wanted;
}

// Sucht das Lenkrad im Tiefenbild des Spiels, solange das Auto steht und gelenkt wird.
void App::searchWheel() {
    const std::string car = drivenName();
    if (car != m_finderCar) {
        m_finder.clear();
        m_finderCar = car;
        m_searchFails = 0;
        m_wheelFound = false;
        m_nextSearch = {};
    }
    if (m_search.valid()) {
        if (m_search.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        const Search result = m_search.get();
        logLine("%s", result.log.c_str());
        if (car != m_finderCar || car.empty()) return;
        if (result.found) {
            useWheel(*result.found);
        } else {
            ++m_searchFails;
        }
        // Danach ab und zu nachsehen, falls der Sitz verstellt wurde.
        m_nextSearch = Clock::now() + std::chrono::seconds(result.found ? 60 : m_searchFails < 4 ? 2 : 120);
        return;
    }
    if (car.empty() || !m_config.wheel.find || depthState() != DepthState::Ready || m_layerStatus->speed > 1 || m_config.wheel.outline ||
        Clock::now() < m_nextSearch) {
        return;
    }
    for (DepthImage& image : fetchDepth(m_iracing.simulation, m_depthSeen)) m_finder.add(std::move(image));
    if (!m_finder.ready()) return;
    m_search = std::async(std::launch::async, [finder = std::make_shared<WheelFinder>(std::move(m_finder))] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Search search;
        search.found = findWheel(finder->images(), &search.log);
        return search;
    });
    m_finder.clear();
}

void App::useWheel(const FoundWheel& found) {
    m_wheelFound = true;
    int car = drivenCar();
    const bool known = car >= 0 && m_config.wheel.cars[car].found;
    if (car < 0) {
        if (!found.grips) return;  // Lage ohne Form nützt nur bei Lenkrädern, die das Programm kennt
        auto& cars = m_config.wheel.cars;
        if (static_cast<int>(cars.size()) >= kMaxCars) cars.erase(cars.begin() + kKnownCars);
        cars.emplace_back().car = m_finderCar;
        car = static_cast<int>(cars.size()) - 1;
    }
    WheelPlacement& w = m_config.wheel.cars[car];
    const WheelPlacement& n = found.place;
    m_config.wheel.steeringReversed = found.steeringReversed;
    const float moved = length(Vec3{n.xMm, n.yMm, n.zMm} - Vec3{w.xMm, w.yMm, w.zMm}), tilted = std::fabs(n.tiltDeg - w.tiltDeg) + std::fabs(n.yawDeg - w.yawDeg);
    if (known && moved < 3 && tilted < 1) return;  // wie gehabt, kein Grund zu wackeln
    const bool enabled = !known || w.enabled;
    const std::string name = w.car;
    const float size = found.grips ? 100 : w.sizePercent;
    w = n;
    w.car = name;
    w.enabled = enabled;
    w.sizePercent = size;
    completeShape(w);
    logLine("Lenkrad im Spiel gefunden: %s, %.0f %.0f %.0f mm, Neigung %.1f, Drehung %.1f", w.car.c_str(), w.xMm, w.yMm, w.zMm, w.tiltDeg, w.yawDeg);
    m_wheelCar = car;
    changed();
}

void App::startCalibration(bool on) {
    if (on) {
        if (m_config.wheel.outline) setOutline(false);
        m_guide.start(static_cast<float>(clockSeconds() - m_epoch));
    } else {
        m_guide.stop();
    }
    m_offered = true;
}

void App::updateNudgeKeys() {
    const bool on = m_config.wheel.outline || m_config.pad.align;
    if (on == m_nudgeKeys) return;
    m_nudgeKeys = on;
    for (int i = 0; i < static_cast<int>(std::size(kNudges)); ++i) {
        if (!on) {
            UnregisterHotKey(m_window, kHotkeyNudge + i);
        } else if (!RegisterHotKey(m_window, kHotkeyNudge + i, MOD_CONTROL | MOD_ALT, kNudges[i].key)) {
            logLine("Taste %u zum Ausrichten ist schon belegt", kNudges[i].key);
        }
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
        case kHotkeyWheel:
            if (m_iracing.simulation) setOutline(!m_config.wheel.outline && drivenCar() >= 0);
            break;
        case kHotkeyPad:
            m_config.pad.enabled = !m_config.pad.enabled;
            if (!m_config.pad.enabled && m_config.pad.align) setPadAlign(false);
            changed();
            break;
        case kHotkeyPadAlign:
            if (m_iracing.simulation) setPadAlign(!m_config.pad.align && m_layerStatus.has_value());
            break;
        case kHotkeyCalibrate:
            if (m_iracing.simulation && m_layerStatus) startCalibration(!m_guide.active());
            break;
        default:
            if (id >= kHotkeyNudge && id < kHotkeyNudge + static_cast<int>(std::size(kNudges))) {
                const Nudge& nudge = kNudges[id - kHotkeyNudge];
                alignedPlacement().*nudge.value += nudge.step;
                m_config = Config::parse(m_config.serialize());  // begrenzt auf die erlaubten Werte
                changed();
                m_unsaved = !saveConfig(m_config);  // sofort, damit das Bild der Taste folgt
            }
            return;
    }
    watch();
}

void App::changeLayer(const wchar_t* argument) {
    const bool ok = runElevated(m_window, argument);
    m_layerInstall = layerInstallState();
    m_layerMessage = ok ? "" : "Das hat nicht geklappt. iRacing beenden und die Windows-Rückfrage mit \"Ja\" bestätigen.";
    if (ok) m_layerSilent = false;
}

std::vector<App::Check> App::checks() const {
    std::vector<Check> list;
    const auto add = [&list](Check check) { list.push_back(std::move(check)); };
    const bool racing = m_iracing.simulation != 0;

    const std::string runtime = m_setup.runtime.empty() ? "keine" : m_setup.runtime;
    if (m_setup.runtimePimax) {
        add({"OpenXR-Laufzeit", kGood, "Pimax ist eingestellt (" + runtime + ")"});
    } else if (m_setup.runtimeOverridden) {
        add({"OpenXR-Laufzeit", kBad, "Die Umgebungsvariable XR_RUNTIME_JSON erzwingt " + runtime + ". Bitte in Windows löschen."});
    } else if (m_setup.pimaxFound) {
        add({"OpenXR-Laufzeit", kBad, "Eingestellt ist " + runtime + ", gebraucht wird die von Pimax.", "Auf Pimax umstellen", Fix::Runtime});
    } else {
        add({"OpenXR-Laufzeit", kBad, "Eingestellt ist " + runtime + ". Bitte in Pimax Play die OpenXR-Laufzeit von Pimax auswählen."});
    }

    const auto leap = racing && m_layerStatus ? static_cast<LeapState>(m_layerStatus->leapState) : m_leap.state();
    switch (leap) {
        case LeapState::Ready: add({"Ultraleap-Sensor", kGood, "bereit"}); break;
        case LeapState::SensorMissing: add({"Ultraleap-Sensor", kBad, "Kein Sensor gefunden. Bitte das USB-Kabel prüfen."}); break;
        case LeapState::ServiceMissing: add({"Ultraleap-Sensor", kBad, "Der Dienst von Ultraleap läuft nicht.", "Dienst starten", Fix::LeapService}); break;
        case LeapState::SoftwareMissing: add({"Ultraleap-Sensor", kBad, "Die Software \"Ultraleap Hand Tracking\" fehlt. Bitte installieren."}); break;
        default: add({"Ultraleap-Sensor", kIdle, "wird geprüft ..."}); break;
    }

    if (m_layerInstall == LayerInstall::Installed) {
        add({"Hände in iRacing", kGood, "eingerichtet"});
    } else {
        const bool missing = m_layerInstall == LayerInstall::Missing;
        add({"Hände in iRacing", missing ? kBad : kWarn, missing ? "Die Layer ist noch nicht eingerichtet." : "Die eingerichtete Layer ist älter als das Programm.",
             missing ? "Einrichten" : "Aktualisieren", Fix::Layer});
    }

    if (!m_setup.iracingOpenXr) {
        add({"iRacing in OpenXR", kWarn, "iRacing lief auf diesem Rechner noch nie im OpenXR-Modus. Bitte einmal so starten."});
    } else if (m_setup.iracingDepth == 0) {
        add({"iRacing in OpenXR", kWarn, "iRacing gibt sein Tiefenbild nicht weiter. Mit ihm findet das Programm das Lenkrad selbst, und das Cockpit verdeckt die Hände in jedem Auto.",
             "Einschalten", Fix::Depth});
    } else {
        const char* const text[] = {"wurde schon benutzt", "Das Tiefenbild von iRacing ist nicht lesbar, es geht auch ohne.",
                                    "Das Tiefenbild von iRacing wird geprüft ...", "läuft, das Tiefenbild wird genutzt"};
        add({"iRacing in OpenXR", kGood, text[static_cast<int>(depthState()) & 3]});
    }
    if (m_config.armsHidden) {
        add({"Arme des Fahrers", kGood, "in iRacing abgeschaltet"});
    } else {
        add({"Arme des Fahrers", kWarn, "In iRacing unter Options > Graphics die Arme des Fahrers abschalten. Das kann nur iRacing selbst.", "Ist erledigt", Fix::Arms});
    }

    const RealWheel& real = m_config.wheel.real;
    if (m_guide.active()) {
        add({"Kalibrierung", kWarn, std::string(hintText(m_guide.hint()).title) + ", " + std::to_string(m_guide.progress()) + " %"});
    } else if (real.known) {
        char text[96];
        std::snprintf(text, sizeof(text), "Dein Lenkrad steht %.0f cm vor und %.0f cm unter den Augen.", -real.zMm / 10, -real.yMm / 10);
        add({"Kalibrierung", kGood, text});
    } else if (racing && m_layerStatus) {
        add({"Kalibrierung", kWarn, "Im stehenden Auto beide Hände ans Lenkrad legen und lenken.", "Jetzt beginnen", Fix::Calibrate});
    } else {
        add({"Kalibrierung", kWarn, "Beginnt von selbst, sobald du in iRacing im Auto sitzt und der Sensor deine Hände sieht."});
    }
    // Vor dem Rennen ist noch offen, ob ein Tiefenbild kommt; dann gilt, was in den Einstellungen von iRacing steht.
    const DepthState depth = depthState();
    const bool searching = m_config.wheel.find && m_setup.iracingDepth != 0 &&
                           (!racing || !m_layerStatus || depth == DepthState::Ready || depth == DepthState::Implausible);
    for (int car = 0; car < static_cast<int>(m_config.wheel.cars.size()); ++car) {
        if (m_config.wheel.cars[car].found) {
            add({m_config.wheel.cars[car].shape->name, kGood, "Lenkrad im Spiel gefunden"});
        } else if (m_config.wheel.cars[car].enabled) {
            add({wheelShape(car).name, kGood, "Lenkrad im Spiel ist ausgerichtet"});
        } else if (searching) {
            add({wheelShape(car).name, kIdle, "Lenkrad im Spiel findet das Programm, sobald du im stehenden Auto lenkst."});
        } else if (drivenCar() == car && real.known) {
            add({wheelShape(car).name, kWarn, "Lenkrad im Spiel noch nicht ausgerichtet.", "Umriss zeigen", Fix::Outline});
        } else {
            add({wheelShape(car).name, kWarn, real.known ? "Lenkrad im Spiel noch nicht ausgerichtet: ins Auto setzen und Strg+Alt+L drücken."
                                                          : "Lenkrad im Spiel noch nicht ausgerichtet, das folgt nach der Kalibrierung."});
        }
    }
    if (m_config.pad.enabled) {
        if (m_setup.numLock) {
            add({"Nummernpad", kGood, "Num-Taste ist an"});
        } else {
            add({"Nummernpad", kWarn, "Die Num-Taste ist aus, deshalb schickt das Pad Pfeiltasten statt Ziffern.", "Einschalten", Fix::NumLock});
        }
    }
    if (m_config.voice.enabled) {
        using State = VoiceStatus::State;
        const State state = m_voice.status().state;
        if (state == State::NoLanguage) {
            add({"Sprachsteuerung", kWarn, "In Windows fehlt die deutsche Spracherkennung. Unter Zeit und Sprache > Sprache das deutsche Sprachpaket mit "
                 "\"Spracherkennung\" laden.", "Einstellungen öffnen", Fix::Speech});
        } else if (state == State::NoMicrophone) {
            add({"Sprachsteuerung", kWarn, "Windows findet kein Mikrofon."});
        } else if (state == State::Failed) {
            add({"Sprachsteuerung", kWarn, "Die Spracherkennung von Windows startet nicht, siehe app.log."});
        }
    }
    if (m_elevated) add({"Adminrechte", kBad, "iRacing läuft als Administrator, der VR-Assistent nicht. Tastenkürzel wirken dann im Rennen nicht."});
    if (!m_busyKeys.empty()) add({"Tastenkürzel", kWarn, "Von einem anderen Programm belegt:" + m_busyKeys});
    return list;
}

void App::repair(Fix fix) {
    bool ok = true;
    switch (fix) {
        case Fix::Layer: changeLayer(L"--install-layer"); return;
        case Fix::Runtime: ok = runElevated(m_window, L"--use-pimax"); break;
        case Fix::LeapService: ok = runElevated(m_window, L"--start-leap"); break;
        case Fix::Depth: ok = !m_iracing.simulation && setIRacingDepth(true); break;
        case Fix::Arms:
            m_config.armsHidden = true;
            changed();
            break;
        case Fix::Calibrate: startCalibration(true); break;
        case Fix::Outline: setOutline(true); break;
        case Fix::NumLock: switchNumLock(); break;
        case Fix::Speech: ShellExecuteW(nullptr, L"open", L"ms-settings:regionlanguage", nullptr, nullptr, SW_SHOWNORMAL); return;
        default: break;
    }
    m_repairMessage = ok ? "" : "Das hat nicht geklappt. iRacing beenden und die Windows-Rückfrage mit \"Ja\" bestätigen.";
    m_nextSetup = {};
}

void App::writeReport() {
    std::string status;
    for (const Check& check : checks()) status += check.name + ": " + check.text + "\n";
    const auto path = saveReport(status);
    m_reportMessage = path.empty() ? "Der Bericht ließ sich nicht schreiben." : "Gespeichert als Bericht.txt";
    if (path.empty()) return;
    const std::wstring argument = L"/select,\"" + path.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", argument.c_str(), nullptr, SW_SHOWNORMAL);
}

// ---------------------------------------------------------------------------------------------
// Oberfläche

void App::drawSetupTab() {
    ImGui::TextWrapped("Grün ist erledigt. Beim Rest hilft der Knopf oder der Hinweis.");
    const auto list = checks();
    if (ImGui::BeginTable("checks", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 11);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        for (size_t i = 0; i < list.size(); ++i) {
            const Check& check = list[i];
            ImGui::PushID(static_cast<int>(i));
            statusLine(check.name.c_str(), check.color, check.text);
            if (check.button) {
                // Was iRacing gerade benutzt, lässt sich nicht ändern.
                ImGui::BeginDisabled(m_iracing.simulation && (check.fix == Fix::Layer || check.fix == Fix::Runtime || check.fix == Fix::Depth));
                if (ImGui::Button(check.button)) repair(check.fix);
                ImGui::EndDisabled();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    for (const std::string& message : {m_layerMessage, m_repairMessage}) {
        if (!message.empty()) ImGui::TextColored(kBad, "%s", message.c_str());
    }
    ImGui::SeparatorText("Nach der ersten Fahrt");
    ImGui::TextWrapped("Der Bericht fasst alle Protokolle in einer Datei zusammen: was iRacing und Pimax liefern und wie die Kalibrierung lief. "
                       "Namen von Fahrern stehen nicht darin. Damit lässt sich klären, was noch hakt.");
    if (ImGui::Button("Bericht speichern")) writeReport();
    if (!m_reportMessage.empty()) {
        ImGui::SameLine();
        ImGui::TextUnformatted(m_reportMessage.c_str());
    }
}

void App::drawCalibration() {
    ImGui::SeparatorText("Kalibrieren durch Lenken");
    ImGui::TextWrapped("Hände ans Lenkrad, langsam nach links und rechts lenken und dabei umsehen. Daraus ergibt sich, wo dein Lenkrad steht und "
                       "wie der Sensor sitzt. Die Anleitung erscheint in der Brille.");
    ImGui::BeginDisabled(!m_iracing.simulation || !m_layerStatus);
    if (ImGui::Button(m_guide.active() ? "Abbrechen" : "Kalibrieren (Strg+Alt+K)")) startCalibration(!m_guide.active());
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (m_guide.active()) {
        ImGui::TextColored(kWarn, "%s, %d %%", hintText(m_guide.hint()).title, m_guide.progress());
    } else {
        ImGui::TextColored(m_config.wheel.real.known ? kGood : kIdle, m_config.wheel.real.known ? "ist kalibriert" : "noch nicht kalibriert");
    }
    bool c = ImGui::Checkbox("Im stehenden Auto von selbst beginnen, solange nicht kalibriert", &m_config.offerCalibration);
    c |= ImGui::Checkbox("Beim Fahren laufend nachstellen", &m_config.wheel.follow);
    ImGui::SetItemTooltip("Gleicht aus, wenn du die Sicht neu zentrierst oder sich der Sensor etwas verschiebt.");
    if (m_config.wheel.real.known && ImGui::Button("Kalibrierung verwerfen")) {
        m_config.wheel.real = {};
        c = true;
    }
    if (c) changed();
}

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
                statusLine("Hände in iRacing", kGood, "aktiv, vom Sensor erkannte Hände: " + std::to_string(m_layerStatus->visibleHands));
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
    const auto list = checks();
    const auto open = std::count_if(list.begin(), list.end(), [](const Check& check) { return check.color.x == kBad.x || check.color.x == kWarn.x; });
    statusLine("Einrichtung", open ? kWarn : kGood, open == 0 ? "alles erledigt" : std::to_string(open) + (open == 1 ? " Punkt offen" : " Punkte offen") + " (Reiter \"Einrichten\")");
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

void App::drawPreview(bool withWheel) {
    if (!m_previewOk) return;
    renderPreview(withWheel);  // nur, solange ein Reiter mit Vorschau offen ist
    ImGui::SeparatorText("Vorschau aus Sicht des Fahrers");
    const float side = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 20);
    ImGui::Image(reinterpret_cast<ImTextureID>(m_previewView.Get()), {side, side});
    if (!m_previewHands) ImGui::TextDisabled("Keine Hände im Sichtfeld des Sensors.");
    if (withWheel && m_config.hands.shiftPaddles && m_config.wheel.cars[m_wheelCar].enabled) {
        for (const int hand : {0, 1}) {
            if (hand) ImGui::SameLine();
            if (ImGui::Button(hand ? "Hochschalten" : "Herunterschalten")) m_previewHand[hand].pullPaddle();
            ImGui::SetItemTooltip("Zeigt die Bewegung in der Vorschau.");
        }
    }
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
    c |= ImGui::Checkbox("Farbe vom Rennanzug übernehmen", &h.suitColor);
    ImGui::SetItemTooltip("Nimmt im Rennen die auffälligste Farbe deines Anzugs in iRacing. Nennt iRacing keine, gilt die Akzentfarbe.");
    if (ImGui::ColorEdit3("Akzentfarbe", h.color)) {
        h.suitColor = false;  // wer selbst eine aussucht, will sie auch sehen
        c = true;
    }
    c |= ImGui::Checkbox("Licht wie im Spiel (Sonnenstand, Wolken, Regen)", &h.gameLight);
    c |= ImGui::Checkbox("Vom Cockpit verdecken lassen (Tiefenbild von iRacing)", &h.gameDepth);
    ImGui::SetItemTooltip("Fehlt es, verdeckt nur das nachgebaute Lenkrad die Hände. Abschalten, falls Teile der Hände fehlen.");
    c |= ImGui::Checkbox("Ganze Unterarme zeigen", &h.forearms);
    ImGui::SetItemTooltip("Ärmel bis zum Ellbogen. Abschalten, falls der Sensor deine Ellbogen schlecht trifft oder die Arme Anzeigen verdecken.");
    float shadows = h.shadows * 100;
    c |= ImGui::SliderFloat("Schatten", &shadows, 0, 100, "%.0f %%");
    h.shadows = shadows / 100;
    ImGui::SetItemTooltip("Hände und Arme werfen Schatten auf sich selbst, die Buttonbox und das Cockpit. Für das Cockpit muss iRacing sein\nTiefenbild abgeben. 0 schaltet es ab.");
    float shake = h.shake * 100;
    c |= ImGui::SliderFloat("Erschütterungen", &shake, 0, 200, "%.0f %%");
    h.shake = shake / 100;
    ImGui::SetItemTooltip("Hände zittern auf Kerbs und federn Bodenwellen nach. 0 schaltet es ab.");
    c |= ImGui::SliderFloat("Helligkeit", &h.brightness, 0.05f, 2.0f, "%.2f");
    c |= ImGui::SliderFloat("Deckkraft", &h.opacity, 0.1f, 1.0f, "%.2f");
    c |= ImGui::SliderFloat("Vorhersage", &h.predictionMs, 0.0f, 50.0f, "%.0f ms");
    ImGui::SetItemTooltip("Gleicht die Verzögerung bei schnellen Bewegungen aus. Zu hohe Werte zittern.");
    const int sizes[] = {512, 768, 1024, 1280, 1536};
    if (ImGui::BeginCombo("Auflösung", h.autoResolution ? "automatisch" : std::to_string(h.resolution).c_str())) {
        if (ImGui::Selectable("automatisch", h.autoResolution)) h.autoResolution = c = true;
        for (const int size : sizes) {
            if (ImGui::Selectable(std::to_string(size).c_str(), !h.autoResolution && size == h.resolution)) {
                h.resolution = size;
                h.autoResolution = false;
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
    drawCalibration();
    drawPreview();
}

void App::drawWheelTab() {
    drawCalibration();
    ImGui::SeparatorText("Lenkrad im Spiel selbst finden");
    bool found = m_config.wheel.find;
    if (ImGui::Checkbox("In jedem Auto suchen, während es steht und du lenkst", &found)) {
        m_config.wheel.find = found;
        changed();
    }
    const DepthState depth = depthState();
    if (!m_iracing.simulation) {
        ImGui::TextDisabled("Braucht das Tiefenbild von iRacing (siehe Reiter \"Einrichten\").");
    } else if (depth == DepthState::None || depth == DepthState::Unusable) {
        ImGui::TextColored(kWarn, depth == DepthState::None ? "iRacing gibt kein Tiefenbild ab. Bitte von Hand ausrichten." : "Das Tiefenbild ist nicht lesbar. Bitte von Hand ausrichten.");
    } else if (m_wheelFound) {
        ImGui::TextColored(kGood, "gefunden");
    } else if (m_config.wheel.find && !drivenName().empty()) {
        ImGui::TextColored(kWarn, m_search.valid() ? "wird berechnet ..." : m_searchFails ? "Nicht gefunden. Ist das Lenkrad in iRacing sichtbar? Bitte weiter lenken." : "Langsam nach links und rechts lenken, %d %%", m_finder.progress());
    }
    ImGui::SeparatorText("Lenkrad im Spiel von Hand ausrichten");
    ImGui::TextWrapped("Nur nötig, wenn das Programm es nicht selbst findet, einmal je Auto:");
    for (const char* step : {"Ins Auto setzen und die Sicht wie gewohnt zentrieren.",
                             "Strg+Alt+L: In der Brille erscheint der Umriss des Lenkrads.",
                             "Mit Strg+Alt und den Tasten unten verschieben, bis er auf dem Lenkrad im Spiel liegt.",
                             "Strg+Alt+L: fertig."}) {
        ImGui::Bullet();
        ImGui::TextWrapped("%s", step);
    }
    ImGui::TextDisabled("Pfeiltasten: seitlich, hoch, tief. Bild auf/ab: weiter weg, näher.\n"
                        "Pos1/Ende: Neigung. Plus/Minus: Größe.");

    ImGui::SeparatorText("Auto");
    ImGui::BeginDisabled(drivenCar() >= 0);
    const auto& cars = m_config.wheel.cars;
    m_wheelCar = std::min(m_wheelCar, static_cast<int>(cars.size()) - 1);
    if (ImGui::BeginCombo("##auto", cars[m_wheelCar].shape->name.c_str())) {
        for (int car = 0; car < static_cast<int>(cars.size()); ++car) {
            ImGui::PushID(car);
            if (ImGui::Selectable(cars[car].shape->name.c_str(), car == m_wheelCar)) m_wheelCar = car;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (drivenCar() >= 0) {
        ImGui::TextColored(kGood, "In iRacing erkannt");
    } else if (m_iracing.simulation && m_layerStatus) {
        ImGui::TextColored(kWarn, "Das Lenkrad dieses Autos ist noch unbekannt. Die Hände erscheinen dort wie gemessen.");
    }

    WheelPlacement& w = m_config.wheel.cars[m_wheelCar];
    bool c = false;
    c |= ImGui::Checkbox("Hände greifen dieses Lenkrad", &w.enabled);
    if (w.found) {
        ImGui::SameLine();
        if (ImGui::Button("Gefundenes verwerfen")) {
            m_nextSearch = {};
            m_wheelFound = false;
            if (m_wheelCar >= kKnownCars) {
                m_config.wheel.cars.erase(m_config.wheel.cars.begin() + m_wheelCar);
                m_wheelCar = 0;
                changed();
                return;
            }
            w.found = w.enabled = false;
            w.grips[0].clear();
            w.grips[1].clear();
            completeShape(w);
            c = true;
        }
    }
    bool outline = m_config.wheel.outline;
    ImGui::BeginDisabled(drivenCar() < 0);
    if (ImGui::Checkbox("Umriss in der Brille zeigen", &outline)) setOutline(outline);
    ImGui::EndDisabled();
    c |= ImGui::Checkbox("Sieht der Sensor eine Hand nicht, hält sie das Lenkrad fest", &m_config.hands.keepOnWheel);
    c |= ImGui::Checkbox("Beim Schalten die Schaltwippen ziehen", &m_config.hands.shiftPaddles);
    ImGui::SetItemTooltip("Rechts hoch, links herunter, auch wenn der Sensor die Finger gerade nicht sieht.");
    ImGui::SeparatorText("Lage im Spiel, vom zentrierten Kopf aus");
    c |= ImGui::SliderFloat("nach rechts", &w.xMm, -400.0f, 400.0f, "%.0f mm");
    c |= ImGui::SliderFloat("nach oben", &w.yMm, -700.0f, 200.0f, "%.0f mm");
    float forward = -w.zMm;
    c |= ImGui::SliderFloat("nach vorne", &forward, 200.0f, 1000.0f, "%.0f mm");
    w.zMm = -forward;
    c |= ImGui::SliderFloat("Neigung", &w.tiltDeg, -20.0f, 75.0f, "%.0f°");
    c |= ImGui::SliderFloat("Drehung", &w.yawDeg, -30.0f, 30.0f, "%.0f°");
    c |= ImGui::SliderFloat("Größe", &w.sizePercent, 70.0f, 130.0f, "%.0f %%");
    if (c) changed();
    drawPreview(true);
}

bool App::updatePadImage() {
    PadConfig wanted = m_config.pad;
    wanted.align = false;
    wanted.brightness = 1;
    if (m_padViews[0] && m_padViews[1] && m_padDrawn && samePadImage(*m_padDrawn, wanted)) return true;
    const PadImage image = drawPad(wanted);
    const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, image.width, image.height, 1, 1, D3D11_BIND_SHADER_RESOURCE,
                                     D3D11_USAGE_IMMUTABLE);
    for (int i = 0; i < 2; ++i) {
        const D3D11_SUBRESOURCE_DATA data{(i ? image.pressed : image.normal).data(), image.width * 4, 0};
        ComPtr<ID3D11Texture2D> texture;
        m_padViews[i].Reset();
        if (FAILED(m_device->CreateTexture2D(&desc, &data, &texture)) ||
            FAILED(m_device->CreateShaderResourceView(texture.Get(), nullptr, &m_padViews[i]))) {
            return false;
        }
    }
    m_padDrawn = wanted;
    return true;
}

// Macht das zuletzt gezeichnete Feld zum Ziel und zur Quelle beim Verschieben von Funktionen.
void App::dragPad(int slot) {
    if (ImGui::IsItemActivated()) {
        m_padSlot = slot;
        m_padCatching = false;
    }
    const PadButton& button = m_config.pad.buttons[slot];
    if (padUsed(m_config.pad, slot) && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
        ImGui::SetDragDropPayload("Funktion", &slot, sizeof(slot));
        ImGui::TextUnformatted(button.label.empty() ? "ohne Namen" : button.label.c_str());
        ImGui::EndDragDropSource();
    }
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("Funktion")) {
        int from = 0;
        std::memcpy(&from, payload->Data, sizeof(from));
        swapPad(m_config.pad, from, slot);
        m_padSlot = slot;
        m_padFull = false;
        changed();
    }
    ImGui::EndDragDropTarget();
}

void App::drawPadKeys() {
    // Ein Druck auf dem Pad wählt die Taste aus, außer beim Schreiben.
    const uint32_t keys = GetForegroundWindow() == m_window ? pressedPadKeys() : 0, fresh = keys & ~m_padPressed;
    m_padPressed = keys;
    for (int i = 0; i < kPadKeys && fresh && !ImGui::GetIO().WantTextInput && !m_padCatching; ++i) {
        if (fresh >> i & 1) m_padSlot = i;
    }
    const float scale = ImGui::GetFontSize() * 17 / kPadWidth;
    const ImVec2 size{kPadWidth * scale, kPadHeight * scale}, origin = ImGui::GetCursorScreenPos();
    ImDrawList* const paint = ImGui::GetWindowDrawList();
    paint->AddImage(reinterpret_cast<ImTextureID>(m_padViews[0].Get()), origin, {origin.x + size.x, origin.y + size.y});
    const float pixels = static_cast<float>(padKeyRect(kPadNumLock).right - padKeyRect(kPadNumLock).left) / kPadPitch;
    const ImVec2 whole{kPadWidth * pixels, kPadHeight * pixels};
    for (int i = 0; i < kPadKeys; ++i) {
        const RECT r = padKeyRect(i);
        const ImVec2 uv0{static_cast<float>(r.left) / whole.x, static_cast<float>(r.top) / whole.y},
            uv1{static_cast<float>(r.right) / whole.x, static_cast<float>(r.bottom) / whole.y};
        const ImVec2 a{origin.x + uv0.x * size.x, origin.y + uv0.y * size.y}, b{origin.x + uv1.x * size.x, origin.y + uv1.y * size.y};
        if (keys >> i & 1) paint->AddImage(reinterpret_cast<ImTextureID>(m_padViews[1].Get()), a, b, uv0, uv1);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton("taste", {b.x - a.x, b.y - a.y});
        if (ImGui::IsItemHovered()) paint->AddRect(a, b, IM_COL32(255, 255, 255, 90), 6.0f, 1.0f);
        dragPad(i);
        ImGui::PopID();
        if (i == m_padSlot) paint->AddRect(a, b, IM_COL32_WHITE, 6.0f, 2.0f);
    }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(size);
}

// Übernimmt die nächste gedrückte Taste als Signal der gewählten Funktion.
void App::catchSignal() {
    if (GetForegroundWindow() != m_window) return;
    for (int key = VK_BACK; key < 0xFF; ++key) {
        const bool modifier = (key >= VK_SHIFT && key <= VK_MENU) || (key >= VK_LSHIFT && key <= VK_RMENU) || key == VK_LWIN || key == VK_RWIN;
        if (modifier || !(GetAsyncKeyState(key) & 0x8000)) continue;
        if (key == VK_ESCAPE) {
            m_padCatching = false;
            return;
        }
        PadButton wanted;
        wanted.signal = key;
        if (padNeedsBinding(wanted) || key == VK_NUMLOCK) continue;  // die Tasten des Pads verteilt das Programm selbst
        m_config.pad.buttons[m_padSlot].signal = key;
        m_padCatching = false;
        normalizePad(m_config.pad);
        changed();
        return;
    }
}

static std::string keyName(int signal) {
    const UINT code = MapVirtualKeyW(static_cast<UINT>(signal), MAPVK_VK_TO_VSC_EX);
    wchar_t wide[32] = {};
    char text[96] = {};
    GetKeyNameTextW(static_cast<LONG>((code & 0xFF) << 16 | ((code >> 8) == 0xE0 ? 1 << 24 : 0)), wide, 32);
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, sizeof(text) - 1, nullptr, nullptr);
    return text[0] ? text : std::to_string(signal);
}

void App::drawPadFunction() {
    PadConfig& pad = m_config.pad;
    PadButton& button = pad.buttons[m_padSlot];
    const bool onPad = m_padSlot < kPadKeys;
    if (onPad) {
        ImGui::Text("Taste %s", padKeys()[static_cast<size_t>(m_padSlot)].name);
    } else {
        ImGui::TextUnformatted("In der Ablage");
    }
    ImGui::PushID(m_padSlot);

    if (ImGui::Button("Funktion wählen ...")) ImGui::OpenPopup("Funktionen");
    if (ImGui::BeginPopup("Funktionen")) {
        const auto place = [&](const PadFunction& function) {
            m_padFull = !placePad(pad, m_padSlot, function);
            m_padCatching = false;
            changed();
        };
        if (ImGui::MenuItem("Eigene Funktion")) {
            std::string name = "Neu";
            const auto taken = [&] {
                return std::any_of(std::begin(pad.buttons), std::end(pad.buttons), [&](const PadButton& b) { return b.label == name; });
            };
            for (int i = 2; taken(); ++i) name = "Neu " + std::to_string(i);
            place({"", name.c_str(), "", 0, 0, 0, kPadNoValue});
            m_padNaming = !m_padFull;
        }
        const auto catalog = padCatalog();
        for (size_t i = 0; i < catalog.size();) {
            const std::string_view group = catalog[i].group;
            const bool open = ImGui::BeginMenu(catalog[i].group);
            for (; i < catalog.size() && catalog[i].group == group; ++i) {
                if (open && ImGui::MenuItem(catalog[i].label, catalog[i].details)) place(catalog[i]);
            }
            if (open) ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    if (padUsed(pad, m_padSlot)) {
        ImGui::SameLine();
        if (ImGui::Button("Löschen")) {
            clearPad(pad, m_padSlot);
            m_padFull = m_padCatching = false;
            changed();
        }
    }
    if (m_padFull) ImGui::TextColored(kWarn, "Die Ablage ist voll. Bitte erst eine Funktion löschen.");

    char label[kPadLabelBytes + 1] = {};
    button.label.copy(label, kPadLabelBytes);
    if (m_padNaming) ImGui::SetKeyboardFocusHere();
    m_padNaming = false;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##name", "Name", label, sizeof(label), ImGuiInputTextFlags_AutoSelectAll)) {
        button.label = label;
        // Ein vorübergehend leeres Feld darf der Funktion ihr Signal nicht nehmen.
        if (!button.label.empty()) normalizePad(pad);
        changed();
    }
    for (int i = 0; i < kPadColors; ++i) {
        if (i) ImGui::SameLine();
        const ImVec4 color = ImGui::ColorConvertU32ToFloat4(padColor(i) | 0xFF000000u);
        const bool current = i == button.color;
        if (current) ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32_WHITE);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, current ? 2.0f : 0.0f);
        if (ImGui::ColorButton(padColorName(i), color, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop)) {
            button.color = i;
            changed();
        }
        ImGui::PopStyleVar();
        if (current) ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", padColorName(i));
    }

    if (pad.values && padUsed(pad, m_padSlot)) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
        if (ImGui::BeginCombo("Wert", padValueName(button.value))) {
            for (int value = 0; value < kPadValues; ++value) {
                if (ImGui::Selectable(padValueName(value), value == button.value)) {
                    button.value = value;
                    changed();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Steht im Rennen auf der Taste, wenn das Auto ihn meldet.");
    }

    // Was die Funktion bewirkt und ob in iRacing noch etwas zu tun ist.
    if (!padUsed(pad, m_padSlot)) {
        ImGui::TextWrapped("%s", onPad ? "Noch ohne Funktion. Wähle eine aus oder gib der Taste einen Namen." : "Dieser Platz ist frei.");
    } else if (button.command > kPadChat) {
        ImGui::TextWrapped("Schickt Chat-Makro %d. Den Text dafür legst du in iRacing fest.", button.command - kPadChat);
    } else if (button.command == kPadTalk) {
        ImGui::TextWrapped("Halten und den Befehl sagen. Alle Sätze stehen im Reiter Sprache.");
    } else if (button.command) {
        ImGui::TextWrapped("Wirkt sofort, sobald du im Auto sitzt. In iRacing ist nichts einzustellen.");
    } else {
        if (!padNeedsBinding(button)) {
            ImGui::TextWrapped("Drückt in iRacing die Taste \"%s\".", keyName(button.signal).c_str());
        } else if (onPad) {
            ImGui::TextWrapped("Einmal in iRacing festlegen: Options > Controls, dort die Funktion anklicken und diese Taste drücken. "
                               "Danach kannst du sie frei verschieben.");
        } else {
            ImGui::TextWrapped("Zum Benutzen auf eine Taste ziehen.");
        }
        if (m_padCatching) {
            ImGui::TextColored(kWarn, "Jetzt die Taste drücken ... (Esc: abbrechen)");
            catchSignal();
        } else if (ImGui::Button("Vorhandene iRacing-Taste ...")) {
            m_padCatching = true;
        } else {
            ImGui::SetItemTooltip("Ist die Funktion in iRacing schon mit einer Taste der Tastatur belegt?\nDann hier klicken und diese Taste drücken.");
        }
    }
    ImGui::PopID();
}

void App::drawPadShelf() {
    ImGui::TextDisabled("Ablage für Funktionen ohne Taste:");
    constexpr int kColumns = 5;
    const float gap = ImGui::GetStyle().ItemSpacing.x * 0.5f;
    const ImVec2 size{(ImGui::GetContentRegionAvail().x - gap * (kColumns - 1)) / kColumns, ImGui::GetFrameHeight()};
    ImDrawList* const paint = ImGui::GetWindowDrawList();
    for (int slot = kPadKeys; slot < kPadSlots; ++slot) {
        const PadButton& button = m_config.pad.buttons[slot];
        if ((slot - kPadKeys) % kColumns) ImGui::SameLine(0, gap);
        ImGui::PushID(slot);
        ImGui::InvisibleButton("platz", size);
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        if (padUsed(m_config.pad, slot)) {
            paint->AddRectFilled(a, b, padColor(button.color) | 0xFF000000u, 4.0f);
            paint->PushClipRect(a, b, true);
            paint->AddText({a.x + gap * 2, a.y + ImGui::GetStyle().FramePadding.y},
                           padDarkText(button.color) ? IM_COL32(20, 20, 22, 255) : IM_COL32_WHITE, button.label.c_str());
            paint->PopClipRect();
        }
        const bool chosen = slot == m_padSlot;
        paint->AddRect(a, b, chosen ? IM_COL32_WHITE : IM_COL32(255, 255, 255, ImGui::IsItemHovered() ? 110 : 40), 4.0f, chosen ? 2.0f : 1.0f);
        dragPad(slot);
        ImGui::PopID();
    }
}

void App::drawPadTab() {
    if (ImGui::Checkbox("Nummernpad im Rennen als Buttonbox zeigen", &m_config.pad.enabled)) changed();
    if (ImGui::Checkbox("Werte aus dem Auto auf den Tasten zeigen (TC, ABS, Bremsbalance ...)", &m_config.pad.values)) changed();
    if (ImGui::Checkbox("Hand greift zur gedrückten Taste, wenn der Sensor sie nicht sieht", &m_config.pad.reach)) changed();

    ImGui::SeparatorText("Funktionen");
    ImGui::TextWrapped("Zum Tauschen eine Funktion mit der Maus auf eine andere Taste ziehen. Sie nimmt ihre Wirkung mit, in iRacing "
                       "musst du nichts ändern. Für eine neue Funktion eine Taste anklicken oder auf dem Nummernpad drücken.");
    ImGui::Spacing();
    if (updatePadImage()) {
        drawPadKeys();
        ImGui::SameLine(0, ImGui::GetFontSize());
        ImGui::BeginGroup();
        drawPadFunction();
        ImGui::EndGroup();
        drawPadShelf();
    }
    ImGui::TextDisabled("Getauschte und neue Funktionen wirken, solange der VR-Assistent läuft.");
    drawPadAlign();
}

void App::drawPadAlign() {
    PadConfig& pad = m_config.pad;
    bool c = false;
    ImGui::SeparatorText("Ausrichten");
    ImGui::TextWrapped("Am besten im stehenden Auto in der Box, denn die Tasten wirken dabei auch in iRacing:");
    for (const char* step : {"Strg+Alt+B: Die Buttonbox bekommt einen grünen Rand.",
                             "Mit dem Zeigefinger auf dem echten Pad 7, 9, 3, 1 und 5 drücken und dabei hinsehen. Mit jedem Druck "
                             "rückt das Bild genauer unter den Finger.",
                             "Strg+Alt+B: fertig."}) {
        ImGui::Bullet();
        ImGui::TextWrapped("%s", step);
    }
    const bool ready = m_iracing.simulation && m_layerStatus;
    bool align = pad.align;
    ImGui::BeginDisabled(!ready);
    if (ImGui::Checkbox("Ausrichten", &align)) setPadAlign(align);
    ImGui::EndDisabled();
    if (pad.align) {
        ImGui::SameLine();
        if (m_layerStatus && m_layerStatus->visibleHands == 0) {
            ImGui::TextColored(kWarn, "Der Sensor sieht gerade keine Hand.");
        } else {
            ImGui::TextColored(kGood, "Erfasste Tasten: %d", static_cast<int>(m_taps.size()));
        }
    }
    ImGui::TextDisabled("Von Hand: Strg+Alt mit Pfeiltasten, Bild auf/ab, Pos1/Ende und Plus/Minus, oder hier:");
    c |= ImGui::SliderFloat("nach rechts", &pad.place.xMm, -1200.0f, 1200.0f, "%.0f mm");
    c |= ImGui::SliderFloat("nach oben", &pad.place.yMm, -1200.0f, 600.0f, "%.0f mm");
    float forward = -pad.place.zMm;
    c |= ImGui::SliderFloat("nach vorne", &forward, -600.0f, 1200.0f, "%.0f mm");
    pad.place.zMm = -forward;
    c |= ImGui::SliderFloat("Neigung", &pad.place.tiltDeg, -180.0f, 180.0f, "%.0f°");
    ImGui::SetItemTooltip("0° = steht senkrecht, 90° = liegt flach");
    c |= ImGui::SliderFloat("zur Seite geneigt", &pad.place.leanDeg, -90.0f, 90.0f, "%.0f°");
    c |= ImGui::SliderFloat("Drehung", &pad.place.turnDeg, -180.0f, 180.0f, "%.0f°");
    c |= ImGui::SliderFloat("Größe", &pad.place.sizePercent, 70.0f, 200.0f, "%.0f %%");
    c |= ImGui::SliderFloat("Helligkeit", &pad.brightness, 0.1f, 1.5f, "%.2f");
    if (c) changed();
}

void App::drawVoiceTab() {
    m_voiceSeen = Clock::now();
    VoiceConfig& voice = m_config.voice;
    const VoiceStatus status = m_voice.status();
    bool c = ImGui::Checkbox("Sprachbefehle", &voice.enabled);
    ImGui::TextWrapped("Sprechtaste halten, Befehl sagen, loslassen. Das Mikrofon ist nur so lange offen, und nichts verlässt den Rechner.");

    ImGui::SeparatorText("Sprechtaste");
    int key = -1;
    for (int i = 0; i < kPadKeys; ++i) {
        if (m_config.pad.buttons[i].command == kPadTalk) key = i;
    }
    if (m_wheelButton.learning()) {
        ImGui::TextColored(kWarn, "Jetzt den Knopf am Lenkrad drücken ...");
        ImGui::SameLine();
        if (ImGui::Button("Abbrechen")) m_wheelButton.learn(false);
    } else {
        if (voice.device.empty()) {
            ImGui::TextUnformatted("Lenkrad: noch kein Knopf gewählt");
        } else {
            const bool found = m_wheelButton.found();
            ImGui::TextColored(found ? kGood : kWarn, "Lenkrad: Knopf %d an \"%s\"%s", voice.button + 1, voice.deviceName.c_str(), found ? "" : " (nicht angeschlossen)");
        }
        if (ImGui::Button(voice.device.empty() ? "Knopf wählen ..." : "Anderen Knopf wählen ...")) m_wheelButton.learn(true);
        ImGui::SetItemTooltip("Nimm einen Knopf, der in iRacing noch nichts auslöst: iRacing bekommt ihn ebenfalls.");
        if (!voice.device.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Entfernen")) {
                voice.device.clear();
                c = true;
            }
        }
    }
    if (const auto knob = m_wheelButton.learned()) {
        voice.device = knob->device;
        voice.deviceName = knob->name;
        voice.button = knob->button;
        c = true;
    }
    if (key >= 0) {
        ImGui::TextColored(kGood, "Nummernpad: Taste %s", padKeys()[static_cast<size_t>(key)].name);
    } else {
        ImGui::TextWrapped("Nummernpad: Im Reiter Buttonbox die Funktion \"Sprachbefehl\" auf eine Taste legen.");
    }

    ImGui::SeparatorText("Ausprobieren");
    using State = VoiceStatus::State;
    switch (voice.enabled ? status.state : State::Off) {
        case State::Ready: {
            ImGui::Button("Hier halten und sprechen", {ImGui::GetFontSize() * 14, 0});
            m_voice.hold(VoiceControl::Window, ImGui::IsItemActive());
            ImGui::SameLine();
            ImGui::ProgressBar(static_cast<float>(status.level) / 100, {-1, 0}, status.listening ? "hört zu" : "");
            if (!status.heard.empty()) ImGui::Text("Gehört: \"%s\"", status.heard.c_str());
            ImGui::TextWrapped("%s", status.answer.empty() ? "Zum Beispiel: \"45 Liter tanken\". Ohne iRacing wird nichts ausgeführt." : status.answer.c_str());
            break;
        }
        case State::NoLanguage:
            ImGui::TextColored(kBad, "In Windows fehlt die deutsche Spracherkennung.");
            ImGui::TextWrapped("Windows-Einstellungen > Zeit und Sprache > Sprache und Region: bei Deutsch auf ... > Sprachoptionen, dort \"Spracherkennung\" laden. "
                               "Danach den VR-Assistenten neu starten.");
            if (ImGui::Button("Einstellungen öffnen")) repair(Fix::Speech);
            break;
        case State::NoMicrophone: ImGui::TextColored(kBad, "Windows findet kein Mikrofon."); break;
        case State::Failed: ImGui::TextColored(kBad, "Die Spracherkennung von Windows startet nicht, siehe app.log."); break;
        case State::Starting: ImGui::TextDisabled("Spracherkennung wird vorbereitet ..."); break;
        default: ImGui::TextDisabled("Ausgeschaltet"); break;
    }
    if (ImGui::BeginCombo("Mikrofon", voice.microphone.empty() ? "Standardgerät von Windows" : voice.microphone.c_str())) {
        if (ImGui::Selectable("Standardgerät von Windows", voice.microphone.empty())) {
            voice.microphone.clear();
            c = true;
        }
        for (const std::string& name : status.microphones) {
            if (ImGui::Selectable(name.c_str(), name.starts_with(voice.microphone) && !voice.microphone.empty())) {
                voice.microphone = name;
                c = true;
            }
        }
        ImGui::EndCombo();
    }
    c |= ImGui::Checkbox("Antworten vorlesen", &voice.speak);
    if (voice.speak) c |= ImGui::SliderInt("Lautstärke", &voice.volume, 0, 100, "%d %%");
    if (voice.speak && !status.voice) ImGui::TextColored(kWarn, "Windows hat keine deutsche Stimme, Antworten erscheinen nur in der Brille.");

    ImGui::SeparatorText("Was du sagen kannst");
    if (ImGui::BeginTable("sentences", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
        static constexpr const char* kRows[][2] = {
            {"Tanken", "45 Liter tanken · 5 Liter mehr · 10 Liter weniger · volltanken · nicht tanken"},
            {"Reifen", "alle Reifen · keine Reifen · linke, rechte, vordere, hintere Reifen · nur vorne links"},
            {"Sonst an der Box", "Scheibe reinigen · keine Scheibe · Schnellreparatur · kein Service"},
            {"Fragen", "Was ist gewählt? · Wie viel Sprit?"},
            {"Anzeigen in iRacing", "zeige Zeiten, Platz, Abstand, Sprit, Reifen, Box, Auto, Spiegel, Funk"},
            {"Buttonbox", "der Name der Funktion, zum Beispiel \"TC plus\" oder \"Pit Limiter\""},
            {"VR-Assistent", "Hände aus · Hände an · Buttonbox aus · Buttonbox an"},
        };
        for (const auto& row : kRows) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row[0]);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", row[1]);
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Starter und Zündung gehen mit Absicht nicht per Sprache.");
    if (c) changed();
}

void App::drawHelpTab() {
    if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
        const char* rows[][2] = {
            {"Strg+Alt+C", "Leinwand vor mir zentrieren und Maus dorthin holen"},
            {"Strg+Alt+D", "Zwischen iRacing-Fenster und ganzem Bildschirm wechseln"},
            {"Strg+Alt+H", "Hände ein- und ausblenden (auch im Rennen)"},
            {"Strg+Alt+K", "Kalibrieren durch Lenken beginnen oder abbrechen (nur im Rennen)"},
            {"Strg+Alt+L", "Lenkrad ausrichten: Umriss in der Brille ein- und ausblenden (nur im Auto)"},
            {"Strg+Alt+N", "Buttonbox (Nummernpad) ein- und ausblenden"},
            {"Strg+Alt+B", "Buttonbox ausrichten (nur im Rennen)"},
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
    if (ImGui::Checkbox("Protokoll der letzten Fahrt schreiben", &m_config.report)) changed();
    if (ImGui::Button("Bericht speichern")) writeReport();
    ImGui::SameLine();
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
        const std::pair<const char*, void (App::*)()> tabs[] = {{"Einrichten", &App::drawSetupTab},
                                                                {"Menü", &App::drawMenuTab},
                                                                {"Hände", &App::drawHandsTab},
                                                                {"Sensor", &App::drawSensorTab},
                                                                {"Lenkrad", &App::drawWheelTab},
                                                                {"Buttonbox", &App::drawPadTab},
                                                                {"Sprache", &App::drawVoiceTab},
                                                                {"Hilfe", &App::drawHelpTab}};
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

void App::renderPreview(bool withWheel) {
    // Festes "Fenster" im Blickfeld eines gedachten, geradeaus schauenden Fahrers.
    HoloWindow view;
    view.pose.p = {0, -0.18f, -0.45f};
    view.halfSize = 0.36f;
    HandFrame frame = m_leap.sample(0);
    m_previewHands = frame.count;
    const Pose sensor = (withWheel ? handCorrection(m_config.wheel, m_wheelCar).value_or(Pose{}) : Pose{}) * sensorPose(m_config.mount);
    const WheelPlacement& placement = m_config.wheel.cars[m_wheelCar];
    const WheelView wheel{placement.shape, wheelPose(placement, 0), placement.sizePercent * 0.01f, 1};
    if (withWheel) {  // näher heran
        view.pose.p = wheel.pose.p;
        view.halfSize = 0.25f;
    }
    const Hand* measured[2] = {};
    for (int i = 0; i < frame.count; ++i) {
        frame.hands[i] = transformHand(sensor, frame.hands[i]);
        measured[frame.hands[i].left ? 0 : 1] = &frame.hands[i];
    }
    const WheelHold hold{wheel.shape.get(), wheel.pose, wheel.pose, wheel.scale};
    Hand hands[2];
    size_t count = 0;
    for (int side = 0; side < 2; ++side) {
        if (m_previewHand[side].update(side == 0, measured[side], withWheel && placement.enabled ? &hold : nullptr,
                                       {m_config.hands.keepOnWheel, m_config.hands.shiftPaddles}, ImGui::GetIO().DeltaTime)) {
            hands[count++] = m_previewHand[side].shown();
        }
    }
    m_previewRenderer.render(m_context.Get(), {hands, count}, view, {0, 0, 0},
                             m_config.hands, 1.0f, m_preview.Get(), DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, kPreviewSize, kPreviewSize,
                             withWheel ? &wheel : nullptr);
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
    style.Colors[ImGuiCol_PopupBg].w = 1;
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
        case kShowMessage:
            if ((wparam ? m_config.pad.enabled : m_config.hands.enabled) != (lparam != 0)) hotkey(wparam ? kHotkeyPad : kHotkeyHands);
            return 0;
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

    const std::pair<int, UINT> keys[] = {{kHotkeyCenter, 'C'}, {kHotkeySource, 'D'}, {kHotkeyHands, 'H'},
                                         {kHotkeyHeadset, 'V'}, {kHotkeyWheel, 'L'}, {kHotkeyPad, 'N'}, {kHotkeyPadAlign, 'B'},
                                         {kHotkeyCalibrate, 'K'}};
    for (const auto& [id, key] : keys) {
        if (!RegisterHotKey(m_window, id, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, key)) {
            logLine("Tastenkürzel Strg+Alt+%c ist schon belegt", static_cast<char>(key));
            m_busyKeys += std::string(m_busyKeys.empty() ? " Strg+Alt+" : ", Strg+Alt+") + static_cast<char>(key);
        }
    }

    m_config = loadConfig();
    m_config.wheel.outline = m_config.pad.align = false;
    m_autostart = autostartEnabled();
    m_layerInstall = layerInstallState();
    m_setup = readSetup();
    m_leap.setMountType(m_config.mount.type);
    m_menu = std::make_unique<MenuSession>(m_leap, m_mesh);
    m_menu->setConfig(m_config);
    m_padKeys.onTalk([this](bool down) { m_voice.hold(VoiceControl::Pad, down); });
    m_voice.start([this](VoiceAction what, bool on) { PostMessageW(m_window, kShowMessage, what == VoiceAction::Pad, on); });
    m_wheelButton.start(m_window, [this](bool down) { m_voice.hold(VoiceControl::Wheel, down); });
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

    m_wheelButton.stop();
    m_voice.stop();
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
    if (args == L"--use-pimax") return usePimaxRuntime() ? 0 : 1;
    if (args == L"--start-leap") return startLeapService() ? 0 : 1;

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
