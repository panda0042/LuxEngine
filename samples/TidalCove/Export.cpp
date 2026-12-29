#include "Cove.hpp"
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/Scene.hpp>

namespace {
using namespace Cove;

int Export(int argc, char** argv) {
    const bool fracture = argc == 3 && std::string_view(argv[2]) == "--fracture";
    const bool sunset = argc == 3 && std::string_view(argv[2]) == "--sunset";
    const bool reef = argc == 3 && std::string_view(argv[2]) == "--reef";
    const bool ocean = sunset || reef || (argc == 3 && std::string_view(argv[2]) == "--ocean");
    const bool field = argc == 3 && std::string_view(argv[2]) == "--field";
    const bool single = ocean || field || fracture;
    if (argc != 2 && !single)
        return 2;
    const auto file =
        std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(argv[1])));
    if (std::filesystem::exists(file) || std::filesystem::is_symlink(file))
        return 2;
    Scene scene;
    auto settings = scene.GetSettings();
    settings.renderLayer = fracture ? "lux.tidal-cove-grains"
                           : sunset ? "lux.tidal-cove-sunset"
                           : ocean  ? "lux.tidal-cove-ocean"
                           : field  ? "lux.tidal-cove-field"
                                    : "lux.tidal-cove";
    settings.render3D = ocean ? OceanLighting(sunset) : Lighting();
    settings.render3D.colorGradingLut.clear();
    settings.render3D.environmentPath.clear();
    settings.render3D.waterReflection.environmentPath.clear();
    settings.exposure = 1.05f;
    View grainView;
    if (fracture) {
        World world;
        world.BeginFracture();
        grainView = world.FractureView(.024);
        grainView.fov = 27;
        settings.render3D.shadowRange = 1.f;
        settings.render3D.shadowResolution = 4096;
        settings.render3D.shadowNormalBias = .00004f;
        settings.render3D.gtaoRadius = .0016f;
        settings.render3D.contactShadowDistance = .004f;
        settings.render3D.depthOfFieldRadius = 13.f;
        const auto delta = grainView.eye - grainView.aim;
        settings.render3D.focusDistance = float(std::sqrt(delta.Dot(delta)));
    }
    if (!scene.SetSettings(settings))
        return 1;
    constexpr std::array times{.3, 14.5, 18., 30., 37.8};
    constexpr std::array names{"해안", "모래", "입수", "물속", "태양"};
    for (size_t i = 0; i < (single ? 1 : times.size()); i++) {
        auto node = scene.CreateEntity(fracture ? "모래 낱알"
                                       : sunset ? "노을 바다"
                                       : reef   ? "암초와 물보라"
                                       : ocean  ? "여름 바다"
                                       : field  ? "모래밭"
                                                : names[i]);
        auto& pose = node.GetComponent<TransformComponent>();
        const auto v = fracture ? grainView
                       : reef   ? ReefView(1.8)
                       : sunset ? OceanView(2.6)
                       : ocean  ? OceanView(5.63)
                       : field  ? FieldView(0)
                                : Tour(times[i]);
        const auto forward = (v.aim - v.eye).Normalized();
        pose.position = v.eye;
        pose.rotation = {std::asin(forward.y), std::atan2(-forward.x, -forward.z), 0};
        auto& camera = node.AddComponent<CameraComponent>();
        camera.isPerspective = true;
        camera.isPrimary = i == 0;
        camera.fov = v.fov;
        camera.nearClip = fracture ? .002 : .023;
        camera.farClip = fracture ? 2 : 900;
    }
    return scene.Serialize(Path(file)) ? 0 : 1;
}
} // namespace
LUX_ENGINE_MAIN(Export)
