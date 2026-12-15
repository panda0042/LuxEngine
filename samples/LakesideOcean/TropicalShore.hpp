#pragma once

#include <LuxEngine/Renderer/RHI/Texture.hpp>
#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

double TropicalShoreline(double z);
double TropicalBed(double x, double z);

class TropicalShore {
public:
    void Upload(LuxEngine::GpuDevice& device, bool photographic = false);
    void Draw(LuxEngine::Renderer3D::Context& renderer, bool continuousSand);
    void Release();

private:
    LuxEngine::Mesh3D beach_, shallows_, rocks_, trunks_, leaves_;
    std::array<LuxEngine::GpuTexture, 3> sand_, granite_;

    struct RockInstance {
        LuxEngine::Mat4 transform;
        std::size_t asset;
    };

    std::vector<RockInstance> scannedRocks_;
    std::array<std::string, 2> rockAssets_;
    LuxEngine::Material3D rockMaterial_, sandMaterial_;
    bool photographic_ = false;
};
