#include "core/resolution.h"

#include <algorithm>
#include <cmath>

namespace vra {

bool ResolutionGovernor::add(float gpuMs, float budgetMs, float seconds) {
    m_wait = std::max(m_wait - seconds, 0.0f);
    if (!std::isfinite(gpuMs) || gpuMs < 0 || !(budgetMs > 0)) return false;
    if (m_skip > 0) {  // nach einem Wechsel zählen die ersten Bilder nicht
        --m_skip;
        return false;
    }
    m_times[m_count++] = gpuMs;
    if (m_count < kSamples) return false;
    m_count = 0;
    std::nth_element(m_times, m_times + kSamples / 2, m_times + kSamples);
    const float usual = m_times[kSamples / 2];
    int next = m_at;
    if (usual > budgetMs) {
        next = std::max(m_at - (usual > 2 * budgetMs ? 2 : 1), 0);
        // Was einmal zu viel war, wird erst nach immer längerer Pause wieder versucht.
        m_wait = m_patience;
        m_patience = std::min(m_patience * 3, 1800.0f);
    } else if (m_at + 1 < static_cast<int>(std::size(kSizes)) && m_wait <= 0) {
        const float grow = static_cast<float>(kSizes[m_at + 1]) / static_cast<float>(kSizes[m_at]);
        if (usual * grow * grow < 0.75f * budgetMs) next = m_at + 1;
    }
    if (next == m_at) return false;
    m_at = next;
    m_skip = 3;
    return true;
}

}  // namespace vra
