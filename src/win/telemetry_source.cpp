#include "win/telemetry_source.h"

namespace vra {

TelemetrySource::~TelemetrySource() {
    if (!m_memory.empty()) UnmapViewOfFile(m_memory.data());
    if (m_mapping) CloseHandle(m_mapping);
}

void TelemetrySource::refresh() {
    if (!m_mapping) {
        m_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, kTelemetryMapping);
        if (!m_mapping) return;
        const void* view = MapViewOfFile(m_mapping, FILE_MAP_READ, 0, 0, 0);
        MEMORY_BASIC_INFORMATION info{};
        if (view && VirtualQuery(view, &info, sizeof(info))) {
            const std::lock_guard lock(m_mutex);
            m_memory = {static_cast<const uint8_t*>(view), info.RegionSize};
        }
    }
    const TelemetryLayout layout = readTelemetryLayout(m_memory);
    const std::lock_guard lock(m_mutex);
    m_layout = layout;
}

CarState TelemetrySource::read() {
    const std::lock_guard lock(m_mutex);
    return readCarState(m_memory, m_layout);
}

std::string TelemetrySource::describe() {
    std::span<const uint8_t> memory;
    {
        const std::lock_guard lock(m_mutex);
        memory = m_memory;  // bleibt bis zum Ende eingeblendet
    }
    return describeTelemetry(memory);
}

DashState TelemetrySource::readDash() {
    const std::lock_guard lock(m_mutex);
    return readDashState(m_memory, m_layout);
}

PitState TelemetrySource::readPit() {
    const std::lock_guard lock(m_mutex);
    return readPitState(m_memory, m_layout);
}

}  // namespace vra
