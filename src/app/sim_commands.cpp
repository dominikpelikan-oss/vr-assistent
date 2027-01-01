#include "app/sim_commands.h"

namespace vra {

void sendKey(int signal, bool down) {
    const UINT code = MapVirtualKeyW(static_cast<UINT>(signal), MAPVK_VK_TO_VSC_EX);
    INPUT input{INPUT_KEYBOARD};
    input.ki.wVk = static_cast<WORD>(signal);
    input.ki.wScan = static_cast<WORD>(code & 0xFF);
    input.ki.dwFlags = (down ? 0u : KEYEVENTF_KEYUP) |
                       ((code >> 8) == 0xE0 || signal == VK_RETURN || signal == VK_DIVIDE ? KEYEVENTF_EXTENDEDKEY : 0u);
    input.ki.dwExtraInfo = kOwnKeyMark;
    SendInput(1, &input, sizeof(input));
}

void sendSim(std::span<const SimMessage> messages) {
    static const UINT message = RegisterWindowMessageW(L"IRSDK_BROADCASTMSG");
    for (const SimMessage& m : messages) {
        SendNotifyMessageW(HWND_BROADCAST, message, static_cast<WPARAM>(MAKELONG(m.type, m.mode)), m.value);
    }
}

void LayerLink::close() {
    if (m_status) UnmapViewOfFile(m_status);
    if (m_mapping) CloseHandle(m_mapping);
    m_status = nullptr;
    m_mapping = nullptr;
}

LayerStatus* LayerLink::get() {
    if (!m_status) {
        m_mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kLayerStatusMapping);
        if (!m_mapping) return nullptr;
        m_status = static_cast<LayerStatus*>(MapViewOfFile(m_mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(LayerStatus)));
        if (!m_status) close();
    }
    return m_status && m_status->version == kLayerStatusVersion ? m_status : nullptr;
}

}  // namespace vra
