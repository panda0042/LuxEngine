#pragma once

#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>

#include <filesystem>
#include <vector>

class HangangGeometry {
public:
    void Upload(LuxEngine::GpuDevice& device, const std::filesystem::path& assets);
    void Draw(LuxEngine::Renderer3D::Context& renderer, double seconds) const;
    void Release();

private:
    struct Surface {
        LuxEngine::Mesh3D mesh;
        LuxEngine::Material3D material;
        LuxEngine::uint64 motionId = 0;
    };

    std::vector<Surface> surfaces_;
};
