// Findet das Lenkrad im Spiel in dessen Tiefenbild: Beim Lenken dreht sich im Cockpit nur das Lenkrad.
// Aus mehreren Bildern mit verschiedenem Lenkeinschlag ergeben sich seine Drehachse und danach, wo
// sein Kranz verläuft. Das geht in jedem Auto, auch in solchen, deren Lenkrad das Programm nicht kennt.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "core/wheel.h"

namespace vra {

// Blick eines Auges als Entfernungen.
struct DepthImage {
    int size = 0;  // Kantenlänge in Pixeln
    Pose eye;      // im Spiel
    float left = -1, right = 1, up = 1, down = -1;  // Bildränder als Tangens, links und unten negativ
    float steering = 0;       // Telemetrie, Radiant
    float steeringSpeed = 0;  // Radiant je Sekunde
    std::vector<float> z;     // Meter entlang der Blickrichtung, zeilenweise von oben links; 0 = nichts
};

struct FoundWheel {
    WheelPlacement place;  // samt Verlauf der Griffe, siehe WheelPlacement::grips
    bool steeringReversed = false;  // das Lenkrad dreht sich andersherum, als der Lenkwinkel sagt
    bool grips = false;    // Verlauf der Griffe war zu erkennen
    float errorMm = 0;     // Abweichung zweier unabhängiger Lösungen voneinander
};
// Nichts, wenn kein drehendes Lenkrad zu sehen ist oder die Lösung unsicher bleibt.
std::optional<FoundWheel> findWheel(const std::vector<const DepthImage*>& images, std::string* log = nullptr);

// Sammelt Bilder, bis genug verschiedene Lenkeinschläge dabei sind.
class WheelFinder {
public:
    bool wants(float steering, float steeringSpeed) const;  // bringt ein Bild mit diesem Einschlag etwas?
    void add(DepthImage image);
    bool ready() const;
    void clear() { *this = {}; }
    int progress() const;  // Prozent
    std::vector<const DepthImage*> images() const;

private:
    static constexpr int kBins = 13;  // zu je 12 Grad, in der Mitte geradeaus
    static int bin(float steering);
    DepthImage m_images[kBins];
};

}  // namespace vra
