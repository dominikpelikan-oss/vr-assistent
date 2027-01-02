// Schnittstelle des Hand-Stabilisators: So kommen andere Programme an seine Hände.
//
// Diese Datei genügt, sie braucht nichts außer Windows. Beispiel:
//
//     hand_stream::Reader stabil;                       // einmal anlegen und behalten
//     hand_stream::Data data;
//     if (stabil.read(10.0f, data)) {                   // Hände in 10 ms
//         for (const hand_stream::Hand& hand : data.hands)   // links, rechts
//             if (hand.source != hand_stream::kMissing) ...
//     } else {
//         // Der Hand-Stabilisator läuft nicht: wie bisher selbst bei Ultraleap nachfragen.
//     }
//
// Alle Angaben in Metern und in den Achsen des Sensors, wie LeapC sie liefert (dort in Millimetern).
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>

namespace hand_stream {

constexpr wchar_t kName[] = L"Local\\HandStabilisator";
constexpr uint32_t kVersion = 1;

enum Source : int32_t {
    kMissing = 0,
    kMeasured = 1,
    kArm = 2,      // nach dem Unterarm ergänzt
    kBridged = 3,  // gerade nicht gemessen
};

struct Hand {
    int32_t source;
    float palm[3], palmNormal[3];  // Mitte und Richtung aus der Handfläche heraus
    float joints[5][5][3];  // Daumen bis kleiner Finger, je Anfang der Mittelhand bis Fingerspitze
    float radius[5][4];     // Dicke der vier Glieder
    float wrist[3], elbow[3], armRadius;
    float velocity[3], spin[3];  // m/s, rad/s um palm
};

struct Data {
    int64_t time;   // Zeitpunkt der Messung, siehe now()
    Hand hands[2];  // links, rechts
};

struct Shared {
    uint32_t version;
    uint32_t size;
    volatile LONG sequence;  // ungerade: wird gerade beschrieben
    volatile LONG readers;   // zählt die Abfragen, damit das Programm sieht, ob jemand zuhört
    Data data;
};

// Mikrosekunden, in allen Prozessen gleich.
inline int64_t now() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return t.QuadPart / f.QuadPart * 1000000 + t.QuadPart % f.QuadPart * 1000000 / f.QuadPart;
}

// Bewegt eine Hand um seconds weiter.
inline void advance(Hand& h, float seconds) {
    const float center[3] = {h.palm[0], h.palm[1], h.palm[2]};
    const float *w = h.spin, *v = h.velocity;
    const auto turn = [&](float* d) {
        const float x = d[0], y = d[1], z = d[2];
        d[0] += (w[1] * z - w[2] * y) * seconds;
        d[1] += (w[2] * x - w[0] * z) * seconds;
        d[2] += (w[0] * y - w[1] * x) * seconds;
    };
    const auto move = [&](float* p) {
        float d[3] = {p[0] - center[0], p[1] - center[1], p[2] - center[2]};
        turn(d);
        for (int i = 0; i < 3; ++i) p[i] = center[i] + d[i] + v[i] * seconds;
    };
    for (auto& finger : h.joints) {
        for (auto& joint : finger) move(joint);
    }
    move(h.wrist);
    move(h.elbow);
    move(h.palm);
    turn(h.palmNormal);
}

class Reader {
public:
    Reader() = default;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    ~Reader() { close(); }

    // Hände zum Zeitpunkt "jetzt + aheadMs". false: Das Programm läuft nicht oder hat keinen Sensor.
    bool read(float aheadMs, Data& out) {
        if (!open()) return false;
        for (int attempt = 0; attempt < 8; ++attempt) {
            const LONG before = m_shared->sequence;
            MemoryBarrier();
            if (before & 1) {
                YieldProcessor();
                continue;
            }
            out = const_cast<const Shared*>(m_shared)->data;
            MemoryBarrier();
            if (m_shared->sequence != before) continue;
            const int64_t age = now() - out.time;
            if (!out.time || age < -1000000 || age > 100000) return false;
            InterlockedIncrement(&m_shared->readers);
            float seconds = static_cast<float>(age) * 1e-6f + aheadMs * 1e-3f;
            seconds = seconds < 0 ? 0 : seconds > 0.06f ? 0.06f : seconds;
            for (Hand& hand : out.hands) {
                if (hand.source != kMissing) advance(hand, seconds);
            }
            return true;
        }
        return false;
    }

private:
    bool open() {
        if (m_shared) return true;
        const ULONGLONG tick = GetTickCount64();
        if (tick < m_nextTry) return false;
        m_nextTry = tick + 1000;
        m_mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kName);
        if (!m_mapping) return false;
        m_shared = static_cast<Shared*>(MapViewOfFile(m_mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Shared)));
        if (m_shared && m_shared->version == kVersion && m_shared->size == sizeof(Shared)) return true;
        close();
        return false;
    }
    void close() {
        if (m_shared) UnmapViewOfFile(m_shared);
        if (m_mapping) CloseHandle(m_mapping);
        m_shared = nullptr;
        m_mapping = nullptr;
    }

    HANDLE m_mapping = nullptr;
    Shared* m_shared = nullptr;
    ULONGLONG m_nextTry = 0;
};

}  // namespace hand_stream
