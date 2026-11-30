#pragma once

#include <LuxEngine/Renderer/RHI/Texture.hpp>
#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <array>

double TropicalShoreline(double z);
double TropicalBed(double x, double z);

class TropicalShore {
public:
    void Upload(LuxEngine::GpuDevice& device);
    void Draw(LuxEngine::Renderer3D::Context& renderer);
    void Release();

private:
    LuxEngine::Mesh3D beach_, shallows_, rocks_, trunks_, leaves_;
    std::array<LuxEngine::GpuTexture, 3> sand_, granite_;
    LuxEngine::Material3D rockMaterial_;
};
