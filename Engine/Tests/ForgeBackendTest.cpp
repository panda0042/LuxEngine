// GpuDevice running on The Forge backend (LUX_RENDER_BACKEND=forge): frame loop, clear,
// capture, resize and vsync. Exit code 77 = skipped (no display), 0 = pass.
#include "ForgeTestSupport.hpp"

using namespace ForgeTests;

namespace {
double SecondsUntil(const std::string& hhmm) {
    int hh = 0, mm = 0;
    if (std::sscanf(hhmm.c_str(), "%d:%d", &hh, &mm) != 2)
        return 0;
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
    return diff;
}
} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0); // keep output even if the process crashes
    // Optional: section names to run (basics misuse resize lifecycle frames drawing volume
    // resolutions wobble) and --wobble-frames N. No names = all sections.
    std::vector<std::string> only;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--wobble-frames" && i + 1 < argc)
            g_WobbleFrames = std::atoll(argv[++i]);
        else if (arg == "--frames-per-size" && i + 1 < argc)
            g_FramesPerSize = std::atoll(argv[++i]);
        else if (arg == "--heavy") {
            g_GrowParticles = 200000, g_GrowCubeLayers = 30, g_GrowSprites = 5000,
            g_GrowOverdraw = 60;
        } else if (arg == "--extreme") {
            g_GrowParticles = 500000, g_GrowCubeLayers = 60, g_GrowSprites = 20000,
            g_GrowOverdraw = 100;
            g_GrowSpeed = 4.0f;
            g_GrowStepMs = 150;
            g_GrowSpawnPerFrame = 25000;
        } else if (arg == "--until" && i + 1 < argc)
            g_RunSeconds = SecondsUntil(argv[++i]);
        else if (arg == "--total" && i + 1 < argc)
            g_TotalFrames = std::atoll(argv[++i]);
        else if (arg == "--stop-file" && i + 1 < argc)
            g_StopFile = argv[++i];
        else if (arg == "--scene-frames" && i + 1 < argc)
            g_SceneFrames = std::atoll(argv[++i]);
        else if (arg == "--capture-every" && i + 1 < argc)
            g_CaptureEvery = std::atoi(argv[++i]);
        else
            only.push_back(arg);
    }
    auto run = [&](const char* name, void (*section)()) {
        if (only.empty() || std::find(only.begin(), only.end(), name) != only.end())
            section();
    };
    if (!LuxEngine::Testing::HasGpuDisplay()) {
        std::printf("SKIP: no window-system display\n");
        return 77;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("FAIL: SDL video initialization: %s\n", SDL_GetError());
        return 1;
    }
    run("environment_quality", EnvironmentQuality);
    run("diagnostics", Diagnostics);
    run("basics", Basics);
    run("misuse", Misuse);
    run("ownership", Ownership);
    run("resize", Resizing);
    run("lifecycle", Lifecycle);
    run("frames", ManyFrames);
    run("drawing", Drawing);
    run("meshes", Meshes);
    run("scene3d", Scene3D);
    run("postfx", [] {
        PostProcessing();
        EmissiveModelPostProcessing();
        FogAndGlassAntialiasing();
    });
    run("lens_optics", LensOptics);
    run("scene_submission", SceneSubmission);
    run("gpu_visibility", GpuVisibility);
    run("pass_timings", PassTimings);
    run("gltf_scene_snapshot", GltfSceneSnapshot);
#if defined(_WIN32)
    run("temporal_pipelines", [] {
        TemporalPipelineSelection(false);
        TemporalPipelineSelection(true);
    });
#endif
    run("water_composite", WaterComposite);
    run("ocean_fft", OceanFft);
    run("ray_traced_lighting", [] {
        RayTracedLighting();
        RayInstancePool();
    });
    run("restir_lighting", RestirLighting);
    run("object_motion", ObjectMotion);
    run("taa_quality", [] {
        TemporalDetails();
        TemporalSilhouette();
    });
    run("froxel_fog", FroxelFog);
    run("nvidia_dlss", NvidiaDlss);
    run("ray_emissive", RayEmissive);
    run("virtual_shadow_map", VirtualShadowMap);
    run("materials", MaterialModes);
    run("material_textures", MaterialTextures);
    run("radiance_cascades", RadianceCascades);
    run("large_mips", LargeMipTexture);
    run("screen_lighting", ScreenLighting);
    run("volume", Volume);
    run("resolutions", Resolutions);
    run("wobble", Wobble);
    // Long-running: only when asked for by name.
    if (std::find(only.begin(), only.end(), "endurance") != only.end())
        Endurance();
    if (std::find(only.begin(), only.end(), "stress") != only.end())
        Stress();
    if (std::find(only.begin(), only.end(), "mix") != only.end())
        Mix();
    if (std::find(only.begin(), only.end(), "grow") != only.end())
        Grow();
    std::fflush(stdout);
    SDL_Quit();
    const int result = g_Failures == 0 ? 0 : 1;
    std::printf("%s: %d checks, %d failures\n", result == 0 ? "PASS" : "FAIL", g_Checks,
                g_Failures);
    return result;
}
