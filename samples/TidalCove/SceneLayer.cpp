#include "Cove.hpp"
#include <LuxEngine/Runtime/SceneLayer.hpp>
#include <chrono>

namespace Cove {
namespace {
enum class SceneView { Coast, Grains, Ocean, Sunset, Field };

class ShoreLayer final : public SceneLayer {
public:
    explicit ShoreLayer(GpuDevice& gpu, SceneView mode = SceneView::Coast)
        : gpu_(gpu), grains_(mode == SceneView::Grains) {
        world_.Init(gpu);
        if (grains_)
            world_.BeginFracture();
        if (mode == SceneView::Ocean || mode == SceneView::Sunset)
            world_.SetOcean(true);
        defaults_ = world_.IsOcean() ? OceanLighting(mode == SceneView::Sunset) : Lighting();
        world_.field = mode == SceneView::Field;
    }

    void SetView(const PerspectiveCamera& camera) override {
        eye_ = camera.GetPosition();
    }

    std::optional<CoastalWaterFrame> Prepare(Render3DSettings& settings) override {
        const auto now = Clock::now();
        if (last_ != Clock::time_point{})
            accumulated_ += std::min(.1, std::chrono::duration<double>(now - last_).count());
        last_ = now;
        while (accumulated_ >= 1. / 60) {
            if (grains_ && world_.time >= .175)
                world_.BeginFracture();
            else if (!world_.IsOcean() && world_.time >= Duration)
                world_.Reset();
            world_.Direct(world_.time, grains_ ? 1. / 2400 : 1. / 60);
            accumulated_ -= 1. / 60;
        }
        if (settings.environmentPath.empty())
            settings.environmentPath = defaults_.environmentPath;
        if (settings.colorGradingLut.empty() && settings.colorGradingStrength > 0)
            settings.colorGradingLut = defaults_.colorGradingLut;
        if (settings.waterReflection.environmentPath.empty())
            settings.waterReflection.environmentPath = settings.environmentPath;
        return world_.Prepare(gpu_, settings, eye_);
    }

    void Draw(Renderer3D::Context& renderer, const PerspectiveCamera& camera) override {
        world_.Draw(renderer, camera);
    }

private:
    using Clock = std::chrono::steady_clock;
    GpuDevice& gpu_;
    bool grains_ = false;
    Render3DSettings defaults_;
    World world_;
    Clock::time_point last_{};
    double accumulated_ = 0;
    Vec3 eye_ = Tour(0).eye;
};

const bool registered =
    SceneLayer::Register("lux.tidal-cove", [](GpuDevice& gpu) -> std::unique_ptr<SceneLayer> {
        return std::make_unique<ShoreLayer>(gpu);
    });

const bool grainsRegistered = SceneLayer::Register(
    "lux.tidal-cove-grains", [](GpuDevice& gpu) -> std::unique_ptr<SceneLayer> {
        return std::make_unique<ShoreLayer>(gpu, SceneView::Grains);
    });

const bool oceanRegistered =
    SceneLayer::Register("lux.tidal-cove-ocean", [](GpuDevice& gpu) -> std::unique_ptr<SceneLayer> {
        return std::make_unique<ShoreLayer>(gpu, SceneView::Ocean);
    });

const bool sunsetRegistered = SceneLayer::Register(
    "lux.tidal-cove-sunset", [](GpuDevice& gpu) -> std::unique_ptr<SceneLayer> {
        return std::make_unique<ShoreLayer>(gpu, SceneView::Sunset);
    });

const bool fieldRegistered =
    SceneLayer::Register("lux.tidal-cove-field", [](GpuDevice& gpu) -> std::unique_ptr<SceneLayer> {
        return std::make_unique<ShoreLayer>(gpu, SceneView::Field);
    });
} // namespace
} // namespace Cove
