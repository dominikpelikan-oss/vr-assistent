#include "core/light.h"

#include "core/wheel.h"

namespace vra {
namespace {

float smoothstep(float lo, float hi, float v) {
    const float t = clampf((v - lo) / (hi - lo), 0, 1);
    return t * t * (3 - 2 * t);
}
Vec3 grayed(Vec3 c, float amount) {
    const float gray = 0.25f * c.x + 0.60f * c.y + 0.15f * c.z;
    return lerp(c, {gray, gray, gray}, amount);
}

}  // namespace

SceneLight sceneLight(float altitude, float azimuth, float heading, int skies, float rain, bool roof) {
    const SceneLight day;
    const float up = std::sin(altitude), relative = azimuth - heading;
    skies = std::clamp(skies, 0, 3);
    rain = clampf(rain, 0, 1);
    constexpr float kDirect[] = {1, 0.75f, 0.35f, 0.05f}, kGray[] = {0, 0.25f, 0.6f, 0.9f}, kDiffuse[] = {1, 1.02f, 0.95f, 0.8f};

    SceneLight light;
    light.roof = roof;
    light.toSun = {std::sin(relative) * std::cos(altitude), std::max(up, 0.02f), -std::cos(relative) * std::cos(altitude)};
    light.toSun = normalizeOr(light.toSun, {0, 1, 0});

    // Je tiefer die Sonne, desto länger ihr Weg durch die Luft und desto wärmer ihr Licht.
    const float degrees = std::max(altitude, 0.0f) * 180 / kPi;
    const float air = 1 / (std::max(up, 0.0f) + 0.15f * std::pow(degrees + 3.885f, -1.253f)) - 1;
    const float shines = smoothstep(-0.02f, 0.06f, up) * kDirect[skies] * (1 - 0.9f * rain);
    // Steht die Sonne hoch oder hinter dem Fahrer, hält das Dach sie ab.
    const float window = (1 - smoothstep(0.70f, 1.15f, altitude)) * smoothstep(-0.75f, -0.25f, std::cos(relative));
    const float least = roof ? 0.25f : 0.55f, reaches = shines * (least + (1 - least) * window);
    light.sun = {day.sun.x * std::exp(-0.05f * air) * reaches, day.sun.y * std::exp(-0.11f * air) * reaches,
                 day.sun.z * std::exp(-0.24f * air) * reaches};

    constexpr float kNight = 0.08f;  // Instrumente und Scheinwerfer
    const float bright = (kNight + (1 - kNight) * smoothstep(-0.12f, 0.35f, up)) * kDiffuse[skies] * (1 - 0.25f * rain);
    light.sky = grayed(day.sky, std::max(kGray[skies], rain)) * bright;
    light.ground = grayed(day.ground, kGray[skies]) * bright;
    return light;
}

SceneLight SunLight::update(const CarState& car, bool steeringReversed, float dt) {
    const SceneState& scene = car.scene;
    if (!scene.known) return m_known ? m_light : SceneLight{};
    // Ob die Fahrtrichtung mit oder gegen den Uhrzeigersinn zählt, zeigt sich in der ersten Kurve.
    const float turned = std::remainder(scene.heading - m_heading, 2 * kPi);
    m_heading = scene.heading;
    if (m_known && car.speed > 8 && std::fabs(turned) < 0.2f) {
        m_clockwise = clampf(m_clockwise - turned * car.steering * (steeringReversed ? -1.0f : 1.0f), -0.5f, 0.5f);
    }
    const float heading = m_clockwise < -0.02f ? -scene.heading : scene.heading;
    const SceneLight next = sceneLight(scene.sunAltitude, scene.sunAzimuth, heading, scene.skies, scene.rain, carFromPath(car.car) >= 0);
    const float t = m_known ? 1 - std::exp(-dt / 0.25f) : 1;
    m_light.toSun = normalizeOr(lerp(m_light.toSun, next.toSun, t), next.toSun);
    m_light.sun = lerp(m_light.sun, next.sun, t);
    m_light.sky = lerp(m_light.sky, next.sky, t);
    m_light.ground = lerp(m_light.ground, next.ground, t);
    m_light.roof = next.roof;
    m_known = true;
    return m_light;
}

}  // namespace vra
