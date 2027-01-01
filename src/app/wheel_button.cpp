#include "app/wheel_button.h"

#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

#include <array>
#include <vector>

#include "app/speech.h"

namespace vra {
namespace {

struct Device {
    std::string id, name;
    ComPtr<IDirectInputDevice8W> input;
    std::array<BYTE, 128> before{};
    bool known = false;  // before ist gültig
};

std::string textOf(const GUID& guid) {
    wchar_t text[40] = {};
    StringFromGUID2(guid, text, static_cast<int>(std::size(text)));
    return narrow(text);
}

// only: nur dieses Gerät, leer = alle.
std::vector<Device> openDevices(IDirectInput8W* input, HWND window, const std::string& only) {
    std::vector<DIDEVICEINSTANCEW> list;
    input->EnumDevices(DI8DEVCLASS_GAMECTRL, [](const DIDEVICEINSTANCEW* device, void* to) -> BOOL {
        static_cast<std::vector<DIDEVICEINSTANCEW>*>(to)->push_back(*device);
        return DIENUM_CONTINUE;
    }, &list, DIEDFL_ATTACHEDONLY);
    std::vector<Device> out;
    for (const DIDEVICEINSTANCEW& entry : list) {
        Device device{textOf(entry.guidInstance), narrow(entry.tszProductName)};
        if (!only.empty() && device.id != only) continue;
        if (SUCCEEDED(input->CreateDevice(entry.guidInstance, &device.input, nullptr)) && SUCCEEDED(device.input->SetDataFormat(&c_dfDIJoystick2)) &&
            SUCCEEDED(device.input->SetCooperativeLevel(window, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE))) {
            device.input->Acquire();
            out.push_back(std::move(device));
        }
    }
    return out;
}

bool readButtons(Device& device, std::array<BYTE, 128>& buttons) {
    DIJOYSTATE2 state{};
    if (FAILED(device.input->Poll())) {
        device.input->Acquire();
        if (FAILED(device.input->Poll())) return false;
    }
    if (FAILED(device.input->GetDeviceState(sizeof(state), &state))) return false;
    std::copy(std::begin(state.rgbButtons), std::end(state.rgbButtons), buttons.begin());
    return true;
}

}  // namespace

void WheelButton::start(HWND window, std::function<void(bool)> pressed) {
    m_window = window;
    m_pressed = std::move(pressed);
    m_thread = std::jthread([this](std::stop_token stop) { run(stop); });
}

void WheelButton::stop() {
    if (!m_thread.joinable()) return;
    m_thread.request_stop();
    m_thread.join();
}

void WheelButton::watch(const std::optional<WheelKnob>& knob) {
    const std::lock_guard lock(m_mutex);
    m_knob = knob;
}

void WheelButton::learn(bool on) {
    const std::lock_guard lock(m_mutex);
    m_learn = on;
    m_learned.reset();
}

std::optional<WheelKnob> WheelButton::learned() {
    const std::lock_guard lock(m_mutex);
    return std::exchange(m_learned, std::nullopt);
}

bool WheelButton::learning() const {
    const std::lock_guard lock(m_mutex);
    return m_learn;
}

bool WheelButton::found() const {
    const std::lock_guard lock(m_mutex);
    return m_found;
}

void WheelButton::run(std::stop_token stop) {
    ComPtr<IDirectInput8W> input;
    std::vector<Device> devices;
    std::string opened;      // Gerät, für das devices gilt
    bool all = false, down = false;
    ULONGLONG nextSearch = 0;
    while (!stop.stop_requested()) {
        std::optional<WheelKnob> knob;
        bool learn = false;
        {
            const std::lock_guard lock(m_mutex);
            knob = m_knob;
            learn = m_learn;
        }
        const std::string wanted = knob ? knob->device : "";
        if (all != learn || opened != wanted) {
            devices.clear();
            nextSearch = 0;
            all = learn;
            opened = wanted;
        }
        const ULONGLONG now = GetTickCount64();
        // Ein fehlendes Gerät wird nur ab und zu gesucht: Das Aufzählen dauert und könnte das Spiel stören.
        if (devices.empty() && (learn || knob) && now >= nextSearch) {
            if (!input) DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, &input, nullptr);
            if (input) devices = openDevices(input.Get(), m_window, learn ? "" : wanted);
            nextSearch = now + (learn ? 1000 : 10000);
        }
        bool pressed = false, found = false;
        for (Device& device : devices) {
            std::array<BYTE, 128> buttons{};
            if (!readButtons(device, buttons)) continue;
            if (knob && device.id == knob->device) {
                found = true;
                pressed = !learn && (buttons[static_cast<size_t>(knob->button) & 127] & 0x80);
            }
            // Drehschalter sind manchmal dauernd gedrückt, deshalb zählt nur, was neu dazukommt.
            for (int b = 0; b < 128 && learn && device.known; ++b) {
                if ((buttons[b] & 0x80) && !(device.before[b] & 0x80)) {
                    const std::lock_guard lock(m_mutex);
                    if (m_learn) m_learned = WheelKnob{device.id, device.name, b};
                    m_learn = false;
                }
            }
            device.before = buttons;
            device.known = true;
        }
        if (!found && !learn) devices.clear();  // abgezogen
        {
            const std::lock_guard lock(m_mutex);
            m_found = found;
        }
        if (pressed != down) {
            down = pressed;
            m_pressed(down);
        }
        Sleep(learn || knob ? 10 : 200);
    }
    if (down) m_pressed(false);
}

}  // namespace vra
