#include "app/pad_keys.h"

#include "win/pad_input.h"
#include "win/telemetry_source.h"

namespace vra {
namespace {

PadKeys* g_padKeys = nullptr;
constexpr UINT kKeyMessage = WM_APP + 1;      // wParam: Taste | gedrückt << 8, lParam: Signal | Befehl << 16
constexpr UINT kZeroMessage = WM_APP + 2;
constexpr ULONG_PTR kOwnMark = 0x56524131;    // kennzeichnet selbst erzeugte Tastendrücke

void send(int signal, bool down) {
    const UINT code = MapVirtualKeyW(static_cast<UINT>(signal), MAPVK_VK_TO_VSC_EX);
    INPUT input{INPUT_KEYBOARD};
    input.ki.wVk = static_cast<WORD>(signal);
    input.ki.wScan = static_cast<WORD>(code & 0xFF);
    input.ki.dwFlags = (down ? 0u : KEYEVENTF_KEYUP) |
                       ((code >> 8) == 0xE0 || signal == VK_RETURN || signal == VK_DIVIDE ? KEYEVENTF_EXTENDEDKEY : 0u);
    input.ki.dwExtraInfo = kOwnMark;
    SendInput(1, &input, sizeof(input));
}

void sendCommand(int command) {
    static const UINT message = RegisterWindowMessageW(L"IRSDK_BROADCASTMSG");
    TelemetrySource telemetry;
    telemetry.refresh();
    for (const SimMessage& m : padMessages(command, telemetry.readPit())) {
        SendNotifyMessageW(HWND_BROADCAST, message, static_cast<WPARAM>(MAKELONG(m.type, m.mode)), m.value);
    }
}

}  // namespace

void PadKeys::update(const PadConfig& pad, DWORD simulation) {
    Table table;
    table.simulation = simulation;
    int count = 0;
    for (int i = 0; i < kPadKeys && simulation; ++i) {
        if (!padReplaced(pad, i)) continue;
        ++count;
        // Beim Ausrichten zählt die echte Taste, dann bleibt alles unverändert.
        if (!pad.align) table.keys[static_cast<size_t>(i)] = {true, pad.buttons[i].signal, pad.buttons[i].command};
    }
    {
        const std::lock_guard lock(m_mutex);
        m_table = table;
    }
    if (count == 0) {
        stop();
    } else if (!m_thread.joinable()) {
        std::promise<DWORD> ready;
        std::future<DWORD> id = ready.get_future();
        m_thread = std::thread(&PadKeys::run, this, std::move(ready));
        m_threadId = id.get();
        logLine("Buttonbox: %d Tasten werden im Rennen ersetzt", count);
    }
}

void PadKeys::stop() {
    if (!m_thread.joinable()) return;
    PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
    m_thread.join();
}

void PadKeys::run(std::promise<DWORD> ready) {
    g_padKeys = this;
    m_held = {};
    m_passed = {};
    m_zero = {};
    // Windows wartet bei jedem Tastendruck auf diesen Thread, auch wenn iRacing den Prozessor auslastet.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // legt die Warteschlange an
    const HHOOK handle = SetWindowsHookExW(WH_KEYBOARD_LL, &PadKeys::hook, GetModuleHandleW(nullptr), 0);
    if (!handle) logLine("Buttonbox: Tasten lassen sich nicht ersetzen (Fehler %lu)", GetLastError());
    ready.set_value(GetCurrentThreadId());
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == kZeroMessage || msg.message == WM_TIMER) sendZero();
        if (msg.message != kKeyMessage) continue;
        act({true, LOWORD(msg.lParam), HIWORD(msg.lParam)}, static_cast<int>(msg.wParam & 0xFF), (msg.wParam >> 8) != 0);
    }
    if (handle) UnhookWindowsHookEx(handle);
    if (m_timer) KillTimer(nullptr, m_timer);
    m_timer = 0;
    for (int i = 0; i < kPadKeys; ++i) {
        if (const Key& key = m_held[static_cast<size_t>(i)]; key.replace) act(key, i, false);
    }
    if (m_status) UnmapViewOfFile(m_status);
    if (m_mapping) CloseHandle(m_mapping);
    m_status = nullptr;
    m_mapping = nullptr;
    g_padKeys = nullptr;
}

LRESULT CALLBACK PadKeys::hook(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && g_padKeys && g_padKeys->intercept(*reinterpret_cast<const KBDLLHOOKSTRUCT*>(lparam))) return 1;
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

// Entscheidet nur, ob die Taste ersetzt wird. Gehandelt wird danach, damit Windows nicht warten muss.
bool PadKeys::intercept(const KBDLLHOOKSTRUCT& event) {
    if (event.dwExtraInfo == kOwnMark) return false;
    const int index = padKeyOf(event.vkCode, event.scanCode, event.flags & LLKHF_EXTENDED);
    if (index < 0) return false;
    if (index == 0 && interceptZero(!(event.flags & LLKHF_UP))) return true;
    Key& held = m_held[static_cast<size_t>(index)];
    bool& passed = m_passed[static_cast<size_t>(index)];
    const auto post = [&](bool down) {
        PostThreadMessageW(GetCurrentThreadId(), kKeyMessage, static_cast<WPARAM>(index | (down ? 1 << 8 : 0)),
                           MAKELPARAM(held.signal, held.command));
    };
    if (event.flags & LLKHF_UP) {
        passed = false;
        if (!held.replace) return false;
        post(false);
        held = {};
        return true;
    }
    if (held.replace) return true;  // Wiederholung, solange die Taste gehalten wird
    if (passed) return false;
    const Key key = wanted(index);
    if (!key.replace) {
        passed = true;
        return false;
    }
    held = key;
    post(true);
    return true;
}

// Womit ein Druck in diesem Moment zu ersetzen ist.
PadKeys::Key PadKeys::wanted(int index) {
    Key key;
    DWORD simulation = 0, foreground = 0;
    {
        const std::lock_guard lock(m_mutex);
        key = m_table.keys[static_cast<size_t>(index)];
        simulation = m_table.simulation;
    }
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    // Strg und Alt gehören zu den Tastenkürzeln.
    if (foreground != simulation || (GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000) return {};
    return key;
}

// 0 und 00 kommen beide als 0 an. Auseinanderhalten muss das Programm sie nur, wenn 00 eine Funktion trägt.
bool PadKeys::interceptZero(bool down) {
    if (!m_zero.busy() && (!down || m_passed[0] || !wanted(kPadDoubleZero).replace)) return false;
    m_zero.event(down, clockSeconds());
    PostThreadMessageW(GetCurrentThreadId(), kZeroMessage, 0, 0);
    return true;
}

void PadKeys::sendZero() {
    while (const auto change = m_zero.next(clockSeconds())) {
        Key& held = m_held[static_cast<size_t>(change->key)];
        if (change->down) {
            const std::lock_guard lock(m_mutex);
            held = m_table.keys[static_cast<size_t>(change->key)];
        }
        act(held, change->key, change->down);
        if (!change->down) held = {};
    }
    if (m_zero.busy() && !m_timer) m_timer = SetTimer(nullptr, 0, USER_TIMER_MINIMUM, nullptr);
    if (!m_zero.busy() && m_timer) {
        KillTimer(nullptr, m_timer);
        m_timer = 0;
    }
}

void PadKeys::act(const Key& key, int index, bool down) {
    showPressed(index, down);
    if (key.command) {
        if (down) sendCommand(key.command);
    } else if (key.signal) {
        send(key.signal, down);
    }
}

// Die Layer sieht ersetzte Tasten nicht, soll sie aber leuchten lassen.
void PadKeys::showPressed(int index, bool down) {
    if (!m_status) {
        m_mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kLayerStatusMapping);
        if (!m_mapping) return;
        m_status = static_cast<LayerStatus*>(MapViewOfFile(m_mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(LayerStatus)));
        if (!m_status) {
            CloseHandle(m_mapping);
            m_mapping = nullptr;
            return;
        }
    }
    if (m_status->version != kLayerStatusVersion) return;
    const uint32_t bit = 1u << index;
    m_status->padPressed = down ? m_status->padPressed | bit : m_status->padPressed & ~bit;
}

}  // namespace vra
