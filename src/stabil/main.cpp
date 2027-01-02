// Hand-Stabilisator: liest den Ultraleap-Sensor, beruhigt die Hände, überbrückt Aussetzer und stellt das
// Ergebnis anderen Programmen bereit (hand_stream.h). Läuft für sich und verändert keine anderen Programme.
#include "win/common.h"

#include <commctrl.h>

#include <array>
#include <cstdio>
#include <mutex>
#include <string>
#include <utility>

#include "core/hand_steady.h"
#include "stabil/hand_stream.h"
#include "stabil/sensor_hints.h"
#include "win/leap_source.h"

namespace vra {
namespace {

struct Settings {
    bool desk = false, holding = true, bright = false;
};

std::wstring settingsPath() { return (dataFolder() / L"einstellungen.ini").wstring(); }
Settings loadSettings() {
    const std::wstring path = settingsPath();
    const auto get = [&path](const wchar_t* key, bool usual) { return GetPrivateProfileIntW(L"Hand-Stabilisator", key, usual, path.c_str()) != 0; };
    const Settings usual;
    return {get(L"Tisch", usual.desk), get(L"HaendeHalten", usual.holding), get(L"HellerRaum", usual.bright)};
}
void saveSettings(const Settings& s) {
    const std::wstring path = settingsPath();
    const auto put = [&path](const wchar_t* key, bool value) { WritePrivateProfileStringW(L"Hand-Stabilisator", key, value ? L"1" : L"0", path.c_str()); };
    put(L"Tisch", s.desk);
    put(L"HaendeHalten", s.holding);
    put(L"HellerRaum", s.bright);
}

// Wie oft jede Hand gemessen, ergänzt oder nicht da war, in den letzten 30 Sekunden.
class Tally {
public:
    using Counts = std::array<std::array<int, 4>, 2>;
    void add(const HandSteady& hands, double now) {
        const auto second = static_cast<int64_t>(now);
        if (second != m_second) {
            const int64_t passed = std::min<int64_t>(second - m_second, kSeconds);
            for (int64_t i = 0; i < passed; ++i) m_counts[m_at = (m_at + 1) % kSeconds] = {};
            m_second = second;
        }
        for (int side = 0; side < 2; ++side) ++m_counts[m_at][side][static_cast<size_t>(hands.hand(side).source)];
    }
    Counts sum() const {
        Counts all{};
        for (const Counts& c : m_counts) {
            for (size_t side = 0; side < 2; ++side) {
                for (size_t kind = 0; kind < 4; ++kind) all[side][kind] += c[side][kind];
            }
        }
        return all;
    }
private:
    static constexpr int kSeconds = 30;
    std::array<Counts, kSeconds> m_counts{};
    int m_at = 0;
    int64_t m_second = 0;
};

class Publisher {
public:
    bool open() {
        m_mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(hand_stream::Shared), hand_stream::kName);
        if (m_mapping) m_shared = static_cast<hand_stream::Shared*>(MapViewOfFile(m_mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(hand_stream::Shared)));
        if (!m_shared) return false;
        m_shared->sequence &= ~1;  // ein abgestürzter Vorgänger könnte mittendrin gewesen sein
        m_shared->size = sizeof(hand_stream::Shared);
        m_shared->version = hand_stream::kVersion;
        return true;
    }
    void close() {
        if (m_shared) {
            write({});
            UnmapViewOfFile(m_shared);
        }
        if (m_mapping) CloseHandle(m_mapping);
        m_shared = nullptr;
        m_mapping = nullptr;
    }
    void write(const hand_stream::Data& data) {
        InterlockedIncrement(&m_shared->sequence);
        m_shared->data = data;
        InterlockedIncrement(&m_shared->sequence);
    }
    LONG reads() const { return m_shared ? m_shared->readers : 0; }
private:
    HANDLE m_mapping = nullptr;
    hand_stream::Shared* m_shared = nullptr;
};

void put(float (&to)[3], Vec3 v) { to[0] = v.x, to[1] = v.y, to[2] = v.z; }

hand_stream::Hand pack(const SteadyHand& s) {
    hand_stream::Hand out{};
    out.source = static_cast<int32_t>(s.source);
    if (s.source == HandSource::None) return out;
    const Hand& h = s.hand;
    put(out.palm, h.palm);
    put(out.palmNormal, h.palmNormal);
    for (int f = 0; f < kFingers; ++f) {
        for (int j = 0; j < kFingerJoints; ++j) put(out.joints[f][j], h.joints[f][j]);
        for (int b = 0; b < kFingerBones; ++b) out.radius[f][b] = h.radius[f][b];
    }
    put(out.wrist, h.wrist);
    put(out.elbow, h.elbow);
    out.armRadius = h.armRadius;
    put(out.velocity, s.velocity);
    put(out.spin, s.spin);
    return out;
}

class Stabilizer {
public:
    bool start(const Settings& settings) {
        if (!m_publisher.open()) return false;
        apply(settings);
        m_source.listen([this](const HandFrame& frame, float age) { measured(frame, age); });
        m_source.start();
        m_hints.start();
        return true;
    }
    void stop() {
        m_hints.stop();
        m_source.stop();
        m_publisher.close();
    }
    void apply(const Settings& settings) {
        m_source.setMountType(settings.desk ? MountType::Desk : MountType::Headset);
        m_hints.want(settings.holding, settings.bright);
    }
    LeapState sensor() const { return m_source.state(); }
    const SensorHints& hints() const { return m_hints; }
    Tally::Counts counts() {
        const std::lock_guard lock(m_mutex);
        return m_tally.sum();
    }
    // Hat seit dem letzten Aufruf jemand die Hände abgeholt?
    bool used() {
        const LONG reads = m_publisher.reads();
        return std::exchange(m_reads, reads) != reads;
    }
private:
    void measured(const HandFrame& frame, float age) {
        const double time = clockSeconds() - age;
        m_steady.update(frame, static_cast<float>(time - m_last));
        m_last = time;
        hand_stream::Data data;
        data.time = hand_stream::now() - static_cast<int64_t>(age * 1e6f);
        for (int side = 0; side < 2; ++side) data.hands[side] = pack(m_steady.hand(side));
        m_publisher.write(data);
        const std::lock_guard lock(m_mutex);
        m_tally.add(m_steady, time);
    }

    Publisher m_publisher;
    LeapSource m_source;
    SensorHints m_hints;
    HandSteady m_steady;  // nur auf dem Thread des Sensors
    double m_last = 0;
    std::mutex m_mutex;   // schützt m_tally
    Tally m_tally;
    LONG m_reads = 0;
};

// ---------------------------------------------------------------------------------------------

enum Id : int { kSensor = 100, kMode, kLeft, kRight, kUsers, kHeadset, kDesk, kHolding, kBright, kNote };

struct Row {
    int id;
    const wchar_t *type, *text;
    DWORD style;
    int x, y, w, h;
};
constexpr int kWidth = 560, kHeight = 400;
const Row kRows[] = {
    {0, WC_STATICW, L"Sensor", 0, 20, 20, 120, 20},
    {kSensor, WC_STATICW, L"", 0, 150, 20, 390, 20},
    {0, WC_STATICW, L"Erkennung", 0, 20, 46, 120, 20},
    {kMode, WC_STATICW, L"", 0, 150, 46, 390, 40},
    {0, WC_STATICW, L"Linke Hand", 0, 20, 92, 120, 20},
    {kLeft, WC_STATICW, L"", 0, 150, 92, 390, 20},
    {0, WC_STATICW, L"Rechte Hand", 0, 20, 118, 120, 20},
    {kRight, WC_STATICW, L"", 0, 150, 118, 390, 20},
    {0, WC_STATICW, L"Abnehmer", 0, 20, 144, 120, 20},
    {kUsers, WC_STATICW, L"", 0, 150, 144, 390, 20},
    {0, WC_STATICW, L"", SS_ETCHEDHORZ, 20, 176, 520, 2},
    {kHeadset, WC_BUTTONW, L"Sensor sitzt vorne an der Brille", BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP, 20, 190, 520, 22},
    {kDesk, WC_BUTTONW, L"Sensor liegt auf dem Tisch oder am Rig, Blick nach oben", BS_AUTORADIOBUTTON, 20, 214, 520, 22},
    {kHolding, WC_BUTTONW, L"Hände halten ein Lenkrad (Ultraleap stellt sich darauf ein)", BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, 20, 250, 520, 22},
    {kBright, WC_BUTTONW, L"Heller Raum oder Sonnenlicht", BS_AUTOCHECKBOX | WS_TABSTOP, 20, 274, 520, 22},
    {kNote, WC_STATICW, L"Dieses Fenster während der Fahrt offen lassen, minimiert genügt. \"Ergänzt\" heißt: Der Sensor sah die Hand kurz nicht "
                        L"oder falsch, und das Programm hat die Lücke gefüllt.", 0, 20, 312, 520, 60},
};

Stabilizer g_stabilizer;
Settings g_settings;
HFONT g_font = nullptr;
int g_ticks = 0;

void layout(HWND window) {
    const int dpi = static_cast<int>(GetDpiForWindow(window));
    const auto scale = [dpi](int v) { return MulDiv(v, dpi, 96); };
    const HFONT font = CreateFontW(-scale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HWND child = GetWindow(window, GW_CHILD);
    for (const Row& row : kRows) {
        SetWindowPos(child, nullptr, scale(row.x), scale(row.y), scale(row.w), scale(row.h), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        child = GetWindow(child, GW_HWNDNEXT);
    }
    if (g_font) DeleteObject(g_font);
    g_font = font;
}

void setText(HWND window, int id, const std::wstring& text) {
    wchar_t now[256] = {};
    GetDlgItemTextW(window, id, now, 256);
    if (text != now) SetDlgItemTextW(window, id, text.c_str());  // sonst flackert es
}

void refresh(HWND window) {
    const LeapState sensor = g_stabilizer.sensor();
    setText(window, kSensor, sensor == LeapState::Ready ? L"bereit"
                             : sensor == LeapState::SensorMissing ? L"nicht gefunden, bitte das USB-Kabel prüfen"
                             : sensor == LeapState::ServiceMissing ? L"Der Dienst von Ultraleap läuft nicht"
                             : sensor == LeapState::SoftwareMissing ? L"Ultraleap-Software nicht gefunden" : L"wird geprüft ...");
    const SensorHints& hints = g_stabilizer.hints();
    const bool any = g_settings.holding || g_settings.bright;
    std::wstring mode = L"wartet auf den Sensor";
    if (hints.state() == HintState::Unsupported) mode = L"Diese Ultraleap-Version kann sich nicht umstellen. Mit Ultraleap Hyperion geht es. Geglättet wird trotzdem.";
    else if (hints.state() == HintState::Refused) mode = L"Ultraleap hat die Umstellung abgelehnt. Geglättet wird trotzdem.";
    else if (hints.state() == HintState::Active && !any) mode = L"Standard";
    else if (hints.state() == HintState::Active && g_settings.holding && hints.hyperion() == 0) mode = L"erhöhte Genauigkeit. Der Lenkrad-Modus braucht Ultraleap Hyperion.";
    else if (hints.state() == HintState::Active) mode = g_settings.holding ? L"Lenkrad-Modus angefordert" : L"für helle Räume angefordert";
    setText(window, kMode, mode);

    const Tally::Counts counts = g_stabilizer.counts();
    std::string line = "Letzte 30 s:";
    bool seen = false;
    for (int side = 0; side < 2; ++side) {
        const auto& c = counts[static_cast<size_t>(side)];
        const int all = c[0] + c[1] + c[2] + c[3];
        const auto percent = [all](int n) { return all ? (100 * n + all / 2) / all : 0; };
        wchar_t text[128];
        if (all == c[0]) {
            std::swprintf(text, 128, L"nicht zu sehen");
        } else {
            seen = true;
            std::swprintf(text, 128, L"gemessen %d %%,  ergänzt %d %%,  fehlt %d %%", percent(c[1]), percent(c[2] + c[3]), percent(c[0]));
        }
        setText(window, side ? kRight : kLeft, text);
        char part[128];
        std::snprintf(part, sizeof(part), " %s gemessen %d, nach Unterarm %d, überbrückt %d, fehlt %d%s", side ? "rechts" : "links", c[1], c[2], c[3], c[0], side ? "" : ";");
        line += part;
    }
    const bool used = g_stabilizer.used();
    setText(window, kUsers, used ? L"Ein Programm holt die Hände gerade ab" : L"Gerade holt kein Programm die Hände ab");
    if (++g_ticks % 60 == 0 && seen) logLine("%s%s", line.c_str(), used ? "; werden abgeholt" : "");
}

LRESULT CALLBACK onMessage(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
        case WM_CREATE:
            for (const Row& row : kRows) {
                CreateWindowExW(0, row.type, row.text, WS_CHILD | WS_VISIBLE | row.style, 0, 0, 0, 0, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(row.id)),
                                GetModuleHandleW(nullptr), nullptr);
            }
            layout(window);
            CheckRadioButton(window, kHeadset, kDesk, g_settings.desk ? kDesk : kHeadset);
            CheckDlgButton(window, kHolding, g_settings.holding);
            CheckDlgButton(window, kBright, g_settings.bright);
            refresh(window);
            SetTimer(window, 1, 500, nullptr);
            return 0;
        case WM_TIMER: refresh(window); return 0;
        case WM_COMMAND:
            if (LOWORD(w) >= kHeadset && LOWORD(w) <= kBright && HIWORD(w) == BN_CLICKED) {
                g_settings = {IsDlgButtonChecked(window, kDesk) != 0, IsDlgButtonChecked(window, kHolding) != 0, IsDlgButtonChecked(window, kBright) != 0};
                saveSettings(g_settings);
                g_stabilizer.apply(g_settings);
                refresh(window);
            }
            return 0;
        case WM_DPICHANGED: {
            const RECT& r = *reinterpret_cast<const RECT*>(l);
            SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout(window);
            return 0;
        }
        case WM_CTLCOLORSTATIC:
            SetBkMode(reinterpret_cast<HDC>(w), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_DESTROY: PostQuitMessage(0); return 0;
        default: return DefWindowProcW(window, message, w, l);
    }
}

int run(HINSTANCE instance) {
    constexpr wchar_t kClass[] = L"HandStabilisator";
    const HANDLE once = CreateMutexW(nullptr, TRUE, L"Local\\HandStabilisatorProgramm");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (const HWND other = FindWindowW(kClass, nullptr)) {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }
    nameDataFolder(L"Hand-Stabilisator");
    openLog(L"protokoll.txt");
    logLine("Hand-Stabilisator " VRA_VERSION " gestartet");
    g_settings = loadSettings();
    if (!g_stabilizer.start(g_settings)) {
        MessageBoxW(nullptr, L"Der gemeinsame Speicher für die Hände ließ sich nicht anlegen.", L"Hand-Stabilisator", MB_ICONERROR);
        return 1;
    }
    // Im Hintergrund darf Windows dieses Programm nicht ausbremsen, sonst kommen die Hände verspätet.
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    PROCESS_POWER_THROTTLING_STATE power{PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED, 0};
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &power, sizeof(power));

    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSEXW info{sizeof(info)};
    info.lpfnWndProc = onMessage;
    info.hInstance = instance;
    info.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    info.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    info.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    info.lpszClassName = kClass;
    RegisterClassExW(&info);
    constexpr DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const UINT dpi = GetDpiForSystem();
    RECT size{0, 0, MulDiv(kWidth, static_cast<int>(dpi), 96), MulDiv(kHeight, static_cast<int>(dpi), 96)};
    AdjustWindowRectExForDpi(&size, kStyle, FALSE, 0, dpi);
    const HWND window = CreateWindowExW(0, kClass, L"Hand-Stabilisator", kStyle, CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left, size.bottom - size.top, nullptr,
                                        nullptr, instance, nullptr);
    ShowWindow(window, SW_SHOWDEFAULT);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(window, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_stabilizer.stop();
    logLine("Hand-Stabilisator beendet");
    CloseHandle(once);
    return 0;
}

}  // namespace
}  // namespace vra

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) { return vra::run(instance); }
