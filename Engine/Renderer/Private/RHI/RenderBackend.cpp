#include "RHI/RenderBackend.hpp"
#include "Forge/ForgeBackend.hpp"

namespace LuxEngine {
Ref<Rhi::RenderBackend> Rhi::CreateRenderBackend(const GpuDeviceConfig&) {
    return std::make_shared<Forge::ForgeBackend>();
}
} // namespace LuxEngine

namespace LuxEngine::Rhi {
bool OutsideClipVolume(const Mat4& clip, const Vec3& minimum, const Vec3& maximum) {
    const Vec3 center = minimum * .5 + maximum * .5;
    const Vec3 extent = maximum * .5 - minimum * .5;
    const auto outside = [&](int row, double sign, double w) {
        const auto& m = clip.elements;
        const double x = sign * m[row] + w * m[3];
        const double y = sign * m[row + 4] + w * m[7];
        const double z = sign * m[row + 8] + w * m[11];
        const double d = sign * m[row + 12] + w * m[15];
        const double distance = x * center.x + y * center.y + z * center.z + d;
        const double radius =
            std::abs(x) * extent.x + std::abs(y) * extent.y + std::abs(z) * extent.z;
        return distance + radius < -1e-6 * (std::abs(distance) + radius + 1);
    };
    return outside(0, 1, 1) || outside(0, -1, 1) || outside(1, 1, 1) || outside(1, -1, 1) ||
           outside(2, 1, 0) || outside(2, -1, 1);
}

Scene3DRenderer::~Scene3DRenderer() = default;
RenderBackend::~RenderBackend() = default;
} // namespace LuxEngine::Rhi
