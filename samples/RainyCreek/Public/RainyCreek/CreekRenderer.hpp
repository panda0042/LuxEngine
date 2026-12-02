#pragma once

#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <RainyCreek/Catalog.hpp>
#include <RainyCreek/CreekState.hpp>
#include <array>
#include <map>
#include <memory>
#include <optional>

namespace RainyCreek {

struct CreekRenderOptions {
    bool enhanced = true;
    bool cachedWater = true;
    bool specularAntialiasing = true;
    bool multiscaleBloom = true;
};

class CreekRenderer {
public:
    CreekRenderer();
    ~CreekRenderer();
    void Initialize(LuxEngine::GpuDevice& device, Catalog catalog, bool optimized,
                    bool preloadWater);
    void Shutdown();
    void Draw(LuxEngine::GpuDevice& device, const CreekState& state,
              const LuxEngine::PerspectiveCamera& camera, double renderTime,
              const CreekRenderOptions& quality);
    LuxEngine::Renderer3D::Statistics Statistics() const;
    bool EnvironmentReady(Lighting lighting, bool requireWaterReflection) const;

private:
    struct Part {
        LuxEngine::Mesh3D mesh;
        LuxEngine::Material3D material;
        LuxEngine::GpuTexture* texture = nullptr;
    };

    struct GpuModel {
        std::vector<Part> near;
        std::vector<Part> high;
        std::vector<Part> far;
    };

    Part LoadPart(LuxEngine::GpuDevice& device, const ModelPart& part, bool optimized);
    void LoadGround(LuxEngine::GpuDevice& device);
    const LuxEngine::Mesh3D& UpdateWater(LuxEngine::GpuDevice& device, double time, bool enhanced,
                                         bool cachedWater);
    Catalog catalog_;
    LuxEngine::Renderer3D::Context context_;
    std::map<std::string, GpuModel> models_;
    std::map<std::pair<std::filesystem::path, float>, LuxEngine::GpuTexture> modelTextures_;
    LuxEngine::Mesh3D terrain_;
    LuxEngine::Mesh3D bridge_;
    LuxEngine::Mesh3D forest_;
    LuxEngine::Mesh3D lampPost_;
    LuxEngine::Mesh3D lampGlass_;
    LuxEngine::WaterSurface water_;
    LuxEngine::WaterSurface detailedWater_;

    std::vector<LuxEngine::Mesh3D> waterFrames_;
    std::optional<Lighting> renderedLighting_;
    std::array<LuxEngine::Mesh3D, 24> rain_;
    std::array<LuxEngine::Mesh3D, 24> continuousRain_;
    LuxEngine::GpuTexture ground_, groundNormals_, lampGlassEmission_;
};

} // namespace RainyCreek
