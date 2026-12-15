#pragma once

#include "TerrainLod.hpp"
#include <LuxEngine/Renderer/RHI/Texture.hpp>
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <array>
#include <filesystem>
#include <memory>

namespace AsterRidge {

inline constexpr LuxEngine::Vec3 Observatory{115, 147, -118};

double GroundHeight(double x, double z, bool tarn = false);
double FlightGround(double x, double z, bool tarn, bool winter);
double SnowDepth(double x, double z);
double SnowFieldHeight(double x, double z);

struct ChaletMaps {
    using Pixel = std::array<LuxEngine::uint8, 4>;
    std::vector<Pixel> wood, grainNormal, glow;
};

ChaletMaps ChaletMaterials(unsigned side);

class DriftIce final {
public:
    static constexpr size_t Count = 4;
    DriftIce();
    bool Advance(const LuxEngine::WaterSurface& water, double time);
    LuxEngine::Vec3 Position(size_t index) const;

private:
    LuxEngine::Scene scene_;
    std::array<LuxEngine::uint32, Count> ids_{};
    double lastTime_ = -1, remainder_ = 0;
};

class Landscape final {
public:
    void Initialize(LuxEngine::GpuDevice& device, const std::filesystem::path& assets,
                    bool tarn = false, bool winter = false);
    void UpdateWater(LuxEngine::GpuDevice& device, double time);
    size_t Draw(LuxEngine::Renderer3D::Context& renderer, const LuxEngine::PerspectiveCamera& view,
                LuxEngine::uint32 viewportHeight);

    size_t FarTreeCount() const {
        return farTreeCount_;
    }

    size_t DetailedTreeCount() const {
        return detailedTreeCount_;
    }

    size_t TreeCount() const {
        return plants_.size();
    }

private:
    void LoadShoreTrees(LuxEngine::GpuDevice& device, const std::filesystem::path& modelRoot);
    LuxEngine::Mesh3D ground_, forest_, structure_, glazing_, lights_, deck_, ice_, snow_, moraine_;

    struct Tile {
        TileRange range;
        LuxEngine::Mesh3D fine, coarse;
    };

    std::vector<Tile> tiles_;
    LuxEngine::WaterSurface water_;
    LuxEngine::Mesh3D floe_, frost_;
    std::unique_ptr<DriftIce> drift_;

    struct Plant {
        LuxEngine::Vec3 position;
        double height, yaw;
        LuxEngine::Mat4 model{};
        LuxEngine::MeshLodSelection lod{};
    };

    std::vector<Plant> plants_;
    size_t farTreeCount_ = 0, detailedTreeCount_ = 0;
    LuxEngine::Mesh3D farNeedles_, detailNeedles_;
    std::array<LuxEngine::Mesh3D, 3> nearTrees_;
    std::array<LuxEngine::Material3D, 3> nearTreeMaterials_;
    LuxEngine::Material3D rock_, trees_, metal_, glass_, lamps_, paving_, waterMaterial_,
        iceMaterial_, snowMaterial_, moraineMaterial_;
    LuxEngine::GpuTexture wood_, grainNormal_, glow_;
    bool tarn_ = false, winter_ = false;
};

} // namespace AsterRidge
