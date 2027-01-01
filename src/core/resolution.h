// Wählt die Auflösung der Handschuhe so, dass die Grafikkarte nur einen kleinen Teil jedes Bildes dafür braucht.
#pragma once

#include <iterator>

namespace vra {

class ResolutionGovernor {
public:
    static constexpr int kSizes[] = {512, 768, 1024, 1280, 1536};
    int size() const { return kSizes[m_at]; }
    // gpuMs: eine Messung, so lange hat die Karte an den Händen gezeichnet. budgetMs: so lange darf es dauern.
    // seconds: seit der letzten Messung vergangen. true: Die Auflösung hat sich geändert.
    bool add(float gpuMs, float budgetMs, float seconds);

private:
    static constexpr int kSamples = 24;
    int m_at = 3;
    float m_times[kSamples] = {};
    int m_count = 0, m_skip = 3;
    float m_wait = 0;     // so lange wird nicht wieder erhöht
    float m_patience = 20;
};

}  // namespace vra
