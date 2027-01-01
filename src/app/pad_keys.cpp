#include "app/pad_keys.h"

#include "app/sim_commands.h"
#include "win/pad_input.h"
#include "win/telemetry_source.h"

namespace vra {
namespace {

PadKeys* g_padKeys = nullptr;
constexpr UINT kKeyMessage = WM_APP + 1;      // wParam: Taste | gedrückt << 8, lParam: Signal | Befehl << 16

void sendCommand(int command) {
    TelemetrySource telemetry;
    telemetry.refresh();
    sendSim(padMessages(command, telemetry.readPit()));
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
    // Windows wartet bei jedem Tastendruck auf diesen Thread, auch wenn iRacing den Prozessor auslastet.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // legt die Warteschlange an
    const HHOOK handle = SetWindowsHookExW(WH_KEYBOARD_LL, &PadKeys::hook, GetModuleHandleW(nullptr), 0);
    if (!handle) logLine("Buttonbox: Tasten lassen sich nicht ersetzen (Fehler %lu)", GetLastError());
    ready.set_value(GetCurrentThreadId());
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message != kKeyMessage) continue;
        act({true, LOWORD(msg.lParam), HIWORD(msg.lParam)}, static_cast<int>(msg.wParam & 0xFF), (msg.wParam >> 8) != 0);
    }
    if (handle) UnhookWindowsHookEx(handle);
    for (int i = 0; i < kPadKeys; ++i) {
        if (const Key& key = m_held[static_cast<size_t>(i)]; key.replace) act(key, i, false);
    }
    m_layer.close();
    g_padKeys = nullptr;
}

LRESULT CALLBACK PadKeys::hook(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && g_padKeys && g_padKeys->intercept(*reinterpret_cast<const KBDLLHOOKSTRUCT*>(lparam))) return 1;
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

// Entscheidet nur, ob die Taste ersetzt wird. Gehandelt wird danach, damit Windows nicht warten muss.
bool PadKeys::intercept(const KBDLLHOOKSTRUCT& event) {
    if (event.dwExtraInfo == kOwnKeyMark) return false;
    const int index = padKeyOf(event.vkCode, event.scanCode, event.flags & LLKHF_EXTENDED);
    if (index < 0) return false;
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
    Key wanted;
    DWORD simulation = 0, foreground = 0;
    {
        const std::lock_guard lock(m_mutex);
        wanted = m_table.keys[static_cast<size_t>(index)];
        simulation = m_table.simulation;
    }
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    // Strg und Alt gehören zu den Tastenkürzeln.
    if (!wanted.replace || foreground != simulation || (GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000) {
        passed = true;
        return false;
    }
    held = wanted;
    post(true);
    return true;
}

void PadKeys::act(const Key& key, int index, bool down) {
    showPressed(index, down);
    if (key.command == kPadTalk) {
        if (m_talk) m_talk(down);
    } else if (key.command) {
        if (down) sendCommand(key.command);
    } else if (key.signal) {
        sendKey(key.signal, down);
    }
}

// Die Layer sieht ersetzte Tasten nicht, soll sie aber leuchten lassen.
void PadKeys::showPressed(int index, bool down) {
    LayerStatus* const layer = m_layer.get();
    if (!layer) return;
    const uint32_t bit = 1u << index;
    layer->padPressed = down ? layer->padPressed | bit : layer->padPressed & ~bit;
}

}  // namespace vra
