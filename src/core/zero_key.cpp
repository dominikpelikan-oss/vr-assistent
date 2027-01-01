#include "core/zero_key.h"

#include <algorithm>

#include "core/pad.h"

namespace vra {

void ZeroKey::event(bool down, double now) {
    advance(now);
    if (down == m_down) return;
    m_down = down;
    if (!down) {
        advance(now);
    } else if (m_waiting) {
        m_waiting = false;
        press(kPadDoubleZero, now);
    } else {
        if (m_key >= 0) release();
        m_waiting = true;
        m_first = now;
    }
}

std::optional<ZeroKey::Change> ZeroKey::next(double now) {
    advance(now);
    if (!m_count) return std::nullopt;
    const Change first = m_queue[0];
    std::copy(m_queue.begin() + 1, m_queue.begin() + static_cast<std::ptrdiff_t>(m_count), m_queue.begin());
    --m_count;
    return first;
}

void ZeroKey::advance(double now) {
    if (m_waiting && now - m_first >= kDouble) {
        m_waiting = false;
        press(0, now);
    }
    if (m_key >= 0 && !m_down && now - m_pressed >= kShortest) release();
}

void ZeroKey::press(int key, double now) {
    m_key = key;
    m_pressed = now;
    push({key, true});
}

void ZeroKey::release() {
    push({m_key, false});
    m_key = -1;
}

void ZeroKey::push(Change change) {
    if (m_count < m_queue.size()) m_queue[m_count++] = change;
}

}  // namespace vra
