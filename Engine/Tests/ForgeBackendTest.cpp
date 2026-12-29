#include "ForgeTestSupport.hpp"
#include <charconv>
#include <string_view>

using namespace ForgeTests;

namespace {
struct Section {
    std::string_view name;
    void (*run)();
    bool explicitOnly = false;
    bool selected = false;
};

template <class T> bool ParseNumber(std::string_view text, T& value, int minimum = 1) {
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && value >= minimum;
}

bool ParseDeadline(std::string_view time) {
    const auto colon = time.find(':');
    int hh = 0, mm = 0;
    if ((colon != 1 && colon != 2) || time.size() != colon + 3 ||
        !ParseNumber(time.substr(0, colon), hh, 0) || hh > 23 ||
        !ParseNumber(time.substr(colon + 1), mm, 0) || mm > 59)
        return false;
    std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    std::tm target = local;
    target.tm_hour = hh, target.tm_min = mm, target.tm_sec = 0;
    double diff = std::difftime(std::mktime(&target), now);
    if (diff < 0)
        diff += 24 * 3600;
    g_RunSeconds = diff;
    return true;
}

bool ParseArguments(int argc, char** argv, std::span<Section> sections) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (!arg.starts_with('-')) {
            const auto section =
                std::find_if(sections.begin(), sections.end(),
                             [arg](const Section& item) { return item.name == arg; });
            if (section == sections.end()) {
                std::fprintf(stderr, "Unknown section: %s\n", argv[i]);
                return false;
            }
            section->selected = true;
            continue;
        }
        if (arg == "--heavy") {
            g_GrowParticles = 200000;
            g_GrowCubeLayers = 30;
            g_GrowSprites = 5000;
            g_GrowOverdraw = 60;
            continue;
        }
        if (arg == "--extreme") {
            g_GrowParticles = 500000;
            g_GrowCubeLayers = 60;
            g_GrowSprites = 20000;
            g_GrowOverdraw = 100;
            g_GrowSpeed = 4.0f;
            g_GrowStepMs = 150;
            g_GrowSpawnPerFrame = 25000;
            continue;
        }

        const std::string_view value = i + 1 < argc ? argv[i + 1] : "";
        bool valid = true;
        if (arg == "--wobble-frames")
            valid = ParseNumber(value, g_WobbleFrames);
        else if (arg == "--frames-per-size")
            valid = ParseNumber(value, g_FramesPerSize);
        else if (arg == "--until")
            valid = ParseDeadline(value);
        else if (arg == "--total")
            valid = ParseNumber(value, g_TotalFrames, 0);
        else if (arg == "--stop-file")
            g_StopFile = value;
        else if (arg == "--scene-frames")
            valid = ParseNumber(value, g_SceneFrames);
        else if (arg == "--capture-every")
            valid = ParseNumber(value, g_CaptureEvery, 0);
        else {
            std::fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return false;
        }
        if (value.empty() || value.starts_with("--")) {
            std::fprintf(stderr, "Missing value for %s\n", argv[i]);
            return false;
        }
        if (!valid) {
            std::fprintf(stderr, "Invalid value for %s: %s\n", argv[i], argv[i + 1]);
            return false;
        }
        ++i;
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Section sections[] = {
        {"environment_quality", EnvironmentQuality},
        {"local_photometric_lights", LocalPhotometricLights},
        {"diagnostics", Diagnostics},
        {"basics", Basics},
        {"misuse", Misuse},
        {"ownership", Ownership},
        {"resize", Resizing},
        {"lifecycle", Lifecycle},
        {"frames", ManyFrames},
        {"drawing", Drawing},
        {"meshes", Meshes},
        {"scene3d", Scene3D},
        {"postfx",
         [] {
             PostProcessing();
             EmissiveModelPostProcessing();
             FogAndGlassAntialiasing();
         }},
        {"lens_optics", LensOptics},
        {"scene_submission", SceneSubmission},
        {"gpu_visibility", GpuVisibility},
        {"pass_timings", PassTimings},
        {"gltf_scene_snapshot", GltfSceneSnapshot},
#if defined(_WIN32)
        {"scene_descriptors", SceneDescriptors},
        {"temporal_pipelines",
         [] {
             TemporalPipelineSelection(false);
             TemporalPipelineSelection(true);
         }},
#endif
        {"water_composite", WaterComposite},
        {"ocean_fft", OceanFft},
        {"ray_traced_lighting",
         [] {
             RayTracedLighting();
             RayInstancePool();
         }},
        {"restir_lighting", RestirLighting},
        {"object_motion", ObjectMotion},
        {"taa_quality",
         [] {
             TemporalDetails();
             TemporalSilhouette();
         }},
        {"froxel_fog", FroxelFog},
        {"nvidia_dlss", NvidiaDlss},
        {"ray_emissive", RayEmissive},
        {"virtual_shadow_map", VirtualShadowMap},
        {"materials", MaterialModes},
        {"material_textures", MaterialTextures},
        {"radiance_cascades", RadianceCascades},
        {"large_mips", LargeMipTexture},
        {"screen_lighting", ScreenLighting},
        {"volume", Volume},
        {"resolutions", Resolutions},
        {"wobble", Wobble},
        {"endurance", Endurance, true},
        {"stress", Stress, true},
        {"mix", Mix, true},
        {"grow", Grow, true},
    };
    if (!ParseArguments(argc, argv, sections))
        return 1;
    if (!LuxEngine::Testing::HasGpuDisplay()) {
        std::printf("SKIP: no window-system display\n");
        return 77;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("FAIL: SDL video initialization: %s\n", SDL_GetError());
        return 1;
    }
    const bool useDefaults = std::none_of(std::begin(sections), std::end(sections),
                                          [](const Section& section) { return section.selected; });
    for (const auto& section : sections) {
        if (section.selected || (useDefaults && !section.explicitOnly))
            section.run();
    }
    std::fflush(stdout);
    SDL_Quit();
    const int result = g_Failures == 0 ? 0 : 1;
    std::printf("%s: %d checks, %d failures\n", result == 0 ? "PASS" : "FAIL", g_Checks,
                g_Failures);
    return result;
}
