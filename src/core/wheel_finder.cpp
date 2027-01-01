#include "core/wheel_finder.h"

#include <array>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <random>

namespace vra {
namespace {

constexpr float kSeen = 0.015f;  // so viel weiter weg muss es dahinter sein, damit etwas als verschwunden gilt

struct Pixel {
    float x, y, z;  // Pixelkoordinaten und Abstand entlang der Blickrichtung
};

// Ein Bild samt umgerechneter Lage, damit das Nachschlagen billig ist.
struct View {
    const DepthImage* image;
    Pose toEye;
    float scaleX, scaleY;

    explicit View(const DepthImage& i)
        : image(&i), toEye(inverse(i.eye)), scaleX(i.size / (i.right - i.left)), scaleY(i.size / (i.up - i.down)) {}

    std::optional<Pixel> project(Vec3 p) const {
        const Vec3 e = transform(toEye, p);
        if (e.z > -0.05f) return std::nullopt;
        const float x = (e.x / -e.z - image->left) * scaleX - 0.5f, y = (image->up - e.y / -e.z) * scaleY - 0.5f;
        if (x < 1 || y < 1 || x >= image->size - 2 || y >= image->size - 2) return std::nullopt;
        return Pixel{x, y, -e.z};
    }
    float at(int x, int y) const {
        const float z = image->z[static_cast<size_t>(y) * image->size + x];
        return z > 0 ? z : 1000.0f;  // nichts zu sehen heißt weit weg
    }
    Vec3 point(int x, int y) const {
        const float z = image->z[static_cast<size_t>(y) * image->size + x];
        return transform(image->eye, {(image->left + (x + 0.5f) / scaleX) * z, (image->up - (y + 0.5f) / scaleY) * z, -z});
    }
    // Abstand an dieser Stelle minus erwarteter Abstand. Auf glatten Flächen zwischen den Pixeln gemittelt.
    float difference(const Pixel& p) const {
        const int x = static_cast<int>(p.x), y = static_cast<int>(p.y);
        const float fx = p.x - x, fy = p.y - y;
        const float a = at(x, y), b = at(x + 1, y), c = at(x, y + 1), d = at(x + 1, y + 1);
        if (std::max({a, b, c, d}) - std::min({a, b, c, d}) < 0.015f) return lerp({a, c, 0}, {b, d, 0}, fx).x * (1 - fy) + lerp({a, c, 0}, {b, d, 0}, fx).y * fy - p.z;
        return at(x + (fx > 0.5f), y + (fy > 0.5f)) - p.z;
    }
    // Ist die Stelle samt ihrer Umgebung nicht mehr verdeckt, war dort etwas und ist jetzt weg.
    bool gone(const Pixel& p) const {
        const int cx = static_cast<int>(p.x + 0.5f), cy = static_cast<int>(p.y + 0.5f);
        for (int y = cy - 1; y <= cy + 1; ++y) {
            for (int x = cx - 1; x <= cx + 1; ++x) {
                if (at(x, y) < p.z + kSeen) return false;
            }
        }
        return true;
    }
};

// Drehachse: geht bei z = plane durch (x, y) und ist um tilt und yaw geneigt.
struct Axis {
    float v[4] = {};  // x, y in Metern, Neigung und Drehung in Radiant
    Pose pose(float plane) const {
        return {axisAngle({0, 1, 0}, v[3]) * axisAngle({1, 0, 0}, -v[2]), {v[0], v[1], plane}};
    }
};

// Ein Punkt des einen Bildes, der nach der Drehung im anderen zu sehen sein muss.
struct Pair {
    Vec3 p;
    int to;
    float turn;
};

float cost(const std::vector<Pair>& pairs, const std::vector<View>& views, const Axis& axis, float plane, float sign, float limit) {
    const Pose wheel = axis.pose(plane), back = inverse(wheel);
    // Je Drehwinkel (Bildpaar) einmal rechnen wäre schneller, so bleibt es einfach.
    float sum = 0;
    for (const Pair& pair : pairs) {
        const Vec3 w = transform(back, pair.p);
        const float c = std::cos(pair.turn * sign), s = std::sin(pair.turn * sign);
        const auto seen = views[pair.to].project(transform(wheel, {w.x * c - w.y * s, w.x * s + w.y * c, w.z}));
        // Verdeckt etwas die Stelle, sagt das wenig; fehlt sie, ist die Achse falsch.
        float miss = limit * 0.5f;
        if (seen) {
            const float d = views[pair.to].difference(*seen);
            miss = d < 0 ? std::min(-d, limit * 0.5f) : std::min(d, limit);
        }
        sum += miss;
    }
    return sum / (std::max<size_t>(pairs.size(), 1) * limit);
}

// Sucht in immer kleineren Schritten, bis nichts mehr besser wird.
float refine(Axis& axis, const std::function<float(const Axis&)>& f, float meters, float angle, float last) {
    float best = f(axis);
    for (float scale = 1; scale > last; scale *= 0.5f) {
        for (int round = 0; round < 6; ++round) {
            bool better = false;
            for (int i = 0; i < 4; ++i) {
                for (const float sign : {1.0f, -1.0f}) {
                    Axis next = axis;
                    next.v[i] += sign * scale * (i < 2 ? meters : angle);
                    const float c = f(next);
                    if (c >= best) continue;
                    best = c;
                    axis = next;
                    better = true;
                    break;
                }
            }
            if (!better) break;
        }
    }
    return best;
}

float percentile(std::vector<float> v, float part) {
    if (v.empty()) return 0;
    const auto at = v.begin() + static_cast<long>(part * static_cast<float>(v.size() - 1));
    std::nth_element(v.begin(), at, v.end());
    return *at;
}

// Was außerhalb liegt, kann kein Lenkrad sein.
bool inCockpit(Vec3 p) { return std::fabs(p.x) < 0.35f && p.y > -0.75f && p.y < 0.1f && p.z > -1.0f && p.z < -0.2f; }

// Ein Strahl von der Mitte nach außen trifft den Kranz hier.
struct Rim {
    bool seen = false;
    bool free = false;  // innen ist Luft, die Dicke ist also gemessen
    float r = 0, z = 0, radius = 0;  // Mittellinie und halbe Dicke
};
constexpr int kRays = 72;

// Sucht außen herum den Kranz. points: Punkte des Lenkrads in seinem Bezugssystem.
std::array<Rim, kRays> traceRim(const std::vector<Vec3>& points) {
    constexpr float kStep = 0.002f, kInner = 0.07f, kOuter = 0.24f;
    constexpr int kSteps = static_cast<int>((kOuter - kInner) / kStep);
    struct Cell {
        int count = 0;
        float front = -1;
    };
    std::vector<Cell> cells(static_cast<size_t>(kRays) * kSteps);
    for (const Vec3& p : points) {
        const float r = std::hypot(p.x, p.y);
        const int step = static_cast<int>((r - kInner) / kStep);
        if (r < kInner || step >= kSteps) continue;
        const int ray = static_cast<int>((std::atan2(p.y, p.x) / (2 * kPi) + 1) * kRays + 0.5f) % kRays;
        Cell& cell = cells[static_cast<size_t>(ray) * kSteps + step];
        ++cell.count;
        cell.front = std::max(cell.front, p.z);
    }
    std::array<Rim, kRays> out;
    std::array<int, kRays> edge{};
    std::vector<float> radii;
    const auto front = [&](int ray, int from, int to) {  // vorderster Punkt zwischen zwei Abständen
        float z = -1;
        for (int step = std::max(from, 0); step <= to; ++step) z = std::max(z, cells[static_cast<size_t>(ray) * kSteps + step].front);
        return z;
    };
    for (int ray = 0; ray < kRays; ++ray) {
        const Cell* line = &cells[static_cast<size_t>(ray) * kSteps];
        int outer = kSteps - 1;
        while (outer > 0 && !(line[outer].count > 1 && line[outer - 1].count > 1)) --outer;
        if (outer <= 0) continue;
        edge[ray] = outer;
        int inner = outer;
        float highest = -1;
        for (int step = outer, empty = 0; step >= 0 && empty < 3; --step) {
            // Ein Sprung nach hinten: Dort beginnt etwas anderes, etwa eine tiefer liegende Speiche.
            if (!line[step].count || (highest > -1 && line[step].front < highest - 0.022f)) {
                ++empty;
                continue;
            }
            empty = 0;
            inner = step;
            highest = std::max(highest, line[step].front);
        }
        const float width = static_cast<float>(outer - inner + 1) * kStep;
        if (width < 0.018f) continue;
        out[ray].seen = true;
        if (width > 0.046f) continue;
        out[ray] = {true, true, kInner + static_cast<float>(outer + inner + 1) * 0.5f * kStep, highest - width * 0.5f, width * 0.5f};
        radii.push_back(width * 0.5f);
    }
    // Wo eine Speiche oder ein Gehäuse anschließt, zählt der äußere Rand, und die Dicke ist die übliche.
    if (radii.size() < 4) return {};
    const float usual = percentile(radii, 0.5f);
    for (int ray = 0; ray < kRays; ++ray) {
        Rim& rim = out[ray];
        if (!rim.seen || rim.free) continue;
        const float r = kInner + static_cast<float>(edge[ray] + 1) * kStep - usual;
        rim = {true, false, r, front(ray, edge[ray] - static_cast<int>(2 * usual / kStep), edge[ray]) - usual, usual};
    }
    return out;
}

// Längstes Stück des Kranzes auf einer Seite, an das eine Hand passt. Leer: keines gefunden.
std::vector<Vec3> traceGrip(const std::array<Rim, kRays>& rim, bool left, float& radius) {
    const auto at = [&](int step) { return rim[static_cast<size_t>((left ? kRays / 2 - step : step) + kRays) % kRays]; };  // von unten nach oben
    constexpr int kReach = 14;  // 70 Grad nach oben und unten
    int bestFrom = 0, bestTo = -1;
    for (int from = -kReach; from <= kReach; ++from) {
        if (!at(from).seen) continue;
        int to = from;
        for (int step = from + 1, missing = 0; step <= kReach && missing < 3; ++step) {
            // Ein Kranz hat keine Sprünge.
            const bool fits = at(step).seen && std::fabs(at(step).r - at(to).r) < 0.012f * static_cast<float>(step - to) &&
                              std::fabs(at(step).z - at(to).z) < 0.012f * static_cast<float>(step - to);
            missing = fits ? 0 : missing + 1;
            if (fits) to = step;
        }
        if (to - from > bestTo - bestFrom) bestFrom = from, bestTo = to;
        from = to;
    }
    std::vector<float> radii;
    for (int step = bestFrom; step <= bestTo; ++step) {
        if (at(step).free) radii.push_back(at(step).radius);
    }
    if (radii.size() < 3) return {};
    radius = percentile(radii, 0.5f);
    std::vector<Vec3> path;
    for (int step = bestFrom; step <= bestTo; ++step) {
        float r = 0, z = 0, weight = 0;
        for (int near = std::max(step - 2, bestFrom); near <= std::min(step + 2, bestTo); ++near) {
            if (!at(near).seen) continue;
            const float w = near == step ? 2.0f : 1.0f;
            r += at(near).r * w, z += at(near).z * w, weight += w;
        }
        if (weight <= 0) continue;
        const float angle = 2 * kPi * static_cast<float>(left ? kRays / 2 - step : step) / kRays;
        path.push_back({r / weight * std::cos(angle), r / weight * std::sin(angle), z / weight});
    }
    float total = 0;
    for (size_t i = 1; i < path.size(); ++i) total += length(path[i] - path[i - 1]);
    if (total < 0.07f) return {};
    return path;
}

}  // namespace

std::optional<FoundWheel> findWheel(const std::vector<const DepthImage*>& images, std::string* log) {
    const auto say = [log](const char* format, ...) {
        if (!log) return;
        char text[256];
        va_list args;
        va_start(args, format);
        std::vsnprintf(text, sizeof(text), format, args);
        va_end(args);
        *log += text;
    };
    std::vector<View> views;
    for (const DepthImage* image : images) views.emplace_back(*image);
    const int n = static_cast<int>(views.size());
    std::mt19937 random(7);  // immer dieselbe Auswahl: gleiche Bilder, gleiches Ergebnis

    // 1. Punkte, die in einem anderen Bild verschwunden sind, gehören zu etwas, das sich bewegt.
    struct Point {
        Vec3 p;
        int from;
    };
    std::vector<Point> moving, all;
    for (int i = 0; i < n; ++i) {
        for (int y = 1; y + 1 < views[i].image->size; ++y) {
            for (int x = 1; x + 1 < views[i].image->size; ++x) {
                if (views[i].image->z[static_cast<size_t>(y) * views[i].image->size + x] <= 0) continue;
                const Vec3 p = views[i].point(x, y);
                if (!inCockpit(p)) continue;
                all.push_back({p, i});
                int gone = 0;
                for (int j = 0; j < n && gone < 1; ++j) {
                    if (std::fabs(images[j]->steering - images[i]->steering) < radians(8)) continue;
                    const auto at = views[j].project(p);
                    gone += at && views[j].gone(*at);
                }
                if (gone) moving.push_back({p, i});
            }
        }
    }
    say("Lenkradsuche: %d Bilder, %zu Punkte, %zu bewegt\n", n, all.size(), moving.size());
    if (moving.size() < 300) return std::nullopt;

    const auto pairsOf = [&](const std::vector<Point>& points, size_t count) {
        std::vector<Pair> pairs;
        pairs.reserve(count);
        std::uniform_int_distribution<size_t> pick(0, points.size() - 1);
        std::uniform_int_distribution<int> other(0, n - 1);
        for (size_t tries = 0; pairs.size() < count && tries < count * 4; ++tries) {
            const Point& p = points[pick(random)];
            const int j = other(random);
            const float turn = images[j]->steering - images[p.from]->steering;
            if (std::fabs(turn) < radians(8)) continue;
            pairs.push_back({p.p, j, turn});
        }
        return pairs;
    };

    // 2. Grob: alle Achsen durchprobieren, um die sich diese Punkte gedreht haben könnten.
    std::vector<float> xs, ys, zs;
    for (const Point& p : moving) xs.push_back(p.p.x), ys.push_back(p.p.y), zs.push_back(p.p.z);
    const float plane = percentile(zs, 0.5f), cx = percentile(xs, 0.5f), cy = percentile(ys, 0.5f);
    const std::vector<Pair> coarse = pairsOf(moving, 1500);
    Axis axis;
    float sign = 1, best = 1e9f;
    for (const float s : {1.0f, -1.0f}) {
        for (float tilt = -5; tilt <= 60; tilt += 7) {
            for (float y = -0.12f; y <= 0.1201f; y += 0.015f) {
                for (float x = -0.075f; x <= 0.0751f; x += 0.015f) {
                    const Axis a{{cx + x, cy + y, radians(tilt), 0}};
                    const float c = cost(coarse, views, a, plane, s, 0.03f);
                    if (c < best) best = c, axis = a, sign = s;
                }
            }
        }
    }
    const std::vector<Pair> fine = pairsOf(moving, 4000);
    const float rough = refine(axis, [&](const Axis& a) { return cost(fine, views, a, plane, sign, 0.02f); }, 0.008f, radians(4), 0.06f);
    say("  Achse grob: %.3f %.3f %.3f m, Neigung %.1f, Drehung %.1f Grad, Rest %.3f\n", axis.v[0], axis.v[1], plane, axis.v[2] * 180 / kPi,
        axis.v[3] * 180 / kPi, rough);
    if (rough > 0.45f) return std::nullopt;

    // 3. Fein: mit allem, was nahe der Achse in der Ebene des Lenkrads liegt, zweimal unabhängig.
    std::vector<Point> zone;
    float low = 0, high = 0;
    {
        const Pose back = inverse(axis.pose(plane));
        std::vector<float> depths;
        for (const Point& p : moving) {
            const Vec3 w = transform(back, p.p);
            if (std::hypot(w.x, w.y) < 0.22f) depths.push_back(w.z);
        }
        // Zum Fahrer hin ist nur der Kranz, bei geschüsselten Lenkrädern weit vor den Speichen.
        low = percentile(depths, 0.03f) - 0.02f, high = percentile(depths, 0.97f) + 0.09f;
        for (const Point& p : all) {
            const Vec3 w = transform(back, p.p);
            if (std::hypot(w.x, w.y) < 0.23f && w.z > low && w.z < high) zone.push_back(p);
        }
    }
    Axis halves[2] = {axis, axis};
    float rest = 0;
    for (Axis& half : halves) {
        std::vector<Pair> pairs = pairsOf(moving, 4000);
        const std::vector<Pair> more = pairsOf(zone, 8000);
        pairs.insert(pairs.end(), more.begin(), more.end());
        rest = refine(half, [&](const Axis& a) { return cost(pairs, views, a, plane, sign, 0.012f); }, 0.004f, radians(1.5f), 0.02f);
    }
    float apart = 0;
    for (int i = 0; i < 4; ++i) {
        apart += std::fabs(halves[0].v[i] - halves[1].v[i]) * (i < 2 ? 1.0f : 0.15f);  // Drehungen als Weg am Kranz
        axis.v[i] = 0.5f * (halves[0].v[i] + halves[1].v[i]);
    }
    say("  Achse fein: %.3f %.3f, Neigung %.1f, Drehung %.1f Grad, Rest %.3f, Abweichung %.1f mm\n", axis.v[0], axis.v[1], axis.v[2] * 180 / kPi,
        axis.v[3] * 180 / kPi, rest, apart * 1000);
    if (apart > 0.012f || std::fabs(axis.v[3]) > radians(25) || axis.v[2] < radians(-15) || axis.v[2] > radians(75)) return std::nullopt;

    // 4. Alles, was sich mitdreht, zurückgedreht übereinanderlegen: das ist das Lenkrad.
    const Pose wheel = axis.pose(plane), back = inverse(wheel);
    std::vector<Vec3> points;
    for (const Point& p : zone) {
        const Vec3 w = transform(back, p.p);
        int agree = 0, against = 0;
        for (int j = 0; j < n; ++j) {
            const float turn = (images[j]->steering - images[p.from]->steering) * sign;
            if (std::fabs(turn) < radians(8)) continue;
            const auto seen = views[j].project(transform(wheel * Pose{axisAngle({0, 0, 1}, turn), {}}, w));
            if (!seen) continue;
            const float d = views[j].difference(*seen);
            agree += std::fabs(d) < 0.007f;
            against += d > 0.012f;
        }
        if (agree >= 2 && against <= agree) points.push_back(rotate(axisAngle({0, 0, 1}, -images[p.from]->steering * sign), w));
    }
    const std::array<Rim, kRays> rim = traceRim(points);
    float radius[2] = {};
    std::vector<Vec3> grips[2] = {traceGrip(rim, true, radius[0]), traceGrip(rim, false, radius[1])};

    FoundWheel found;
    found.errorMm = apart * 1000;
    found.steeringReversed = sign < 0;
    // Ist nur eine Seite zu erkennen, ist die andere ihr Spiegelbild.
    for (int side = 0; side < 2; ++side) {
        if (!grips[side].empty() || grips[1 - side].empty()) continue;
        grips[side] = grips[1 - side];
        radius[side] = radius[1 - side];
        for (Vec3& p : grips[side]) p.x = -p.x;
    }
    float front = percentile(zs, 0.5f) - plane;
    found.grips = !grips[0].empty();
    if (found.grips) {
        front = 0;
        float weight = 0;
        for (const auto& grip : grips) {
            for (const Vec3& p : grip) front += p.z, weight += 1;
        }
        front /= weight;  // Nullpunkt in der Mitte des Kranzes, wie bei den bekannten Lenkrädern
    } else if (!points.empty()) {
        std::vector<float> depths;
        for (const Vec3& p : points) depths.push_back(p.z);
        front = percentile(depths, 0.9f);
    }
    const Vec3 middle = transform(wheel, {0, 0, front});
    WheelPlacement& w = found.place;
    w.xMm = middle.x * 1000, w.yMm = middle.y * 1000, w.zMm = middle.z * 1000;
    w.tiltDeg = axis.v[2] * 180 / kPi;
    w.yawDeg = axis.v[3] * 180 / kPi;
    w.enabled = true;
    w.found = true;
    if (found.grips) {
        w.gripRadiusMm = 500 * (radius[0] + radius[1]);
        for (int side = 0; side < 2; ++side) {
            for (const Vec3& p : grips[side]) w.grips[side].push_back((p - Vec3{0, 0, front}) * 1000);
        }
    }
    say("  Lenkrad bei %.0f %.0f %.0f mm, %zu Punkte, Griffe %zu und %zu Punkte lang, %.1f mm dick\n", w.xMm, w.yMm, w.zMm, points.size(),
        w.grips[0].size(), w.grips[1].size(), 2 * w.gripRadiusMm);
    return found;
}

int WheelFinder::bin(float steering) {
    return static_cast<int>(std::floor(steering / radians(12) + kBins * 0.5f));
}

bool WheelFinder::wants(float steering, float steeringSpeed) const {
    const int i = bin(steering);
    if (i < 0 || i >= kBins || std::fabs(steeringSpeed) > 0.6f) return false;
    // Je langsamer gelenkt wurde, desto genauer passen Bild und Lenkwinkel zusammen.
    return !m_images[i].size || m_images[i].steeringSpeed > std::max(0.05f, std::fabs(steeringSpeed) * 1.5f);
}

void WheelFinder::add(DepthImage image) {
    image.steeringSpeed = std::fabs(image.steeringSpeed);
    if (image.size > 8 && wants(image.steering, image.steeringSpeed)) m_images[bin(image.steering)] = std::move(image);
}

int WheelFinder::progress() const {
    int count = 0, first = kBins, last = -1;
    for (int i = 0; i < kBins; ++i) {
        if (!m_images[i].size) continue;
        ++count;
        first = std::min(first, i);
        last = i;
    }
    return std::min({100, count * 20, std::max(last - first, 0) * 25});
}

bool WheelFinder::ready() const { return progress() >= 100; }

std::vector<const DepthImage*> WheelFinder::images() const {
    std::vector<const DepthImage*> out;
    for (const DepthImage& image : m_images) {
        if (image.size) out.push_back(&image);
    }
    return out;
}

}  // namespace vra
