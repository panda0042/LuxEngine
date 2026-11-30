#pragma once

#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace LakesideOcean {

struct CoastalWaveBodySample {
    LuxEngine::Vec3 position;
    LuxEngine::Vec3 velocity;
    LuxEngine::OceanSample water;
};

struct CoastalWaveImpact {
    LuxEngine::Vec3 position;
    LuxEngine::Vec3 normal;
    double speed;
    double strength;
    double timeOffset;
};

class CoastalWaveContact {
public:
    std::optional<CoastalWaveImpact> Update(std::optional<CoastalWaveBodySample> current,
                                            double radius, double dt) {
        const auto finite = [](LuxEngine::Vec3 v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        if (!current || !std::isfinite(radius) || radius <= 0 || !std::isfinite(dt) || dt <= 0 ||
            !finite(current->position) || !finite(current->velocity) ||
            !finite(current->water.normal) || !finite(current->water.velocity) ||
            !std::isfinite(current->water.displacement.y)) {
            previous_.reset();
            armed_ = false;
            return std::nullopt;
        }

        const auto previous = std::exchange(previous_, current);
        const auto gap = [radius](const CoastalWaveBodySample& frame) {
            return frame.position.y - radius - frame.water.displacement.y;
        };
        const double afterGap = gap(*current);
        if (afterGap >= std::max(.018, radius * .10))
            armed_ = true;
        if (!previous || !armed_ || afterGap > 0)
            return std::nullopt;

        armed_ = false;
        const double beforeGap = gap(*previous);
        if (beforeGap <= 0)
            return std::nullopt;
        const double fraction = beforeGap / (beforeGap - afterGap);
        const auto interpolate = [fraction](LuxEngine::Vec3 a, LuxEngine::Vec3 b) {
            return a + (b - a) * fraction;
        };
        auto normal = interpolate(previous->water.normal, current->water.normal).Normalized();
        if (normal.y < 0)
            normal = normal * -1;
        const auto relative = interpolate(previous->velocity - previous->water.velocity,
                                          current->velocity - current->water.velocity);
        const double speed = -relative.Dot(normal);
        constexpr double MinimumEntrySpeed = .45;
        if (!std::isfinite(speed) || speed < MinimumEntrySpeed)
            return std::nullopt;

        auto position = interpolate(previous->position, current->position);
        position.y =
            std::lerp(previous->water.displacement.y, current->water.displacement.y, fraction);
        const double strength = std::clamp((speed - MinimumEntrySpeed) / 4., .12, 1.);
        return CoastalWaveImpact{position, normal, speed, strength, fraction * dt};
    }

private:
    std::optional<CoastalWaveBodySample> previous_;
    bool armed_ = false;
};

} // namespace LakesideOcean
