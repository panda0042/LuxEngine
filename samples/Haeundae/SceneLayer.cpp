#include "Landscape.hpp"
#include <LuxEngine/Runtime/SceneLayer.hpp>
#include <SDL3/SDL_filesystem.h>
#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace Haeundae {
namespace {
class CoastLayer final : public SceneLayer {
public:
    explicit CoastLayer(GpuDevice& gpu)
        : world_(gpu), dlss_(gpu.GetInfo().dlss), rayTracing_(gpu.GetInfo().rayTracing) {
        const auto* root = SDL_GetBasePath();
        if (!root)
            throw std::runtime_error("해운대 샘플의 에셋 폴더가 없습니다.");
        const auto path =
            std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(root)));
        world_.Initialize(gpu, path / "assets", 2.07);
    }

    std::optional<CoastalWaterFrame> Prepare(Render3DSettings& settings) override {
        const auto now = Clock::now();
        const double dt =
            last_ == Clock::time_point{}
                ? 0.
                : std::clamp(std::chrono::duration<double>(now - last_).count(), 0., .1);
        last_ = now;
        world_.Prepare(dt);
        settings.weatherTime = world_.Sea().Time();
        if (!dlss_)
            settings.dlss = settings.dlssQuality = false;
        if (!rayTracing_)
            settings.rayTracing = {};
        const auto t = float(std::fmod(settings.weatherTime, 64. * Beach.periodSeconds));
        return CoastalWaterFrame{t, SurfHeight, 1, Beach};
    }

    void Draw(Renderer3D::Context& renderer, const PerspectiveCamera& camera) override {
        world_.Draw(renderer, camera.GetPosition(), false);
    }

private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point last_;
    Landscape world_;
    bool dlss_, rayTracing_;
};

const bool registered =
    SceneLayer::Register("lux.haeundae", [](GpuDevice& gpu) -> std::unique_ptr<SceneLayer> {
        return std::make_unique<CoastLayer>(gpu);
    });
} // namespace
} // namespace Haeundae
