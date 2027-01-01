// Misst, wie lange die Grafikkarte an einem Abschnitt zeichnet. Das Ergebnis kommt einige Bilder später.
#pragma once

#include <optional>

#include "win/common.h"

namespace vra {

class GpuTimer {
public:
    // Immer paarweise. Läuft noch eine Messung, geschieht nichts.
    void begin(ID3D11Device* device, ID3D11DeviceContext* context);
    void end(ID3D11DeviceContext* context);
    std::optional<float> poll(ID3D11DeviceContext* context);  // Millisekunden, jedes Ergebnis nur einmal

private:
    enum class Stage { Idle, Open, Waiting, Broken } m_stage = Stage::Idle;
    ComPtr<ID3D11Query> m_clock, m_from, m_to;
};

}  // namespace vra
