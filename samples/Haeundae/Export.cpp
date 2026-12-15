#include "Landscape.hpp"
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Runtime/ScenePlayer.hpp>
#include <algorithm>
#include <iostream>

namespace {
using namespace Haeundae;

int Export(int argc, char** argv) {
    if (argc != 2)
        return 2;
    const auto path =
        std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(argv[1])));
    if (std::filesystem::exists(path) || std::filesystem::is_symlink(path))
        return 2;
    Scene scene;
    auto options = scene.GetSettings();
    options.renderLayer = "lux.haeundae";
    options.exposure = 1.04f;
    ConfigureBeach(options.render3D, true, true, true);
    SetSky(options.render3D, "../Assets", false, false);
    if (!scene.SetSettings(options))
        return 1;
    constexpr std::array names{"미포와 엘시티", "해운대 상공", "동백섬", "파도",     "모래와 조개",
                               "마린시티",      "파라솔",      "외해",   "젖은 모래"};
    for (int i = 0; i < int(Shot::Count); ++i) {
        const auto v = CameraAt(Shot(i));
        auto node = scene.CreateEntity(std::to_string(i + 1) + " · " + names[i]);
        auto& transform = node.GetComponent<TransformComponent>();
        const auto forward = (v.target - v.eye).Normalized();
        transform.position = v.eye;
        transform.rotation = {std::asin(forward.y), std::atan2(-forward.x, -forward.z), 0.};
        auto& camera = node.AddComponent<CameraComponent>();
        camera.isPrimary = i == 0;
        camera.isPerspective = true;
        camera.fov = v.fov;
        camera.nearClip =
            std::clamp((v.eye.y - std::max(0., Bed(v.eye.x, v.eye.z))) * .18, .002, .55);
        camera.farClip = 11000.;
    }
    if (!scene.Serialize(Utf8(path))) {
        std::cerr << Scene::GetLastSaveError() << '\n';
        return 1;
    }
    Scene reopened;
    if (!reopened.Deserialize(Utf8(path)) || reopened.GetSettings().renderLayer != "lux.haeundae" ||
        reopened.GetComponentEntityIds<CameraComponent>().size() != names.size())
        return 1;
    const auto view = ResolveScenePlayerCamera(reopened, {});
    const auto target = CameraAt(Shot::East);
    return Distance(view.position, target.eye) < .0001 &&
                   (view.target - view.position)
                           .Normalized()
                           .Dot((target.target - target.eye).Normalized()) > .99999
               ? 0
               : 1;
}
} // namespace

LUX_ENGINE_MAIN(Export)
