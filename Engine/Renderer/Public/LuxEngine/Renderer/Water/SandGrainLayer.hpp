#pragma once

#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>

namespace LuxEngine {

struct SandPatch {
    Vec3 origin, across, along;
    uint32 seed = 0;
    float moisture = 0;
};

struct SandLayerStats {
    uint32 patches = 0, clipped = 0, subpixel = 0;
    uint64 grains = 0;
};

class LUX_API SandGrainLayer {
public:
    bool Initialize(GpuDevice& gpu, uint32 grainsPerEdge = 64, uint32 seed = 1);
    std::optional<SandLayerStats> Draw(Renderer3D::Context& renderer,
                                       const PerspectiveCamera& camera, uint32 height,
                                       std::span<const SandPatch> patches,
                                       bool fullDensity = false);
    uint32 GrainsPerPatch() const;

private:
    struct Instance {
        Mat4 transform;
        Vec4 tint;
    };

    static constexpr size_t Variants = 8;
    std::array<Mesh3D, Variants> tiles_;
    std::array<std::vector<Instance>, Variants> groups_;
    uint32 side_ = 0;
};
} // namespace LuxEngine
