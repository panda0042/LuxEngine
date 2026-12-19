#include "Temple.hpp"
#include "AsterRidge/Landscape.hpp"
#include <LuxEngine/Runtime/SceneLayer.hpp>
#include <SDL3/SDL_filesystem.h>
#include <chrono>

namespace Mere {
namespace {
std::string Asset(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

class TempleLayer final : public SceneLayer {
public:
    explicit TempleLayer(GpuDevice& gpu) : gpu_(gpu) {
        const char* base = SDL_GetBasePath();
        if (!base)
            throw std::runtime_error("성륜의 호수 에셋 경로가 없습니다.");
        const auto root = std::filesystem::u8path(base) / "assets";
        lake_.Initialize(gpu, root, true, true);
        temple_.build(gpu);
        temple_.floor.paint.normalTexture = Asset(root / "TropicalRock/normal.png");
        temple_.floor.paint.normalScale = .28f;
        temple_.floor.paint.triplanarScale = .44f;
        temple_.trim.paint.normalTexture = temple_.floor.paint.normalTexture;
        temple_.trim.paint.normalScale = .085f;
        temple_.trim.paint.triplanarScale = .72f;
        water_ = Asset(root / "LakesideSunrise/lakeside_sunrise_water.hdr");
    }

    std::optional<CoastalWaterFrame> Prepare(Render3DSettings& settings) override {
        const auto now = Clock::now();
        if (last_ != Clock::time_point{})
            time_ += std::clamp(std::chrono::duration<double>(now - last_).count(), 0., .1);
        last_ = now;
        if (settings.waterReflection.environmentPath.empty())
            settings.waterReflection.environmentPath = water_;
        settings.weatherTime = time_;
        lake_.UpdateWater(gpu_, time_);
        return std::nullopt;
    }

    void Draw(Renderer3D::Context& renderer, const PerspectiveCamera& camera) override {
        lake_.Draw(renderer, camera, 1080);
        temple_.draw(renderer, time_, 0, 0);
    }

private:
    using Clock = std::chrono::steady_clock;
    GpuDevice& gpu_;
    AsterRidge::Landscape lake_;
    Temple temple_;
    std::string water_;
    Clock::time_point last_{};
    double time_ = 0;
};

const bool registered = SceneLayer::Register(
    "lux.astral-mere", [](GpuDevice& gpu) -> std::unique_ptr<SceneLayer> {
        return std::make_unique<TempleLayer>(gpu);
    });
}
}
