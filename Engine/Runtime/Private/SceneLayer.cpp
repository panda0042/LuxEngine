#include <LuxEngine/Runtime/SceneLayer.hpp>
#include <map>
#include <mutex>
#include <stdexcept>

namespace LuxEngine {
namespace {
struct LayerFactories {
    std::mutex mutex;
    std::map<std::string, SceneLayer::Factory> entries;
};

LayerFactories& Factories() {
    static LayerFactories value;
    return value;
}
} // namespace

void SceneLayer::SetView(const PerspectiveCamera&) {}

bool SceneLayer::Register(std::string id, Factory factory) {
    if (id.empty() || !factory)
        return false;
    auto& registry = Factories();
    std::lock_guard lock(registry.mutex);
    return registry.entries.emplace(std::move(id), factory).second;
}

void SceneLayerPass::Reset() {
    layer_.reset();
    id_.clear();
    scene_ = nullptr;
}

void SceneLayerPass::Begin(Scene& scene, GpuDevice& gpu, Renderer3D::Context& renderer,
                           const PerspectiveCamera& camera, Render3DSettings settings) {
    const auto& id = scene.GetSettings().renderLayer;
    const auto lights = scene.ResolvePointLights(camera.GetPosition());
    if (id.empty()) {
        Reset();
        renderer.BeginScene(camera, settings, scene.GetSettings().exposure, lights);
        return;
    }
    if (!layer_ || id_ != id || scene_ != &scene) {
        SceneLayer::Factory factory;
        {
            auto& registry = Factories();
            std::lock_guard lock(registry.mutex);
            const auto it = registry.entries.find(id);
            if (it == registry.entries.end())
                throw std::runtime_error("등록되지 않은 렌더 레이어입니다. " + id);
            factory = it->second;
        }
        auto next = factory(gpu);
        if (!next)
            throw std::runtime_error("렌더 레이어를 만들 수 없습니다. " + id);
        layer_ = std::move(next);
        id_ = id;
        scene_ = &scene;
    }
    layer_->SetView(camera);
    const auto coast = layer_->Prepare(settings);
    renderer.BeginScene(camera, settings, scene.GetSettings().exposure, lights, coast);
    try {
        layer_->Draw(renderer, camera);
    } catch (...) {
        renderer.AbortScene();
        throw;
    }
}
} // namespace LuxEngine
