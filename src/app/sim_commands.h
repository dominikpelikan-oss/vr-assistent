// Befehle und Tastendrücke an iRacing und Meldungen an die Layer.
#pragma once

#include <span>

#include "core/pad.h"
#include "win/common.h"
#include "win/layer_info.h"

namespace vra {

// Kennzeichnet selbst erzeugte Tastendrücke.
constexpr ULONG_PTR kOwnKeyMark = 0x56524131;
void sendKey(int signal, bool down);
void sendSim(std::span<const SimMessage> messages);

// Der Teil von LayerStatus, den das Programm schreibt. Nur aus einem Thread benutzen.
class LayerLink {
public:
    LayerLink() = default;
    LayerLink(const LayerLink&) = delete;
    LayerLink& operator=(const LayerLink&) = delete;
    ~LayerLink() { close(); }
    void close();
    LayerStatus* get();  // nullptr: die Layer läuft nicht

private:
    HANDLE m_mapping = nullptr;
    LayerStatus* m_status = nullptr;
};

}  // namespace vra
