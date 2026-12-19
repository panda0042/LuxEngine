#pragma once

#include "LuxForgeApi.h"
#include <algorithm>
#include <array>
#include <cmath>

struct LuxTemporalBasis {
    std::array<float, 3> right{}, up{}, forward{};
    uint32_t sceneDebugView = 0;

    static uint32_t SceneDebugView(const LuxForgeScene& scene) {
        // Histogram and luminance overlays run after temporal reconstruction.
        return scene.postDebugView >= 3u ? scene.postDebugView : 0u;
    }

    void Save(const LuxForgeScene& scene) {
        std::copy_n(scene.right, 3, right.begin());
        std::copy_n(scene.up, 3, up.begin());
        std::copy_n(scene.forward, 3, forward.begin());
        sceneDebugView = SceneDebugView(scene);
    }

    bool Compatible(const LuxForgeScene& scene, double minAlignment) const {
        // Right and up include the horizontal and vertical frustum scales, unlike forward.
        const auto compatibleAxis = [minAlignment](const float* axis, const auto& previous) {
            double currentSize = 0, previousSize = 0, dot = 0;
            for (unsigned i = 0; i < 3; ++i) {
                currentSize += double(axis[i]) * axis[i];
                previousSize += double(previous[i]) * previous[i];
                dot += double(axis[i]) * previous[i];
            }
            constexpr double MaxScaleSquared = 1.25 * 1.25;
            return currentSize > 0 && previousSize > 0 &&
                   currentSize <= previousSize * MaxScaleSquared &&
                   previousSize <= currentSize * MaxScaleSquared &&
                   dot > minAlignment * std::sqrt(currentSize * previousSize);
        };
        double facing = 0;
        for (unsigned i = 0; i < 3; ++i)
            facing += double(scene.forward[i]) * forward[i];
        return sceneDebugView == SceneDebugView(scene) && facing > minAlignment &&
               compatibleAxis(scene.right, right) && compatibleAxis(scene.up, up);
    }
};
