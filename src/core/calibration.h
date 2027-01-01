// Selbstkalibrierung: Hält der Fahrer das Lenkrad fest und lenkt, laufen seine Hände auf Kreisbögen.
// Zusammen mit dem Lenkwinkel aus der Telemetrie verrät das, wo das echte Lenkrad steht, und wenn er
// dabei den Kopf bewegt auch, wie der Sensor an der Brille sitzt.
//
// Bezugssystem "Spiel": zentrierter Kopf, in dem iRacing sein Cockpit abgibt.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/hand.h"

namespace vra {

Pose realWheelPose(const RealWheel& wheel);
RealWheel realWheelFrom(const Pose& pose);  // Verkippung zur Seite gibt es nicht, sie fällt weg

// Ein Augenblick mit mindestens einer Hand am Lenkrad.
struct SteerSample {
    struct Side {
        uint32_t grip = 0;  // laufende Nummer des Zugriffs, 0: Hand nicht gesehen oder offen
        Vec3 point;         // Mitte zwischen den Knöcheln, in Sensorkoordinaten
    };
    float seconds = 0;
    float steering = 0;     // Telemetrie, Radiant
    Pose head;              // im Spiel, als der Sensor gemessen hat
    Side hands[2];          // links, rechts
};

// Erkennt, ob eine Hand zugreift, und nummeriert die Zugriffe: Greift sie um, gilt ein neuer Kreis.
class GripWatch {
public:
    uint32_t update(const Hand* hand, float dt);
private:
    uint32_t m_grip = 0;
    bool m_closed = false;
    float m_lost = 0;
};

struct Calibration {
    MountConfig mount;
    RealWheel wheel;
    bool steeringReversed = false;
    float errorMm = 0;      // so weit liegen die Messungen im Mittel neben der gefundenen Kreisbahn
    float wheelSigmaMm = 0, wheelSigmaDeg = 0;  // Unsicherheit der Lenkradlage
    bool mountFound = false;  // Sitz des Sensors ließ sich bestimmen
};

struct CalibrationOptions {
    bool mount = false;       // auch den Sitz des Sensors bestimmen (nur an der Brille)
    bool guess = false;       // auch prüfen, ob Montageart, Drehung und Lenkrichtung stimmen
    bool reversed = false;    // bekannte Lenkrichtung
};
std::optional<Calibration> calibrate(std::span<const SteerSample> samples, const MountConfig& mount, const RealWheel* known,
                                     CalibrationOptions options);

// Was der Fahrer gerade tun soll. Steht in der Brille und im Programm.
enum class Hint : int32_t { None, Grab, Steer, Look, Done, Failed, Outline };
struct HintText {
    const char* title;
    const char* details;
};
HintText hintText(Hint hint);

// Führt durch die Kalibrierung und hält sie danach während der Fahrt aktuell.
class Calibrator {
public:
    struct Result {
        bool changed = false;   // config wurde geändert
        bool finished = false;  // die vom Fahrer verlangte Kalibrierung ist gelungen
        bool aligned = false;   // dabei wurde auch die Lage im Spiel erstmals gesetzt, bitte prüfen
    };
    // patient: von selbst angeboten; wartet beliebig lange und gibt nie auf
    void start(float now, bool patient = false);
    void stop() { m_step = Hint::None; }
    void clear();  // neues Rennen: nichts von früher gilt noch
    // Ab jetzt zählt das Spiel von einer anderen Mitte aus: neue Lage = change * alte Lage.
    void recentered(const Pose& change, Config& config);
    void add(const SteerSample& sample);
    Result update(Config& config, int car, float now);

    bool active() const { return m_step == Hint::Grab || m_step == Hint::Steer || m_step == Hint::Look; }
    Hint hint() const { return m_step; }
    int progress() const { return m_progress; }  // Prozent
    bool patient() const { return m_patient; }
    std::string describe() const;  // Messungen der letzten Kalibrierung, für das Protokoll

private:
    Result apply(Config& config, const Calibration& found, int car);
    bool follow(Config& config, float now);

    std::vector<SteerSample> m_samples;
    Hint m_step = Hint::None;
    int m_progress = 0;
    float m_since = 0, m_nextFollow = 0, m_nextTry = 0;
    size_t m_begin = 0;      // ab hier gehören die Messungen zur laufenden Kalibrierung
    bool m_patient = false;
    bool m_jump = false;     // nach neuem Zentrieren: sofort übernehmen statt langsam
};

// Verschiebt die Hände so, dass die Hand am echten Lenkrad im Spiel am virtuellen liegt.
// Nichts, solange eine der beiden Lagen unbekannt ist oder sie unglaubwürdig weit auseinanderliegen.
std::optional<Pose> handCorrection(const WheelConfig& wheel, int car);

}  // namespace vra
