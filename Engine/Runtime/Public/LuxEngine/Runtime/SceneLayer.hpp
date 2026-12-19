#pragma once

#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <memory>
#include <string>

namespace LuxEngine {

class SceneLayer {
public:
    using Factory = std::unique_ptr<SceneLayer> (*)(GpuDevice&);
    virtual ~SceneLayer() = default;
    virtual void SetView(const PerspectiveCamera& camera);
    virtual std::optional<CoastalWaterFrame> Prepare(Render3DSettings& settings) = 0;
    virtual void Draw(Renderer3D::Context& renderer, const PerspectiveCamera& camera) = 0;
    static bool Register(std::string id, Factory factory);
};

class SceneLayerPass {
public:
    void Begin(Scene& scene, GpuDevice& gpu, Renderer3D::Context& renderer,
               const PerspectiveCamera& camera, Render3DSettings settings);
    void Reset();

private:
    std::unique_ptr<SceneLayer> layer_;
    std::string id_;
    const Scene* scene_ = nullptr;
};

} // namespace LuxEngine
