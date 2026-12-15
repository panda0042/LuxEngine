#pragma once

#include <LuxEngine/Core/Core.hpp>
#include <vector>

namespace LuxEngine {

struct SandGrainSettings {
    uint32 resolution = 1024;
    uint32 grainsPerSide = 160;
    double diameterMetres = .00036;
    double variation = .36;
    uint32 seed = 1;
};

struct SandSurface {
    double widthMetres = 0;
    std::vector<uint8> color, normal, roughness;

    bool operator==(const SandSurface&) const = default;
};

// Periodic RGBA8 detail maps. Color is sRGB. Roughness and color modulate the base at 0.5 linear.
LUX_API bool BuildSandSurface(const SandGrainSettings& settings, SandSurface& output);

} // namespace LuxEngine
