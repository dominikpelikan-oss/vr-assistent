#include "core/road_shake.h"

#include <cmath>

namespace vra {

Vec3 RoadShake::update(const CarState& car, float dt) {
    if (!car.driving || dt <= 0) {
        if (!car.driving) *this = {};
        return m_at;
    }
    if (!m_known) m_mean = car.accel;
    m_known = true;
    m_mean = lerp(m_mean, car.accel, 1 - std::exp(-dt / 0.25f));
    Vec3 jolt = car.accel - m_mean;
    if (const float much = length(jolt); much > 30) jolt = jolt * (30 / much);

    // Arm und Hand als gedämpfte Feder am Auto: Ruckt es hoch, bleiben sie erst zurück.
    constexpr float kSpring = 2 * kPi * 6, kDamping = 0.35f, kShare = 0.6f;
    const int steps = static_cast<int>(dt / 0.003f) + 1;
    const float h = dt / static_cast<float>(steps);
    for (int i = 0; i < steps; ++i) {
        m_speed = m_speed + (jolt * -kShare - m_at * (kSpring * kSpring) - m_speed * (2 * kDamping * kSpring)) * h;
        m_at = m_at + m_speed * h;
    }

    // Auf einem Kerb nennt iRacing die Frequenz der Rippen. Schneller als etwa 20-mal je Sekunde ist in der
    // Brille nicht mehr als Zittern zu erkennen.
    const bool rumble = car.rumbleHz > 0 && car.speed > 1;
    m_rumble += ((rumble ? 0.0013f : 0.0f) - m_rumble) * (1 - std::exp(-dt / 0.05f));
    m_phase = std::fmod(m_phase + 2 * kPi * clampf(rumble ? car.rumbleHz : 12.0f, 9, 20) * dt, 2 * kPi);
    Vec3 out = m_at + Vec3{0.3f * std::cos(m_phase * 2), std::sin(m_phase), 0} * m_rumble;
    if (const float far = length(out); far > 0.004f) out = out * (0.004f / far);
    return out;
}

}  // namespace vra
