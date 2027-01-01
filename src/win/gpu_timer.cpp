#include "win/gpu_timer.h"

namespace vra {

void GpuTimer::begin(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (m_stage != Stage::Idle) return;
    if (!m_clock) {
        const CD3D11_QUERY_DESC clock(D3D11_QUERY_TIMESTAMP_DISJOINT), time(D3D11_QUERY_TIMESTAMP);
        if (FAILED(device->CreateQuery(&clock, &m_clock)) || FAILED(device->CreateQuery(&time, &m_from)) || FAILED(device->CreateQuery(&time, &m_to))) {
            m_stage = Stage::Broken;
            return;
        }
    }
    context->Begin(m_clock.Get());
    context->End(m_from.Get());
    m_stage = Stage::Open;
}

void GpuTimer::end(ID3D11DeviceContext* context) {
    if (m_stage != Stage::Open) return;
    context->End(m_to.Get());
    context->End(m_clock.Get());
    m_stage = Stage::Waiting;
}

std::optional<float> GpuTimer::poll(ID3D11DeviceContext* context) {
    if (m_stage != Stage::Waiting) return std::nullopt;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
    UINT64 from = 0, to = 0;
    constexpr UINT kQuiet = D3D11_ASYNC_GETDATA_DONOTFLUSH;
    const auto ready = [&](ID3D11Query* query, auto& out) { return context->GetData(query, &out, sizeof(out), kQuiet); };
    const HRESULT results[] = {ready(m_clock.Get(), clock), ready(m_from.Get(), from), ready(m_to.Get(), to)};
    for (const HRESULT hr : results) {
        if (FAILED(hr)) {
            m_stage = Stage::Broken;
            return std::nullopt;
        }
        if (hr == S_FALSE) return std::nullopt;
    }
    m_stage = Stage::Idle;
    if (clock.Disjoint || !clock.Frequency || to < from) return std::nullopt;
    return static_cast<float>(static_cast<double>(to - from) * 1000 / static_cast<double>(clock.Frequency));
}

}  // namespace vra
