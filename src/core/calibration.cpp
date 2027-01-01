#include "core/calibration.h"

#include <algorithm>
#include <cstdio>
#include <map>

#include "core/grip.h"
#include "core/pad.h"
#include "core/wheel.h"

namespace vra {
namespace {

constexpr float kMm = 0.001f;
// So genau misst der Sensor eine greifende Hand: etwa 8 mm. Weil aufeinanderfolgende Messungen sich
// ähnlich irren, zählt nur etwa jede sechste für sich.
constexpr float kTypical = 8 * kMm, kNoise = 2.45f * kTypical;
constexpr float kOutlier = 20 * kMm;        // ab hier zählt eine Messung immer weniger
constexpr int kWheelParameters = 6, kAll = 12;  // Lenkrad x, y, z, Neigung, Drehung, Verzug; dann der Sensor

struct Parameters {
    std::array<float, kAll> v{};
};

// Löst A x = b (symmetrisch, positiv) und liefert auf Wunsch die Inverse.
bool solve(std::array<std::array<double, kAll>, kAll> a, std::array<double, kAll>& b, int n, std::array<std::array<double, kAll>, kAll>* inverse) {
    std::array<std::array<double, kAll>, kAll> inv{};
    for (int i = 0; i < n; ++i) inv[i][i] = 1;
    for (int i = 0; i < n; ++i) {
        int pivot = i;
        for (int r = i + 1; r < n; ++r) {
            if (std::fabs(a[r][i]) > std::fabs(a[pivot][i])) pivot = r;
        }
        if (std::fabs(a[pivot][i]) < 1e-12) return false;
        std::swap(a[i], a[pivot]);
        std::swap(b[i], b[pivot]);
        std::swap(inv[i], inv[pivot]);
        const double f = 1 / a[i][i];
        for (int c = 0; c < n; ++c) a[i][c] *= f, inv[i][c] *= f;
        b[i] *= f;
        for (int r = 0; r < n; ++r) {
            const double g = a[r][i];
            if (r == i || g == 0) continue;
            for (int c = 0; c < n; ++c) a[r][c] -= g * a[i][c], inv[r][c] -= g * inv[i][c];
            b[r] -= g * b[i];
        }
    }
    if (inverse) *inverse = inv;
    return true;
}

// Ausgleichsrechnung nach Levenberg und Marquardt. Jeder Zugriff hat eine feste Stelle am Lenkrad; sie
// ergibt sich als Mittel der zurückgedrehten Messungen und ist deshalb keine eigene Unbekannte.
class Fit {
public:
    Fit(std::span<const SteerSample> samples, const MountConfig& mount, const RealWheel* known, bool withMount, float direction)
        : m_mount(mount), m_direction(direction), m_count(withMount ? kAll : kWheelParameters) {
        std::map<std::pair<int, uint32_t>, int> groups;
        for (size_t i = 0; i < samples.size(); ++i) {
            const SteerSample& s = samples[i];
            // Lenkgeschwindigkeit, um den Verzug der Telemetrie auszugleichen
            const SteerSample &a = samples[i ? i - 1 : 0], &b = samples[std::min(i + 1, samples.size() - 1)];
            const float span = b.seconds - a.seconds, rate = span > 1e-3f && span < 0.4f ? (b.steering - a.steering) / span : 0;
            for (int side = 0; side < 2; ++side) {
                if (!s.hands[side].grip) continue;
                const int group = groups.try_emplace({side, s.hands[side].grip}, static_cast<int>(groups.size())).first->second;
                m_points.push_back({s.hands[side].point, s.head, s.steering, clampf(rate, -6, 6), group, 1});
            }
        }
        m_groups = groups.size();
        m_prior.v[3] = radians(20);
        m_prior.v[5] = 0.015f;
        if (known) {
            m_prior.v = {known->xMm * kMm, known->yMm * kMm, known->zMm * kMm, radians(known->tiltDeg), radians(known->yawDeg), 0.015f};
        } else {
            // Anfangs steht das Lenkrad in der Mitte zwischen den Händen.
            Vec3 sum[2];
            int count[2] = {};
            for (const SteerSample& s : samples) {
                for (int side = 0; side < 2; ++side) {
                    if (!s.hands[side].grip) continue;
                    sum[side] = sum[side] + toGame(m_prior, s.hands[side].point, s.head);
                    ++count[side];
                }
            }
            const Vec3 middle = count[0] && count[1] ? lerp(sum[0] * (1.0f / count[0]), sum[1] * (1.0f / count[1]), 0.5f)
                                                     : (sum[0] + sum[1]) * (1.0f / std::max(count[0] + count[1], 1)) + Vec3{count[0] ? 0.17f : -0.17f, 0, 0};
            m_prior.v[0] = middle.x, m_prior.v[1] = middle.y, m_prior.v[2] = middle.z;
        }
        m_best = m_prior;
    }

    bool run() {
        if (m_points.size() < 20) return false;
        evaluate(m_best, m_residuals);
        reweight();
        double cost = evaluate(m_best, m_residuals), damping = 1e-3;
        for (int step = 0; step < 25; ++step) {
            linearize();
            bool better = false;
            for (int attempt = 0; attempt < 6 && !better; ++attempt) {
                auto a = m_normal;
                auto d = m_gradient;
                for (int i = 0; i < m_count; ++i) a[i][i] *= 1 + damping;
                if (!solve(a, d, m_count, nullptr)) return false;
                Parameters next = m_best;
                for (int i = 0; i < m_count; ++i) next.v[i] -= static_cast<float>(d[i]);
                std::vector<float> trial;
                const double now = evaluate(next, trial);
                if (now < cost) {
                    better = true;
                    const bool settled = cost - now < 1e-5 * cost;
                    m_best = next;
                    m_residuals = std::move(trial);
                    reweight();
                    cost = evaluate(m_best, m_residuals);
                    damping = std::max(damping * 0.2, 1e-9);
                    if (settled) step = 1000;
                } else {
                    damping *= 8;
                }
            }
            if (!better) break;
        }
        linearize();
        auto unused = m_gradient;
        if (!solve(m_normal, unused, m_count, &m_covariance)) return false;
        m_cost = cost;
        return true;
    }

    double cost() const { return m_cost; }
    // Typischer Abstand der Messungen von der Kreisbahn.
    float error() const {
        std::vector<float> d;
        for (size_t i = 0; i < m_points.size(); ++i) {
            d.push_back(length({m_residuals[i * 3], m_residuals[i * 3 + 1], m_residuals[i * 3 + 2]}) * kNoise / std::sqrt(m_points[i].weight));
        }
        std::nth_element(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(d.size() / 2), d.end());
        return d[d.size() / 2];
    }
    float sigma(int i) const { return static_cast<float>(std::sqrt(std::max(m_covariance[i][i], 0.0))) * std::max(error() / kTypical, 1.0f); }
    RealWheel wheel() const {
        RealWheel w;
        w.xMm = m_best.v[0] / kMm, w.yMm = m_best.v[1] / kMm, w.zMm = m_best.v[2] / kMm;
        w.tiltDeg = m_best.v[3] * 180 / kPi, w.yawDeg = m_best.v[4] * 180 / kPi;
        w.known = true;
        return w;
    }
    MountConfig mount() const { return mountOf(m_best); }

private:
    struct Point {
        Vec3 p;
        Pose head;
        float steering, rate;
        int group;
        float weight;
    };

    MountConfig mountOf(const Parameters& u) const {
        MountConfig m = m_mount;
        m.xMm += u.v[6] / kMm, m.yMm += u.v[7] / kMm, m.zMm += u.v[8] / kMm;
        m.tiltDownDeg += u.v[9] * 180 / kPi, m.yawDeg += u.v[10] * 180 / kPi, m.rollDeg += u.v[11] * 180 / kPi;
        return m;
    }
    Vec3 toGame(const Parameters& u, Vec3 p, const Pose& head) const {
        const Vec3 seat = transform(sensorPose(mountOf(u)), p);
        return m_mount.type == MountType::Headset ? transform(head, seat) : seat;
    }

    // Abweichungen in Vielfachen des Rauschens: je Messung drei, dann die Annahmen. Summe der Quadrate.
    double evaluate(const Parameters& u, std::vector<float>& out) const {
        const Pose sensor = sensorPose(mountOf(u));
        const Quat turn = axisAngle({0, 1, 0}, u.v[4]) * axisAngle({1, 0, 0}, -u.v[3]);
        const Pose toWheel = inverse(Pose{turn, {u.v[0], u.v[1], u.v[2]}});
        std::vector<Vec3> places(m_points.size()), mean(m_groups);
        std::vector<float> weight(m_groups);
        for (size_t i = 0; i < m_points.size(); ++i) {
            const Point& s = m_points[i];
            const Vec3 seat = transform(sensor, s.p), game = m_mount.type == MountType::Headset ? transform(s.head, seat) : seat;
            places[i] = rotate(axisAngle({0, 0, 1}, -m_direction * (s.steering + s.rate * u.v[5])), transform(toWheel, game));
            mean[static_cast<size_t>(s.group)] = mean[static_cast<size_t>(s.group)] + places[i] * s.weight;
            weight[static_cast<size_t>(s.group)] += s.weight;
        }
        out.clear();
        for (size_t g = 0; g < m_groups; ++g) mean[g] = mean[g] * (1 / std::max(weight[g], 1e-3f));
        for (size_t i = 0; i < m_points.size(); ++i) {
            const Vec3 d = (places[i] - mean[static_cast<size_t>(m_points[i].group)]) * (std::sqrt(m_points[i].weight) / kNoise);
            out.insert(out.end(), {d.x, d.y, d.z});
        }
        // Entlang der Achse verrät die Bewegung nichts: Dort liegen die Knöchel in der Ebene des Kranzes.
        for (size_t g = 0; g < m_groups; ++g) out.push_back(mean[g].z / (3 * kMm) * std::min(weight[g] / 10, 1.0f));
        constexpr float kLoose[kAll] = {0.3f, 0.3f, 0.3f, 0.35f, 0.15f, 0.03f, 0.04f, 0.04f, 0.04f, 0.2f, 0.2f, 0.2f};
        for (int i = 0; i < m_count; ++i) out.push_back((u.v[i] - m_prior.v[i]) / kLoose[i]);
        double sum = 0;
        for (const float r : out) sum += static_cast<double>(r) * r;
        return sum;
    }

    void reweight() {
        for (size_t i = 0; i < m_points.size(); ++i) {
            const float d = length({m_residuals[i * 3], m_residuals[i * 3 + 1], m_residuals[i * 3 + 2]}) * kNoise / std::sqrt(m_points[i].weight);
            m_points[i].weight = 1 / (1 + d * d / (kOutlier * kOutlier));
        }
    }

    void linearize() {
        std::vector<float> plus, minus;
        std::vector<std::vector<float>> columns;
        for (int i = 0; i < m_count; ++i) {
            constexpr float kStep = 2e-3f;
            Parameters u = m_best;
            u.v[i] += kStep;
            evaluate(u, plus);
            u.v[i] -= 2 * kStep;
            evaluate(u, minus);
            for (size_t r = 0; r < plus.size(); ++r) plus[r] = (plus[r] - minus[r]) / (2 * kStep);
            columns.push_back(plus);
        }
        for (int i = 0; i < m_count; ++i) {
            for (int j = 0; j <= i; ++j) {
                double sum = 0;
                for (size_t r = 0; r < m_residuals.size(); ++r) sum += static_cast<double>(columns[i][r]) * columns[j][r];
                m_normal[i][j] = m_normal[j][i] = sum;
            }
            double sum = 0;
            for (size_t r = 0; r < m_residuals.size(); ++r) sum += static_cast<double>(columns[i][r]) * m_residuals[r];
            m_gradient[i] = sum;
        }
    }

    MountConfig m_mount;
    float m_direction;
    int m_count;
    std::vector<Point> m_points;
    size_t m_groups = 0;
    Parameters m_prior, m_best;
    std::vector<float> m_residuals;
    std::array<std::array<double, kAll>, kAll> m_normal{}, m_covariance{};
    std::array<double, kAll> m_gradient{};
    double m_cost = 0;
};

// Steht die linke Hand rechts von der rechten, ist der Sensor andersherum montiert als eingestellt.
bool handsSwapped(std::span<const SteerSample> samples, const MountConfig& mount) {
    float sum = 0;
    int count = 0;
    const Pose sensor = sensorPose(mount);
    for (const SteerSample& s : samples) {
        if (!s.hands[0].grip || !s.hands[1].grip || std::fabs(s.steering) > 0.8f) continue;
        const Pose p = mount.type == MountType::Headset ? s.head * sensor : sensor;
        sum += transform(p, s.hands[1].point).x - transform(p, s.hands[0].point).x;
        ++count;
    }
    return count > 10 && sum / static_cast<float>(count) < -0.05f;
}

// Wie weit wurde nach links und rechts gelenkt, wie weit der Kopf gedreht? Dabei genügt eine Hand:
// Beim Lenken verdeckt oft eine die andere.
struct Reach {
    float left = 0, right = 0, yaw = 0, pitch = 0;
    int count = 0;  // Messungen
    int both = 0;   // davon mit beiden Händen
};
Reach reachOf(std::span<const SteerSample> samples) {
    Reach r;
    float yaw[2] = {9, -9}, pitch[2] = {9, -9};
    for (const SteerSample& s : samples) {
        if (!s.hands[0].grip && !s.hands[1].grip) continue;
        ++r.count;
        r.both += s.hands[0].grip && s.hands[1].grip;
        r.left = std::max(r.left, s.steering);
        r.right = std::max(r.right, -s.steering);
        const Vec3 view = rotate(s.head.q, {0, 0, -1});
        const float y = std::atan2(view.x, -view.z), p = std::asin(clampf(view.y, -1, 1));
        yaw[0] = std::min(yaw[0], y), yaw[1] = std::max(yaw[1], y);
        pitch[0] = std::min(pitch[0], p), pitch[1] = std::max(pitch[1], p);
    }
    if (r.count) r.yaw = yaw[1] - yaw[0], r.pitch = pitch[1] - pitch[0];
    return r;
}

void limit(Config& config) { config = Config::parse(config.serialize()); }

Pose mountShift(const MountConfig& from, const MountConfig& to, const Pose& head) {
    const Pose change = sensorPose(to) * inverse(sensorPose(from));
    return to.type == MountType::Headset ? head * change * inverse(head) : change;
}

}  // namespace

Pose realWheelPose(const RealWheel& w) {
    return {axisAngle({0, 1, 0}, radians(w.yawDeg)) * axisAngle({1, 0, 0}, radians(-w.tiltDeg)), {w.xMm * kMm, w.yMm * kMm, w.zMm * kMm}};
}

RealWheel realWheelFrom(const Pose& pose) {
    const Vec3 axis = rotate(pose.q, {0, 0, 1});  // zum Fahrer
    RealWheel w;
    w.xMm = pose.p.x / kMm, w.yMm = pose.p.y / kMm, w.zMm = pose.p.z / kMm;
    w.yawDeg = std::atan2(axis.x, axis.z) * 180 / kPi;
    w.tiltDeg = std::asin(clampf(axis.y, -1, 1)) * 180 / kPi;
    w.known = true;
    return w;
}

uint32_t GripWatch::update(const Hand* hand, float dt) {
    if (!hand) {
        m_lost += dt;
        if (m_lost > 0.4f) m_closed = false;  // so schnell greift niemand um
        return 0;
    }
    m_lost = 0;
    const float curl = handCurl(*hand);
    const bool closed = curl > (m_closed ? 0.75f : 1.15f);
    if (closed && !m_closed) ++m_grip;
    m_closed = closed;
    return closed ? m_grip : 0;
}

std::optional<Calibration> calibrate(std::span<const SteerSample> samples, const MountConfig& mount, const RealWheel* known,
                                     CalibrationOptions options) {
    const Reach reach = reachOf(samples);
    if (reach.left + reach.right < 0.5f) return std::nullopt;
    std::vector<MountConfig> mounts{mount};
    if (options.guess && handsSwapped(samples, mount)) mounts[0].flipped = !mount.flipped;
    // Die Montageart verrät sich erst, wenn sich der Kopf bewegt: Ein Sensor am Rig merkt davon nichts.
    if (options.guess && reach.yaw + reach.pitch > 0.35f) {
        MountConfig other;
        other.type = mount.type == MountType::Headset ? MountType::Desk : MountType::Headset;
        if (other.type == MountType::Desk) other.yMm = -450, other.zMm = -350;
        other.flipped = handsSwapped(samples, other);
        mounts.push_back(other);
    }
    std::optional<Calibration> best;
    double least = 0;
    for (size_t i = 0; i < mounts.size(); ++i) {
        for (const bool reversed : {options.reversed, !options.reversed}) {
            if (reversed != options.reversed && !options.guess) continue;
            const bool withMount = options.mount && mounts[i].type == MountType::Headset;
            Fit fit(samples, mounts[i], i ? nullptr : known, withMount, reversed ? -1.0f : 1.0f);
            if (!fit.run()) continue;
            // Eine andere Montageart muss deutlich besser passen, nicht nur ein wenig.
            const double cost = fit.cost() * (i ? 3.0 : 1.0);
            if (best && cost >= least) continue;
            least = cost;
            best.emplace();
            best->mount = fit.mount();
            best->wheel = fit.wheel();
            best->steeringReversed = reversed;
            best->errorMm = fit.error() / kMm;
            best->wheelSigmaMm = std::max({fit.sigma(0), fit.sigma(1), fit.sigma(2)}) / kMm;
            best->wheelSigmaDeg = std::max(fit.sigma(3), fit.sigma(4)) * 180 / kPi;
            best->mountFound = withMount && std::max({fit.sigma(9), fit.sigma(10), fit.sigma(11)}) < radians(4);
        }
    }
    return best;
}

HintText hintText(Hint hint) {
    switch (hint) {
        case Hint::Grab: return {"Hände ans Lenkrad", "Zum Kalibrieren mit beiden Händen fest zugreifen, etwa auf Viertel vor drei."};
        case Hint::Steer: return {"Langsam lenken", "Nicht umgreifen. Erst nach links, dann nach rechts, je etwa eine Achteldrehung."};
        case Hint::Look: return {"Weiter lenken und umsehen", "Dabei langsam nach links, rechts, oben und unten schauen."};
        case Hint::Done: return {"Fertig kalibriert", "Kleine Abweichungen gleicht das Programm beim Fahren selbst aus."};
        case Hint::Failed: return {"Das hat nicht geklappt", "Bitte noch einmal mit Strg+Alt+K. Der Sensor muss beide Hände sehen."};
        case Hint::Outline: return {"Liegt der grüne Umriss auf dem Lenkrad?", "Ja: Strg+Alt+L. Nein: mit Strg+Alt und den Pfeiltasten verschieben."};
        default: return {"", ""};
    }
}

// ---------------------------------------------------------------------------------------------

void Calibrator::start(float now, bool patient) {
    m_step = Hint::Grab;
    m_patient = patient;
    m_progress = 0;
    m_since = now;
    m_nextTry = 0;
    m_begin = m_samples.size();
}

void Calibrator::clear() { *this = {}; }

void Calibrator::recentered(const Pose& change, Config& config) {
    m_samples.clear();
    m_begin = 0;
    // Am Rig wandert der Sensor mit, dort ändert sich zwischen ihm und dem Cockpit nichts.
    if (config.mount.type != MountType::Headset || !config.wheel.real.known) return;
    config.wheel.real = realWheelFrom(change * realWheelPose(config.wheel.real));
    config.pad.place = padPlacement(change * padPose(config.pad.place), config.pad.place);
    m_jump = true;
    limit(config);
}

void Calibrator::add(const SteerSample& sample) {
    constexpr float kMemory = 90;  // Sekunden
    if (!m_samples.empty() && sample.seconds < m_samples.back().seconds) clear();  // Uhr läuft rückwärts: neues Rennen
    m_samples.push_back(sample);
    size_t old = 0;
    while (sample.seconds - m_samples[old].seconds > kMemory) ++old;
    if (old < 200) return;  // nicht bei jeder Messung umschichten
    m_samples.erase(m_samples.begin(), m_samples.begin() + static_cast<std::ptrdiff_t>(old));
    m_begin -= std::min(m_begin, old);
}

Calibrator::Result Calibrator::apply(Config& config, const Calibration& found, int car) {
    Result result{true, true, false};
    const RealWheel before = config.wheel.real;
    const Pose head = m_samples.back().head;
    const Pose change = before.known && before.known == found.wheel.known && config.mount.type == found.mount.type
                            ? realWheelPose(found.wheel) * inverse(realWheelPose(before))
                            : mountShift(config.mount, found.mount, head);
    // Die Buttonbox wurde mit den bisherigen Werten ausgerichtet und wandert deshalb mit.
    config.pad.place = padPlacement(change * padPose(config.pad.place), config.pad.place);
    config.mount = found.mount;
    config.wheel.real = found.wheel;
    config.wheel.steeringReversed = found.steeringReversed;
    if (car >= 0 && car < static_cast<int>(config.wheel.cars.size()) && !config.wheel.cars[car].enabled) {
        // Die meisten stellen ihren Sitz so ein, dass beide Lenkräder übereinanderliegen.
        WheelPlacement& w = config.wheel.cars[car];
        static_cast<Placement&>(w) = {found.wheel.xMm, found.wheel.yMm, found.wheel.zMm, found.wheel.tiltDeg, w.sizePercent};
        w.enabled = result.aligned = true;
    }
    limit(config);
    return result;
}

bool Calibrator::follow(Config& config, float now) {
    if (!config.wheel.follow || !config.wheel.real.known || now < m_nextFollow) return false;
    m_nextFollow = now + 3;
    const auto found = calibrate(m_samples, config.mount, &config.wheel.real, {false, false, config.wheel.steeringReversed});
    if (!found || found->wheelSigmaMm > 5 || found->wheelSigmaDeg > 1.5f || found->errorMm > 12) return false;
    const Pose old = realWheelPose(config.wheel.real), fresh = realWheelPose(found->wheel);
    const float away = length(fresh.p - old.p), turned = 2 * std::acos(clampf(std::fabs((conjugate(old.q) * fresh.q).w), 0, 1));
    if (away < 4 * kMm && turned < radians(0.8f)) return false;
    const Pose next = m_jump || away > 60 * kMm ? fresh : blend(old, fresh, 0.35f);
    m_jump = false;
    if (config.mount.type == MountType::Headset) {
        // Das Rig hat sich gegenüber dem Spiel verschoben, und mit ihm das echte Nummernpad.
        config.pad.place = padPlacement(next * inverse(old) * padPose(config.pad.place), config.pad.place);
    }
    config.wheel.real = realWheelFrom(next);
    limit(config);
    return true;
}

Calibrator::Result Calibrator::update(Config& config, int car, float now) {
    if (!active()) {
        if ((m_step == Hint::Done || m_step == Hint::Failed) && now - m_since > 5) m_step = Hint::None;
        return {follow(config, now), false, false};
    }
    const std::span<const SteerSample> fresh = std::span<const SteerSample>(m_samples).subspan(std::min(m_begin, m_samples.size()));
    const Reach reach = reachOf(fresh);
    constexpr float kTurn = 0.65f, kYaw = 0.45f, kPitch = 0.28f;
    const auto percent = [](float part) { return static_cast<int>(clampf(part, 0, 1) * 100 + 0.5f); };
    const bool headset = config.mount.type == MountType::Headset;
    if (m_step == Hint::Grab && reach.both > 10) m_step = Hint::Steer;
    if (m_step == Hint::Steer) {
        m_progress = percent(0.5f * (std::min(reach.left / kTurn, 1.0f) + std::min(reach.right / kTurn, 1.0f)) * std::min(reach.count / 80.0f, 1.0f));
        if (m_progress >= 100) {
            m_step = Hint::Look;
            m_progress = 0;
            m_since = now;
        }
    }
    const bool late = now - m_since > 30;
    if (m_step == Hint::Look) {
        // Am Rig genügt das Lenken, der Kopf ist dort gleichgültig.
        const float looked = headset ? 0.5f * (std::min(reach.yaw / kYaw, 1.0f) + std::min(reach.pitch / kPitch, 1.0f)) : 1;
        m_progress = percent(std::min(looked, 0.95f) * std::min((now - m_since) / 5, 1.0f));
        if ((looked >= 1 || late) && now >= m_nextTry) {
            m_nextTry = now + 1.5f;
            const auto good = [](const std::optional<Calibration>& c) {
                return c && c->errorMm < 15 && c->wheelSigmaMm < 10 && c->wheelSigmaDeg < 2;
            };
            const RealWheel* known = config.wheel.real.known ? &config.wheel.real : nullptr;
            auto found = calibrate(fresh, config.mount, known, {true, true, config.wheel.steeringReversed});
            if (!good(found)) {
                // Verliert der Sensor die Hände oft, zerfällt alles in kurze Stücke. Der Fahrer soll aber nicht umgreifen,
                // also hält jede Hand vermutlich noch dieselbe Stelle. Stimmt das nicht, passt der Kreis nicht.
                std::vector<SteerSample> joined(fresh.begin(), fresh.end());
                for (SteerSample& s : joined) {
                    for (SteerSample::Side& hand : s.hands) hand.grip = std::min(hand.grip, 1u);
                }
                found = calibrate(joined, config.mount, known, {true, true, config.wheel.steeringReversed});
            }
            // Wer sich nicht umsieht, bekommt wenigstens das Lenkrad. Der Sensor bleibt dann, wie er eingestellt ist.
            if (!good(found) && late) found = calibrate(fresh, config.mount, known, {false, true, config.wheel.steeringReversed});
            if (good(found)) {
                m_step = Hint::Done;
                m_since = now;
                m_progress = 100;
                return apply(config, *found, car);
            }
        }
    }
    if (!m_patient && now - m_since > (m_step == Hint::Look ? 45 : 90)) {
        m_step = Hint::Failed;
        m_since = now;
    }
    return {};
}

std::string Calibrator::describe() const {
    std::string out = "Sekunden; Lenkwinkel; Kopf qx qy qz qw x y z; links Griff x y z; rechts Griff x y z\n";
    for (size_t i = std::min(m_begin, m_samples.size()); i < m_samples.size(); ++i) {
        const SteerSample& s = m_samples[i];
        char line[256];
        std::snprintf(line, sizeof(line), "%.3f; %.4f; %.4f %.4f %.4f %.4f %.4f %.4f %.4f; %u %.4f %.4f %.4f; %u %.4f %.4f %.4f\n", s.seconds, s.steering,
                      s.head.q.x, s.head.q.y, s.head.q.z, s.head.q.w, s.head.p.x, s.head.p.y, s.head.p.z, s.hands[0].grip, s.hands[0].point.x,
                      s.hands[0].point.y, s.hands[0].point.z, s.hands[1].grip, s.hands[1].point.x, s.hands[1].point.y, s.hands[1].point.z);
        out += line;
    }
    return out;
}

std::optional<Pose> handCorrection(const WheelConfig& wheel, int car) {
    if (!wheel.real.known || car < 0 || car >= static_cast<int>(wheel.cars.size()) || !wheel.cars[car].enabled) return std::nullopt;
    const Pose game = wheelPose(wheel.cars[car], 0), real = realWheelPose(wheel.real);
    if (length(game.p - real.p) > 0.45f) return std::nullopt;
    return game * inverse(real);
}

}  // namespace vra
