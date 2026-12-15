#pragma once

#include "Geometry.hpp"
#include <LuxEngine/Renderer/Water/SandSurface.hpp>

namespace Haeundae {

void ConfigureBeach(Render3DSettings& s, bool rayTracing, bool dlss, bool quality);
void SetSky(Render3DSettings& s, const std::filesystem::path& assets, bool dusk, bool cloudy);

class Landscape {
public:
    explicit Landscape(GpuDevice& device) : district_(device) {}

    void Initialize(GpuDevice& gpu, const std::filesystem::path& assets, double start);
    void Prepare(double dt);
    void Draw(Renderer3D::Context& renderer, Vec3 eye, bool fullGrid);

    const Tide& Sea() const {
        return tide_;
    }

    size_t Objects() const {
        return district_.Count();
    }

    size_t OceanTriangles() const {
        return oceanTriangles_;
    }

    size_t SprayCount() const {
        return sprayCount_;
    }

    uint32 GrainMips() const {
        return grains_[1].GetMipCount();
    }

private:
    void UploadSand(GpuDevice& gpu, const std::filesystem::path& assets);
    void UploadOcean(GpuDevice& gpu, const std::filesystem::path& assets);
    void InitSpray(GpuDevice& gpu);
    void DrawSpray(Renderer3D::Context& renderer, Vec3 eye);
    std::vector<Mesh3D> sprayBuffers_;
    std::vector<Vertex3D> drops_;
    size_t sprayIndex_ = 0, sprayCount_ = 0;
    GpuTexture bubbles_;
    District district_;
    Tide tide_;
    Material3D beach_, water_;
    std::array<GpuTexture, 3> scanned_, grains_;
    std::array<Mesh3D, 31> sand_;
    std::array<Mesh3D, 5> waves_;
    GpuTexture capillary_;
    Mesh3D horizon_, buoy_, yacht_, launch_, gull_, wing_;
    size_t oceanTriangles_ = 0;
};
} // namespace Haeundae
