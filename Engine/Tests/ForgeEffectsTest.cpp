#include "ForgeTestSupport.hpp"

namespace ForgeTests {

void WaterComposite() {
    std::printf("[water_composite]\n");
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(192, 192, config, true);
    if (!session.ok)
        return Check(false, "session for water compositing");

    const std::array<Vertex3D, 4> quad{{{{-.5, -.5, 0}, {0, 0, 1}, {0, 0}},
                                        {{.5, -.5, 0}, {0, 0, 1}, {1, 0}},
                                        {{.5, .5, 0}, {0, 0, 1}, {1, 1}},
                                        {{-.5, .5, 0}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D mesh, crest, sloped;
    auto crestVertices = quad;
    auto slopedVertices = quad;
    for (auto& vertex : crestVertices)
        vertex.color.w = 0;
    for (auto& vertex : slopedVertices)
        vertex.normal = {.8, 0, .6};
    if (!mesh.Upload(&session.gpu, quad, indices) ||
        !crest.Upload(&session.gpu, crestVertices, indices) ||
        !sloped.Upload(&session.gpu, slopedVertices, indices))
        return Check(false, "water fixture meshes upload");

    Renderer3D::Context context(&session.gpu);
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.shadows = false;
    settings.toneMapping = false;
    settings.environmentColor = {.5, .5, .5};
    settings.sun.intensity = 0;
    PerspectiveCamera camera(ToRadians(60), 1, .1f, 100);
    camera.SetPosition({0, 0, 3});

    const auto draw = [&](const Mesh3D* surface, Vec3 absorption, double floorDepth,
                          Vec4 floorColor, bool foreground, bool stripes, double markerX = 0.,
                          Vec4 waterColor = {0, 0, 0, 1},
                          std::optional<CoastalWaterFrame> coastalWater = std::nullopt) {
        GpuFrameCapture result;
        if (!CaptureFrame(session, result, [&] {
                if (!session.gpu.Clear(0, 0, 0, 1))
                    return false;
                context.BeginScene(camera, SceneRenderView(settings, 1, {}, coastalWater));
                Material3D floor;
                floor.albedoColor = floorColor;
                if (stripes) {
                    floor.albedoColor = {1, 0, 0, 1};
                    context.DrawMesh(mesh,
                                     Mat4::Translate({-3, 0, -floorDepth}) * Mat4::Scale({6, 6, 1}),
                                     floor);
                    floor.albedoColor = {0, 1, 0, 1};
                    context.DrawMesh(
                        mesh, Mat4::Translate({3, 0, -floorDepth}) * Mat4::Scale({6, 6, 1}), floor);
                } else {
                    context.DrawMesh(
                        mesh, Mat4::Translate({0, 0, -floorDepth}) * Mat4::Scale({6, 6, 1}), floor);
                }
                if (foreground) {
                    Material3D marker;
                    marker.albedoColor = {1, 0, 0, 1};
                    context.DrawMesh(
                        mesh, Mat4::Translate({markerX, 0, .5}) * Mat4::Scale({.5, .5, 1}), marker);
                }
                if (surface) {
                    Material3D water;
                    water.albedoColor = waterColor;
                    water.roughness = .06f;
                    water.water = WaterMaterial3D{absorption, 1.333f};
                    context.DrawMesh(*surface, Mat4::Scale({2, 2, 1}), water);
                }
                context.EndScene();
                return context.GetLastAssetError().empty();
            })) {
            std::printf("  water frame failed: %s / %s\n", context.GetLastAssetError().c_str(),
                        session.gpu.GetLastError().c_str());
            Check(false, "water frame captures");
            return GpuFrameCapture{};
        }
        return result;
    };
    const auto read = [](const GpuFrameCapture& frame, float x = .5f) {
        return frame.rgba.empty() ? std::array<int, 4>{} : At(frame, x, .5f);
    };
    const auto clearWater = read(draw(&mesh, {}, 1.5, {1, 1, 1, 1}, false, false));
    const auto absorbed = read(draw(&mesh, {1.2, 0, 0}, 1.5, {1, 1, 1, 1}, false, false));
    const auto deep = read(draw(&mesh, {}, 1.5, {0, 0, 0, 1}, false, false));
    const auto shore = read(draw(&mesh, {}, .07, {0, 0, 0, 1}, false, false));
    const auto crestFoam = read(draw(&crest, {}, 1.5, {0, 0, 0, 1}, false, false));
    const auto marker = read(draw(nullptr, {}, 1.5, {1, 1, 1, 1}, true, false));
    CoastalWaterFrame submergedFrame{1, 0, 1, std::nullopt, 0.};
    submergedFrame.optics.cameraWaveHeight = .18;
    submergedFrame.optics.extinction = {1.5, 0, 0};
    submergedFrame.optics.scatterColor = {};
    const auto submergedWhite =
        read(draw(nullptr, {}, 1.5, {1, 1, 1, 1}, false, false, 0., {0, 0, 0, 1}, submergedFrame));
    submergedFrame.optics.cameraWaveHeight = -.18;
    const auto dryWhite =
        read(draw(nullptr, {}, 1.5, {1, 1, 1, 1}, false, false, 0., {0, 0, 0, 1}, submergedFrame));
    Check(dryWhite[0] > submergedWhite[0] + 100 && std::abs(dryWhite[1] - submergedWhite[1]) < 3,
          "camera wave height selects underwater transport per channel");
    const auto markerOverWater = read(draw(&mesh, {1.2, 0, 0}, 1.5, {1, 1, 1, 1}, true, false));
    const auto unbent = draw(&mesh, {}, 1.5, {}, false, true);
    const auto refracted = draw(&sloped, {}, 1.5, {}, false, true);
    const auto baseSide = read(unbent, .505f);
    const auto bentSide = read(refracted, .505f);
    std::printf("  water center clear=%d,%d,%d absorbed=%d,%d,%d deep=%d shore=%d crest=%d\n",
                clearWater[0], clearWater[1], clearWater[2], absorbed[0], absorbed[1], absorbed[2],
                deep[0], shore[0], crestFoam[0]);
    std::printf("  water boundary unbent=%d,%d refracted=%d,%d\n", baseSide[0], baseSide[1],
                bentSide[0], bentSide[1]);
    Check(absorbed[0] + 60 < clearWater[0] && std::abs(absorbed[1] - clearWater[1]) < 4,
          "water uses scene depth and per-channel Beer-Lambert absorption");
    Check(shore[0] > deep[0] + 45 && crestFoam[0] > deep[0] + 45,
          "shore and crest foam brighten water independently");
    const Vec4 nearlyTransparent{0, 0, 0, .02f};
    const auto nearClear =
        read(draw(&mesh, {1.2, 0, 0}, 1.5, {1, 1, 1, 1}, false, false, 0., nearlyTransparent));
    const auto thinWater =
        read(draw(&mesh, {}, 1.5, {0, 0, 0, 1}, false, false, 0., nearlyTransparent));
    const auto thinCrest =
        read(draw(&crest, {}, 1.5, {0, 0, 0, 1}, false, false, 0., nearlyTransparent));
    std::printf("  water opacity 1.00 red=%d, 0.02 red=%d, unabsorbed red=%d\n", absorbed[0],
                nearClear[0], clearWater[0]);
    Check(std::abs(nearClear[0] - clearWater[0]) <= 4 && nearClear[0] > absorbed[0] + 60,
          "near-zero water opacity transmits background light through the water body");
    Check(thinWater == deep && thinCrest == crestFoam,
          "water opacity leaves the independent foam coverage and surface reflection intact");
    const Vec4 oceanTint{.034f, .22f, .40f, .12f};
    const Vec4 warmSurface{1, .25f, .05f, 1};
    const auto deepOcean = read(draw(&mesh, {1.2, .3, .15}, 150, warmSurface, false, false, 0.,
                                     oceanTint, CoastalWaterFrame{}));
    const auto shallowOcean = read(draw(&mesh, {1.2, .3, .15}, 1.5, warmSurface, false, false, 0.,
                                        oceanTint, CoastalWaterFrame{}));
    std::printf("  ocean background rgb=%d,%d,%d, submerged geometry rgb=%d,%d,%d\n", deepOcean[0],
                deepOcean[1], deepOcean[2], shallowOcean[0], shallowOcean[1], shallowOcean[2]);
    Check(deepOcean[2] > deepOcean[0] + 35 && shallowOcean[0] > shallowOcean[2] + 35,
          "ocean refraction transmits submerged objects and tints rays with no geometry");
    Check(markerOverWater == marker && marker[0] > 150 && marker[1] == 0,
          "opaque geometry in front of water retains its color and depth");
    Check(baseSide[1] > baseSide[0] + 40 && bentSide[0] > bentSide[1] + 30,
          "slope refracts the opaque scene across a color boundary");

    const auto backgroundRed = Vec4{1, 0, 0, 1};
    const auto backgroundBlue = Vec4{0, 0, 1, 1};
    const auto waterWithoutMarker = draw(&sloped, {}, 1.5, backgroundBlue, false, false);
    int edgeBleed = 0;
    for (double offset : {0., .006, .012}) {
        const auto markerMask = draw(nullptr, {}, 1.5, backgroundBlue, true, false, offset);
        const auto waterWithMarker = draw(&sloped, {}, 1.5, backgroundBlue, true, false, offset);
        if (waterWithoutMarker.rgba.empty() ||
            markerMask.rgba.size() != waterWithoutMarker.rgba.size() ||
            waterWithMarker.rgba.size() != waterWithoutMarker.rgba.size())
            return Check(false, "silhouette filtering frames capture");
        for (size_t pixel = 0; pixel < markerMask.rgba.size(); pixel += 4) {
            if (markerMask.rgba[pixel] < 20)
                edgeBleed = std::max(edgeBleed, int(waterWithMarker.rgba[pixel]) -
                                                    int(waterWithoutMarker.rgba[pixel]));
        }
    }
    std::printf("  foreground red leaked into refracted water by %d levels\n", edgeBleed);
    Check(edgeBleed <= 5, "water does not sample foreground colors across the depth edge");

    const auto waterOnly = draw(&mesh, {}, 1.5, backgroundBlue, false, false);
    settings.temporalAntialiasing = true;
    constexpr double overlayWidth = .45, frontDepth = .5;
    const auto captureBlendedWater = [&](GpuFrameCapture& frame, double redX) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            Material3D floor;
            floor.albedoColor = backgroundBlue;
            context.DrawMesh(mesh, Mat4::Translate({0, 0, -1.5}) * Mat4::Scale({6, 6, 1}), floor);
            Material3D water;
            water.albedoColor = {0, 0, 0, 1};
            water.roughness = .06f;
            water.water = WaterMaterial3D{{}, 1.333f};
            context.DrawMesh(mesh, Mat4::Scale({2, 2, 1}), water);
            Material3D overlay;
            overlay.alphaMode = MaterialAlphaMode::Blend;
            overlay.albedoColor = {1, 0, 0, .8f};
            context.DrawMesh(
                mesh, Mat4::Translate({redX, 0, frontDepth}) * Mat4::Scale({overlayWidth, .45, 1}),
                overlay);
            overlay.albedoColor = {0, 1, 0, .8f};
            context.DrawMesh(mesh, Mat4::Translate({-.56, 0, -.5}) * Mat4::Scale({.4, .4, 1}),
                             overlay);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    GpuFrameCapture initialBlend, movedBlend, foggedBlend;
    if (waterOnly.rgba.empty() || !captureBlendedWater(initialBlend, 0))
        return Check(false, "water and transparent overlays capture with TAA enabled");
    Check(session.gpu.GetFrameStats().temporalResolvePasses == 1,
          "water with transparent overlays runs the temporal resolve");
    const double worldPixel = 2 * (3 - frontDepth) * std::tan(ToRadians(30)) / initialBlend.width;
    const double movedRed = overlayWidth * .5 + worldPixel;
    if (!captureBlendedWater(movedBlend, movedRed))
        return Check(false, "moving overlay captures with temporal history");
    const auto temporalStats = session.gpu.GetFrameStats();
    Check(temporalStats.temporalResolvePasses == 1 && temporalStats.temporalHistoryPasses == 1,
          "water temporal history survives transparent overlays");
    const auto redBefore = read(initialBlend);
    const auto redAfter = read(movedBlend, .56f);
    const auto previousRed = read(movedBlend);
    const auto adjacentRed = read(movedBlend, .5f + 1.5f / movedBlend.width);
    const auto openWater = read(waterOnly);
    const auto hiddenGreen = read(movedBlend, .36f);
    const auto openLeftWater = read(waterOnly, .36f);
    Check(redBefore[0] > redBefore[2] + 40 && redAfter[0] > redAfter[2] + 40 &&
              adjacentRed[0] > adjacentRed[2] + 40,
          "a transparent overlay in front of water blends at its current position");
    Check(std::abs(previousRed[0] - openWater[0]) <= 4,
          "the previous overlay pixel returns to water even beside a current red pixel");
    Check(std::abs(hiddenGreen[1] - openLeftWater[1]) <= 4,
          "water depth hides transparent geometry behind the surface");

    settings.fog = {{.5, .5, .5}, .025f, 30, .12f, 0, .12f, false};
    if (!captureBlendedWater(foggedBlend, movedRed))
        return Check(false, "fog captures with temporal water and overlays");
    const auto fogStats = session.gpu.GetFrameStats();
    const auto foggedRed = read(foggedBlend, .56f);
    Check(fogStats.volumetricFogPasses == 1 && fogStats.temporalHistoryPasses == 1 &&
              foggedRed[0] > foggedRed[2] + 30,
          "fog composites the resolved water and its current transparent overlays");
    settings.fog = {};
    settings.temporalAntialiasing = false;

    camera.SetPosition({0, 0, -1});
    const auto transmittedRed = read(draw(&mesh, {}, -1, backgroundRed, false, false));
    const auto transmittedBlue = read(draw(&mesh, {}, -1, backgroundBlue, false, false));
    Check(transmittedRed[0] > transmittedRed[2] + 40 &&
              transmittedBlue[2] > transmittedBlue[0] + 40,
          "an underwater ray below the critical angle transmits the background color");
    const Vec3 underwaterAbsorption{.72, .25, .15};
    const auto nearAir = read(draw(&mesh, underwaterAbsorption, -1, backgroundRed, false, false));
    const auto farAir = read(draw(&mesh, underwaterAbsorption, -3, backgroundRed, false, false));
    camera.SetPosition({0, 0, -2});
    const auto deeperCamera =
        read(draw(&mesh, underwaterAbsorption, -1, backgroundRed, false, false));
    std::printf("  underwater absorption near air=%d far air=%d deeper camera=%d\n", nearAir[0],
                farAir[0], deeperCamera[0]);
    Check(std::abs(nearAir[0] - farAir[0]) <= 2 && nearAir[0] > deeperCamera[0] + 18,
          "underwater absorption depends on the camera distance in water");
    camera.SetPosition({2.5, 0, -1});
    const auto reflectedRed = read(draw(&mesh, {}, -1, backgroundRed, false, false));
    const auto reflectedBlue = read(draw(&mesh, {}, -1, backgroundBlue, false, false));
    Check(reflectedRed == reflectedBlue && reflectedRed[0] > 100 &&
              reflectedRed[0] == reflectedRed[2],
          "total internal reflection excludes the background without ray queries");
    camera.SetPosition({0, 0, 3});

    settings.environmentColor = {0, 0, 0};
    settings.sun = {{0, 0, -1}, {1, 1, 1}, .5f};
    const auto glint = [&](float indexOfRefraction) {
        GpuFrameCapture frame;
        if (!CaptureFrame(session, frame, [&] {
                if (!session.gpu.Clear(0, 0, 0, 1))
                    return false;
                context.BeginScene(camera, SceneRenderView(settings, 1));
                Material3D water = WaterSurface::MakeMaterial();
                water.albedoColor = {0, 0, 0, 1};
                water.roughness = .3f;
                water.specularAntialiasing = true;
                water.water->indexOfRefraction = indexOfRefraction;
                context.DrawMesh(mesh, Mat4::Scale({2, 2, 1}), water);
                context.EndScene();
                return context.GetLastAssetError().empty();
            })) {
            Check(false, "water glint frame captures");
            return 0;
        }
        return read(frame)[0];
    };
    const int lowIorGlint = glint(1.1f);
    const int waterGlint = glint(1.333f);
    Check(lowIorGlint > 0 && waterGlint > lowIorGlint + 20,
          "directional glint uses the water material's index of refraction");

    settings.sun.intensity = 0;
    settings.rayTracing.waterReflections = true;
    settings.waterReflection.temporalAntialiasing = true;
    const auto waterHistory = [&](uint32 resolve, uint32 history, const char* description) {
        const auto capture = draw(&mesh, {}, 1.5, backgroundBlue, false, false);
        const auto stats = session.gpu.GetFrameStats();
        Check(!capture.rgba.empty() && stats.waterTemporalResolvePasses == resolve &&
                  stats.waterTemporalHistoryPasses == history && stats.temporalResolvePasses == 0,
              description);
        return capture.width;
    };
    if (!session.gpu.GetInfo().rayTracing) {
        waterHistory(0, 0, "water reflection filtering preserves the raster fallback");
    } else {
        waterHistory(1, 0, "water reflection filtering starts without scene TAA");
        waterHistory(1, 1, "water reflection filtering reuses its own history");
        camera.SetPerspective(ToRadians(63), 1, .1, 100);
        waterHistory(1, 1, "a small zoom keeps independent water history");
        camera.SetPerspective(ToRadians(63), 2, .1, 100);
        waterHistory(1, 0, "a horizontal projection cut rejects independent water history");
        waterHistory(1, 1, "water history recovers after a horizontal cut");
        camera.SetPerspective(ToRadians(60), 1, .1, 100);
        waterHistory(1, 0, "restoring the horizontal projection rejects stale water history");
        camera.SetUp({1, 0, 0});
        waterHistory(1, 0, "rolling the camera rejects independent water history");
        waterHistory(1, 1, "water history recovers after a roll cut");
        camera.SetUp({0, 1, 0});
        settings.waterReflection.temporalAntialiasing = false;
        waterHistory(0, 0, "turning off water reflection filtering stops its resolve");
        settings.waterReflection.temporalAntialiasing = true;
        waterHistory(1, 0, "re-enabled water reflection filtering starts with fresh history");
        const auto width = waterHistory(1, 1, "water reflection history rebuilds before resize");
        if (!session.window.SetSize(216, 216))
            return Check(false, "the water history test window resizes");
        const auto resized = waterHistory(1, 0, "resize invalidates water reflection history");
        Check(resized > width, "water filtering renders at the resized dimensions");

        settings.waterReflection.temporalAntialiasing = false;
        waterHistory(0, 0, "a frame without either filter clears the consecutive water history");
        settings.waterReflection.temporalAntialiasing = true;
        settings.temporalAntialiasing = true;
        auto previousFrame = session.gpu.GetFrameStats().frameIndex;
        for (uint32 history : {0u, 1u}) {
            const auto capture = draw(&mesh, {}, 1.5, backgroundBlue, false, false);
            const auto stats = session.gpu.GetFrameStats();
            Check(!capture.rgba.empty() && stats.frameIndex == previousFrame + 1 &&
                      stats.submissions == 1 && stats.waterTemporalResolvePasses == 1 &&
                      stats.temporalResolvePasses == 1 &&
                      stats.waterTemporalHistoryPasses == history &&
                      stats.temporalHistoryPasses == history,
                  history ? "submitted frame reports both water and scene TAA histories"
                          : "submitted frame starts both water and scene TAA resolves");
            previousFrame = stats.frameIndex;
        }
    }
    Check(session.gpu.GetCounters().validationErrors == 0,
          "the opaque color and depth snapshots introduce no GPU validation errors");
}

void NvidiaDlss() {
    Session session(256, 192, {}, true);
    if (!session.ok)
        return Check(false, "session for NVIDIA DLSS");
    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(60), 4.0 / 3.0, .1, 100);
    camera.SetPosition({0, 0, 0});
    camera.SetTarget({0, 0, -1});
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.shadows = false;
    settings.sun.intensity = 0;
    settings.temporalAntialiasing = true;
    Material3D material;
    material.albedoColor = {0, 0, 0, 1};
    material.emissive = {1, 0, 0};
    const auto capture = [&](GpuFrameCapture& frame) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 1, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawMesh(Mat4::Translate({0, 0, -3}), material);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    const auto validPixels = [](const GpuFrameCapture& frame) {
        if (frame.rgba.size() < 4)
            return false;
        const size_t center = (size_t(frame.height / 2) * frame.width + frame.width / 2) * 4;
        return frame.rgba[center] > 190 && frame.rgba[center + 2] < 50 && frame.rgba[0] < 20 &&
               frame.rgba[2] > 235;
    };
    const auto stats = [&] { return session.gpu.GetFrameStats(); };
    GpuFrameCapture frame;
    settings.dlss = true;
    if (!session.gpu.GetInfo().dlss) {
        Check(capture(frame) && validPixels(frame) && stats().dlssPasses == 0 &&
                  stats().temporalResolvePasses == 1,
              "unsupported NVIDIA DLSS request falls back to TAA");
        return;
    }

#if defined(_WIN32)
    const std::unique_ptr<SDL_SharedObject, decltype(&SDL_UnloadObject)> module(
        SDL_LoadObject((std::string(SDL_GetBasePath()) + "LuxForge.dll").c_str()),
        SDL_UnloadObject);
    if (!module)
        return Check(false, "load the DLSS motion probe");
    const auto binds = reinterpret_cast<uint32 (*)()>(
        SDL_LoadFunction(module.get(), "LuxForgeTestDlssMotionBindings"));
    const uint32 initialBindings = binds ? binds() : 0;
    if (!binds)
        return Check(false, "DLSS motion probe available");
#endif
    if (!capture(frame) || !validPixels(frame))
        return Check(false, "NVIDIA DLAA outputs color with transparent scene coverage");
    auto native = stats();
    Check(native.dlssPasses == 1 && native.dlssRenderWidth == frame.width &&
              native.dlssRenderHeight == frame.height && native.temporalHistoryPasses == 0,
          "native DLAA evaluates once at the display size with reset history");
    Check(capture(frame) && stats().dlssPasses == 1 && stats().temporalHistoryPasses == 1,
          "consecutive DLAA frames reuse history with per-frame pass accounting");

    settings.dlssQuality = true;
    if (!capture(frame) || !validPixels(frame))
        return Check(false, "DLSS Quality outputs color with transparent scene coverage");
#if defined(_WIN32)
    Check(binds() == initialBindings + 3,
          "each DLAA and DLSS motion pass binds its own depth, motion, and jitter constants");
#endif
    const auto quality = stats();
    Check(quality.dlssPasses == 1 && quality.dlssRenderWidth < frame.width &&
              quality.dlssRenderHeight < frame.height && quality.temporalHistoryPasses == 0,
          "DLSS Quality rasterizes below output resolution and resets its history");
    camera.SetUp({1, 0, 0});
    Check(capture(frame) && validPixels(frame) && stats().dlssPasses == 1 &&
              stats().temporalHistoryPasses == 0,
          "DLSS rejects history on a camera roll cut");
    Check(capture(frame) && stats().temporalHistoryPasses == 1,
          "DLSS recovers on the first stable frame after a roll cut");
    settings.postDebugView = PostDebugView::WorldNormal;
    Check(capture(frame) && stats().dlssPasses == 1 && stats().temporalHistoryPasses == 0,
          "DLSS does not mix scene color into material diagnostics");
    Check(capture(frame) && stats().temporalHistoryPasses == 1,
          "a stable diagnostic view can accumulate its own history");
    settings.postDebugView = PostDebugView::Off;
    Check(capture(frame) && validPixels(frame) && stats().temporalHistoryPasses == 0,
          "DLSS rejects diagnostic history when returning to scene color");
    camera.SetUp({0, 1, 0});
    for (auto preset : {DlssPreset::Performance, DlssPreset::UltraPerformance}) {
        settings.dlssPreset = preset;
        Check(capture(frame) && validPixels(frame) && stats().dlssPasses == 1 &&
                  stats().dlssRenderWidth < quality.dlssRenderWidth &&
                  stats().dlssRenderHeight < quality.dlssRenderHeight &&
                  stats().temporalHistoryPasses == 0,
              "DLSS speed presets retain output size and reset temporal history");
    }
    settings.dlssPreset = DlssPreset::Quality;
    Check(capture(frame) && validPixels(frame) &&
              stats().dlssRenderWidth == quality.dlssRenderWidth &&
              stats().temporalHistoryPasses == 0,
          "DLSS Quality restored after speed presets");
    const auto previousWidth = frame.width;
    Check(session.window.SetSize(320, 240) && capture(frame) && validPixels(frame) &&
              frame.width > previousWidth && stats().dlssPasses == 1 &&
              stats().dlssRenderWidth > quality.dlssRenderWidth &&
              stats().temporalHistoryPasses == 0,
          "resizing recreates the DLSS features and preserves display-sized capture");

    const std::array<Vertex3D, 4> shoreVertices{{{{-3, -.4, -2}, {0, 1, 0}, {0, 0}},
                                                 {{3, -.4, -2}, {0, 1, 0}, {1, 0}},
                                                 {{3, -.4, -12}, {0, 1, 0}, {1, 1}},
                                                 {{-3, -.4, -12}, {0, 1, 0}, {0, 1}}}};
    const std::array<uint32, 6> shoreIndices{0, 1, 2, 0, 2, 3};
    Mesh3D shore;
    if (!shore.Upload(&session.gpu, shoreVertices, shoreIndices))
        return Check(false, "shoreline fixture uploads");
    const auto water = WaterSurface::MakeMaterial();
    const auto captureCoast = [&] {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera,
                               SceneRenderView(settings, 1, {}, CoastalWaterFrame{0, 0, 1}));
            context.DrawMesh(shore, Mat4::Translate({0, -.15, 0}), material);
            context.DrawMesh(shore, Mat4::Identity(), water);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    Check(captureCoast() && captureCoast() && context.GetStats().meshCount == 2 &&
              stats().dlssPasses == 1 && stats().temporalHistoryPasses == 1,
          "coastal water keeps DLSS history active with a shoreline response mask");
    if (session.gpu.GetInfo().rayTracing) {
        settings.rayTracing.waterReflections = true;
        settings.waterReflection.temporalAntialiasing = true;
        Check(captureCoast() && captureCoast() && stats().dlssPasses == 1 &&
                  stats().waterTemporalResolvePasses == 1 &&
                  stats().waterTemporalHistoryPasses == 1,
              "DLSS reads the coastal response from the active water reflection history");
        settings.rayTracing.indirectDiffuse = true;
        settings.rayTracing.indirectStrength = .5f;
        settings.rayTracing.denoiser = true;
        Check(captureCoast() && stats().rayDiffuseResolvePasses == 1 &&
                  stats().rayDiffuseHistoryPasses == 0 && captureCoast() &&
                  stats().rayDiffuseHistoryPasses == 1 && stats().waterTemporalHistoryPasses == 1 &&
                  stats().dlssPasses == 1,
              "DLSS accumulates separate diffuse and water targets");
        settings.dlssQuality = false;
        Check(captureCoast() && stats().dlssRenderWidth == frame.width &&
                  stats().rayDiffuseHistoryPasses == 0 && !stats().waterTemporalHistoryPasses &&
                  captureCoast() && stats().rayDiffuseHistoryPasses == 1 &&
                  stats().waterTemporalHistoryPasses == 1,
              "changing internal size resets and restores both histories");
        settings.rayTracing.indirectDiffuse = false;
        settings.rayTracing.denoiser = false;
        settings.rayTracing.waterReflections = false;
        settings.waterReflection.temporalAntialiasing = false;
    }

    settings.dlss = settings.dlssQuality = false;
    Check(capture(frame) && validPixels(frame) && stats().dlssPasses == 0 &&
              stats().dlssRenderWidth == 0 && stats().dlssRenderHeight == 0 &&
              stats().temporalResolvePasses == 1 && stats().temporalHistoryPasses == 0,
          "switching back to TAA has fresh history and clears DLSS statistics");
    const std::array<Vertex3D, 4> vertices{{{{-1, -1, -3}, {0, 0, 1}, {0, 0}},
                                            {{1, -1, -3}, {0, 0, 1}, {1, 0}},
                                            {{1, 1, -3}, {0, 0, 1}, {1, 1}},
                                            {{-1, 1, -3}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D plane;
    GpuTexture texture;
    const std::vector<uint8> pixels(512 * 512 * 4, 255);
    if (!plane.Upload(&session.gpu, vertices, indices) ||
        !texture.Initialize(&session.gpu, 512, 512, pixels.data(), TextureFilter::Linear,
                            TextureColorSpace::Linear, {.mipmaps = true}))
        return Check(false, "DLSS mip fixture uploads");
    settings.postDebugView = PostDebugView::TextureMip;
    const auto mip = [&](bool upscale, float bias, GpuFrameCapture& image) {
        settings.dlss = true;
        settings.dlssQuality = upscale;
        settings.textureLodBias = bias;
        return CaptureFrame(session, image,
                            [&] {
                                if (!session.gpu.Clear(0, 0, 0, 1))
                                    return false;
                                context.BeginScene(camera, SceneRenderView(settings, 1));
                                context.DrawMesh(plane, Mat4::Identity(), Material3D{}, &texture);
                                context.EndScene();
                                return context.GetLastAssetError().empty();
                            }) &&
               stats().dlssPasses == 1 && (stats().dlssRenderWidth < image.width) == upscale;
    };
    GpuFrameCapture full, upscaled, coarse;
    if (!mip(false, 0, full) || !mip(true, 0, upscaled) || !mip(false, 1, coarse))
        return Check(false, "mip diagnostics run on DLAA and DLSS Quality");
    const auto mipDelta = [&](const GpuFrameCapture& image) {
        const auto a = At(full, .5f, .5f), b = At(image, .5f, .5f);
        return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
    };
    std::printf("  mip band delta Quality=%d bias+1=%d\n", mipDelta(upscaled), mipDelta(coarse));
    Check(mipDelta(upscaled) <= 5 && mipDelta(coarse) > 20,
          "DLSS Quality preserves display-space material mip selection and explicit bias");
    Check(session.gpu.GetCounters().validationErrors == 0, "DLSS resource states are valid");
}

void RayEmissive() {
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(128, 128, config, true);
    if (!session.ok)
        return Check(false, "session for reflected emission");

    constexpr std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    constexpr Vec3 direction{.555570233, 0, .831469612};
    constexpr std::array<Vertex3D, 4> receiverVertices{{
        {{-.5, -.5, 0}, direction, {0, 0}},
        {{.5, -.5, 0}, direction, {1, 0}},
        {{.5, .5, 0}, direction, {1, 1}},
        {{-.5, .5, 0}, direction, {0, 1}},
    }};
    constexpr std::array<Vertex3D, 4> emitterVertices{{
        {{0, -.55, -.55}, {-1, 0, 0}, {0, 0}},
        {{0, -.55, .55}, {-1, 0, 0}, {1, 0}},
        {{0, .55, .55}, {-1, 0, 0}, {1, 1}},
        {{0, .55, -.55}, {-1, 0, 0}, {0, 1}},
    }};
    Mesh3D receiver, emitter;
    if (!receiver.Upload(&session.gpu, receiverVertices, indices) ||
        !emitter.Upload(&session.gpu, emitterVertices, indices))
        return Check(false, "reflected emission geometry uploads");

    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(35), 1, .1, 50);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = settings.shadows = settings.toneMapping = false;
    settings.sun.intensity = 0;
    settings.environmentColor = {};
    settings.rayTracing.maxBounces = 1;

    Material3D mirror, water, black;
    mirror.alphaMode = water.alphaMode = black.alphaMode = MaterialAlphaMode::Opaque;
    mirror.albedoColor = {1, 1, 1, 1};
    mirror.metallic = 1;
    mirror.roughness = .045f;
    water.albedoColor = black.albedoColor = {0, 0, 0, 1};
    water.roughness = .06f;
    water.water = WaterMaterial3D{{}, 2};

    constexpr Vec3 brightRed{4, 0, 0};
    const auto capture = [&](GpuFrameCapture& frame, const Material3D& surface, Vec3 emission = {},
                             GpuTexture* emissionMap = nullptr, bool blocked = false,
                             std::optional<CoastalWaterFrame> coastal = std::nullopt) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1, {}, coastal));
            context.DrawMesh(receiver, Mat4::Scale({2, 2, 2}), surface);
            auto light = black;
            light.emissive = emission;
            MaterialTextures3D textures;
            textures.emissive = emissionMap;
            context.DrawMeshWithTextures(emitter, Mat4::Translate({2.4, 0, .994}), light, textures);
            if (blocked)
                context.DrawMesh(emitter, Mat4::Translate({1.45, 0, .600}), black);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };

    GpuFrameCapture raster, reflected, nonEmitter, blocked, mirrorResult, shortRay, mapped,
        equivalent;
    if (!capture(raster, water, brightRed))
        return Check(false, "raster reflection without ray queries captures");
    settings.rayTracing.waterReflections = true;
    if (!capture(reflected, water, brightRed))
        return Check(false, "water reflection of off-screen emitter captures");
    const auto rasterPixel = At(raster, .5f, .5f);
    const auto reflectedPixel = At(reflected, .5f, .5f);
    const auto stats = session.gpu.GetFrameStats();
    const auto waterTemporalStatsMatch = [&](uint32 resolves, uint32 history) {
        const auto frameStats = session.gpu.GetFrameStats();
        return frameStats.waterTemporalResolvePasses == resolves &&
               frameStats.waterTemporalHistoryPasses == history &&
               frameStats.temporalResolvePasses == 0;
    };
    if (!session.gpu.GetInfo().rayTracing) {
        Check(rasterPixel == reflectedPixel && stats.rayTracedPasses == 0,
              "emissive reflection retains raster fallback without ray queries");
        settings.waterReflection.temporalAntialiasing = true;
        GpuFrameCapture temporalFallback;
        Check(capture(temporalFallback, water, brightRed) && waterTemporalStatsMatch(0, 0) &&
                  temporalFallback.rgba == raster.rgba,
              "the water history option keeps the raster fallback without ray queries");
        return;
    }
    Check(stats.rayTracedPasses == 1 && reflectedPixel[0] > rasterPixel[0] + 45 &&
              reflectedPixel[0] > reflectedPixel[1] + 45,
          "water reflection displays off-screen emission with all lighting off");

    GpuFrameCapture inherited, independent;
    settings.rayTracing.waterReflections = false;
    settings.rayTracing.reflections = true;
    if (!capture(inherited, water, brightRed))
        return Check(false, "inherited water ray reflection captures");
    settings.rayTracing.inheritWaterReflections = false;
    if (!capture(independent, water, brightRed))
        return Check(false, "independent opaque ray reflection captures");
    Check(At(inherited, .5f, .5f) == reflectedPixel && At(independent, .5f, .5f) == rasterPixel,
          "water inherits opaque ray reflections by default and can be disabled independently");
    settings.rayTracing.reflections = false;
    settings.rayTracing.waterReflections = true;
    settings.rayTracing.inheritWaterReflections = true;

    if (!capture(nonEmitter, water) || !capture(blocked, water, brightRed, nullptr, true))
        return Check(false, "ray reflection captures without and behind an emitter");
    const auto dark = At(nonEmitter, .5f, .5f);
    const auto occluded = At(blocked, .5f, .5f);
    Check(dark == rasterPixel && occluded == rasterPixel,
          "a non-emitter or nearer opaque surface contributes no reflected emission");
    settings.rayTracing.maxDistance = 1.4f;
    if (!capture(shortRay, water, brightRed))
        return Check(false, "short emissive reflection ray captures");
    Check(At(shortRay, .5f, .5f) == rasterPixel,
          "emitter outside ray distance contributes no reflected emission");
    settings.rayTracing.maxDistance = 100;

    GpuTexture map;
    constexpr std::array<uint8, 16> texels{128, 128, 128, 255, 128, 128, 128, 255,
                                           128, 128, 128, 255, 128, 128, 128, 255};
    if (!map.Initialize(&session.gpu, 2, 2, texels.data(), TextureFilter::Linear,
                        TextureColorSpace::Srgb) ||
        !capture(mapped, water, brightRed, &map) ||
        !capture(equivalent, water, {4 * .2158605, 0, 0}))
        return Check(false, "sRGB emissive texture ray fixture captures");
    const auto mappedPixel = At(mapped, .5f, .5f);
    const auto equivalentPixel = At(equivalent, .5f, .5f);
    Check(mappedPixel[0] > rasterPixel[0] + 15 && mappedPixel[0] + 20 < reflectedPixel[0] &&
              std::abs(mappedPixel[0] - equivalentPixel[0]) <= 2,
          "reflected emissive texture contributes its linear representative color");

    settings.rayTracing.waterReflections = false;
    settings.rayTracing.reflections = true;
    if (!capture(mirrorResult, mirror, brightRed))
        return Check(false, "opaque ray reflection of off-screen emitter captures");
    const auto mirrorPixel = At(mirrorResult, .5f, .5f);
    Check(mirrorPixel[0] > mirrorPixel[1] + 45,
          "off-screen emission is also present in opaque ray reflections");

    if (session.gpu.GetInfo().deviceType == "The Forge / Direct3D 12") {
        auto rough = mirror;
        rough.metallic = 0;
        rough.roughness = .70f;
        settings.dynamicAtmosphere = settings.dynamicSkyLighting = true;
        settings.environmentIntensity = .04f;
        GpuFrameCapture unfiltered, budget, shiny;
        if (!capture(unfiltered, rough, {80, 0, 0}))
            return Check(false, "rough dielectric reference");
        settings.rayTracing.denoiser = true;
        if (!capture(budget, rough, {80, 0, 0}) || !capture(shiny, mirror, brightRed))
            return Check(false, "balanced reflection captures");
        const auto a = At(unfiltered, .5f, .5f), b = At(budget, .5f, .5f);
        std::printf("  rough reflection %d -> %d, mirror %d\n", a[0], b[0], At(shiny, .5f, .5f)[0]);
        Check(a[0] > b[0] + 30 && At(shiny, .5f, .5f)[0] > 220,
              "balanced reflections use sky for rough dielectric and preserve sharp metal");
        settings.dynamicAtmosphere = settings.dynamicSkyLighting = false;
        settings.rayTracing.denoiser = false;
        settings.environmentIntensity = 1;
    }
    const auto reflectedPoint = [&](GpuFrameCapture& frame, bool cast, bool block) {
        const std::array points{PointLight{{1.2, 1.6, .994}, {1, 0, 0}, 12.f, 3.f, cast}};
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1, points));
            context.DrawMesh(receiver, Mat4::Scale({2, 2, 2}), mirror);
            auto wall = black;
            wall.albedoColor = {1, 1, 1, 1};
            context.DrawMesh(emitter, Mat4::Translate({2.4, 0, .994}), wall);
            if (block)
                context.DrawMesh(emitter, Mat4::Translate({1.8, .8, .994}), black);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    GpuFrameCapture litHit, shadowHit, openHit, retryHit;
    if (!reflectedPoint(litHit, false, true) || !reflectedPoint(shadowHit, true, true) ||
        !reflectedPoint(openHit, true, false) || !reflectedPoint(retryHit, false, true))
        return Check(false, "point light at a reflected hit captures");
    const auto hitRed = [](const GpuFrameCapture& frame) { return int(At(frame, .5f, .5f)[0]); };
    std::printf("  reflected point light %d blocked %d open %d retry %d\n", hitRed(litHit),
                hitRed(shadowHit), hitRed(openHit), hitRed(retryHit));
    Check(hitRed(litHit) > hitRed(shadowHit) + 40 &&
              std::abs(hitRed(litHit) - hitRed(openHit)) <= 3 && hitRed(retryHit) == hitRed(litHit),
          "reflected hits honor point shadows, removal and disabling");

    GpuTexture splitMap;
    constexpr uint32 splitSize = 8;
    std::array<uint8, splitSize * splitSize * 4> splitTexels{};
    for (uint32 y = 0; y < splitSize; ++y) {
        for (uint32 x = 0; x < splitSize; ++x) {
            const auto texel = (y * splitSize + x) * 4;
            splitTexels[texel + (y < splitSize / 2 ? 0 : 1)] = 255;
            splitTexels[texel + 3] = 255;
        }
    }
    GpuFrameCapture splitMirror, splitWater;
    constexpr Vec3 whiteEmission{4, 4, 4};
    if (!splitMap.Initialize(&session.gpu, splitSize, splitSize, splitTexels.data(),
                             TextureFilter::Nearest, TextureColorSpace::Srgb) ||
        !capture(splitMirror, mirror, whiteEmission, &splitMap))
        return Check(false, "opaque reflection captures a split off-screen emission map");
    settings.rayTracing.reflections = false;
    settings.rayTracing.waterReflections = true;
    if (!capture(splitWater, water, whiteEmission, &splitMap))
        return Check(false, "water reflection captures a split off-screen emission map");
    const char* disableRayTextures = SDL_getenv("LUX_FORGE_DIAG_DISABLE_RAY_MATERIAL_TEXTURES");
    const bool representativeOnly =
        session.gpu.GetInfo().deviceType != "The Forge / Direct3D 12" ||
        (disableRayTextures && std::string_view(disableRayTextures) == "1");
    const auto checkSplit = [&](const GpuFrameCapture& frame, const char* label) {
        const auto upper = At(frame, .50f, .40f), lower = At(frame, .50f, .60f);
        const int upperContrast = int(upper[0]) - int(upper[1]);
        const int lowerContrast = int(lower[0]) - int(lower[1]);
        std::printf("  reflection texture %s upper=(%u,%u) lower=(%u,%u)\n", label,
                    unsigned(upper[0]), unsigned(upper[1]), unsigned(lower[0]), unsigned(lower[1]));
        Check(representativeOnly ? std::abs(upperContrast) <= 3 && std::abs(lowerContrast) <= 3 &&
                                       upper[0] > 20 && lower[0] > 20
                                 : std::min(upperContrast, lowerContrast) < -20 &&
                                       std::max(upperContrast, lowerContrast) > 20,
              label);
    };
    checkSplit(splitMirror, "opaque ray hits preserve both halves of an off-screen emission map");
    checkSplit(splitWater, "water ray hits preserve both halves of an off-screen emission map");
    if (!representativeOnly) {
        constexpr uint32 size = 64;
        std::array<uint8, size * size * 4> stripes{};
        for (uint32 i = 0; i < size * size; ++i) {
            stripes[4 * i + ((i / size / 8) & 1)] = 255;
            stripes[4 * i + 3] = 255;
        }
        GpuTexture mipMap;
        if (!mipMap.Initialize(&session.gpu, size, size, stripes.data(), TextureFilter::Linear,
                               TextureColorSpace::Linear, {.mipmaps = true}))
            return Check(false, "reflected mip fixture uploads");
        settings.rayTracing.reflections = true;
        const auto contrast = [&](float bias) {
            settings.textureLodBias = bias;
            GpuFrameCapture frame;
            if (!capture(frame, mirror, {1, 1, 1}, &mipMap))
                return -1;
            int peak = 0;
            for (int y = 52; y < 76; ++y) {
                const auto pixel = At(frame, .5f, (y + .5f) / 128);
                peak = std::max(peak, std::abs(int(pixel[0]) - int(pixel[1])));
            }
            return peak;
        };
        const int fine = contrast(-2);
        const int coarse = contrast(4);
        const int restored = contrast(-2);
        settings.textureLodBias = 0;
        std::printf("  reflected mip contrast %d -> %d -> %d\n", fine, coarse, restored);
        Check(fine > 80 && coarse >= 0 && coarse <= 3 && restored == fine,
              "DXR off-screen texture detail follows material mip bias and recovers");
    }
    std::printf("  emission center raster=%d reflected=%d non-emitter=%d occluded=%d textured=%d "
                "opaque=%d\n",
                rasterPixel[0], reflectedPixel[0], dark[0], occluded[0], mappedPixel[0],
                mirrorPixel[0]);

    settings.rayTracing.reflections = false;
    settings.rayTracing.waterReflections = true;
    settings.waterReflection.temporalAntialiasing = true;
    auto temporalWater = water;
    temporalWater.specularAntialiasing = true;
    GpuFrameCapture temporalFrame;
    const auto expectWaterTemporal = [&](uint32 resolves, uint32 history, const char* what) {
        Check(capture(temporalFrame, temporalWater, brightRed) &&
                  waterTemporalStatsMatch(resolves, history),
              what);
    };
    expectWaterTemporal(1, 0, "water reflection resolve starts without scene TAA");
    expectWaterTemporal(1, 1, "consecutive water reflections reuse their own history");
    settings.waterReflection.temporalAntialiasing = false;
    expectWaterTemporal(0, 0, "disabling the water filter skips its resolve");
    settings.waterReflection.temporalAntialiasing = true;
    expectWaterTemporal(1, 0, "re-enabling the water filter starts with fresh history");
    expectWaterTemporal(1, 1, "water reflection history resumes after re-enabling");
    settings.rayTracing.waterReflections = false;
    expectWaterTemporal(0, 0, "water history stays disabled without water ray reflections");
    settings.rayTracing.waterReflections = true;
    expectWaterTemporal(1, 0, "restoring water ray reflections discards the old history");
    expectWaterTemporal(1, 1, "water history is available again before resizing");
    const auto widthBeforeResize = temporalFrame.width;
    const auto heightBeforeResize = temporalFrame.height;
    if (!session.window.SetSize(144, 144))
        return Check(false, "resize the water history fixture");
    expectWaterTemporal(1, 0, "resizing discards the water reflection history");
    Check(temporalFrame.width > widthBeforeResize && temporalFrame.height > heightBeforeResize,
          "the water resolve renders at the resized dimensions");
    const CoastalWaterFrame coast{0, 0, 1};
    constexpr Vec3 dimRed{.35, 0, 0}, mediumRed{.9, 0, 0};
    GpuFrameCapture coastalDim, coastalFresh, coastalPrevious, coastalHistory;
    settings.waterReflection.temporalAntialiasing = false;
    if (!capture(coastalDim, temporalWater, dimRed, nullptr, false, coast) ||
        !capture(coastalFresh, temporalWater, mediumRed, nullptr, false, coast))
        return Check(false, "coastal reflections capture unfiltered reference emission");
    settings.waterReflection.temporalAntialiasing = true;
    Check(capture(coastalPrevious, temporalWater, dimRed, nullptr, false, coast) &&
              waterTemporalStatsMatch(1, 0),
          "coastal reflection history starts after enabling the water filter");
    if (!capture(coastalHistory, temporalWater, mediumRed, nullptr, false, coast))
        return Check(false, "consecutive coastal water reflections capture");
    const int dim = At(coastalDim, .5f, .5f)[0];
    const int fresh = At(coastalFresh, .5f, .5f)[0];
    const int filtered = At(coastalHistory, .5f, .5f)[0];
    std::printf("  coastal reflection red dim=%d fresh=%d accumulated=%d\n", dim, fresh, filtered);
    Check(
        waterTemporalStatsMatch(1, 1) && fresh > dim + 10 && filtered > dim && filtered < fresh - 1,
        "coastal reflection resolves off-screen emission using its own history without scene TAA");
    Check(session.gpu.GetCounters().validationErrors == 0,
          "the water history resource transitions produce no validation errors");
}

void FroxelFog() {
    Session session(128, 128, {}, true);
    if (!session.ok)
        return Check(false, "session for froxel fog");
    const std::array<Vertex3D, 4> quad{{{{-.5, -.5, 0}, {0, 0, 1}, {0, 0}},
                                        {{.5, -.5, 0}, {0, 0, 1}, {1, 0}},
                                        {{.5, .5, 0}, {0, 0, 1}, {1, 1}},
                                        {{-.5, .5, 0}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D plane;
    if (!plane.Upload(&session.gpu, quad, indices))
        return Check(false, "froxel fixture plane uploads");

    Renderer3D::Context context(&session.gpu);
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.shadows = false;
    settings.toneMapping = false;
    settings.environmentColor = {.5, .5, .5};
    settings.sun.intensity = 0;
    settings.fog.color = {};
    settings.fog.heightFalloff = 0;
    settings.fog.maxDistance = 24;
    PerspectiveCamera camera(ToRadians(60), 1, .1, 100);
    camera.SetTarget({0, 0, -1});
    camera.SetPosition({0, 0, 0});
    Material3D wall;
    wall.albedoColor = {.8f, .8f, .8f, 1};
    wall.alphaMode = MaterialAlphaMode::Opaque;
    const auto render = [&](const Render3DSettings& options, double depth, bool water, bool blocker,
                            std::array<int, 4>& center, std::span<const PointLight> sources = {}) {
        GpuFrameCapture frame;
        if (!CaptureFrame(session, frame, [&] {
                if (!session.gpu.Clear(0, 0, 0, 1))
                    return false;
                context.BeginScene(camera, SceneRenderView(options, 1, sources));
                context.DrawMesh(plane, Mat4::Translate({0, 0, -depth}) * Mat4::Scale({24, 24, 1}),
                                 wall);
                if (water) {
                    auto surface = WaterSurface::MakeMaterial();
                    surface.water->absorption = {};
                    context.DrawMesh(plane, Mat4::Translate({0, 0, -3}) * Mat4::Scale({5, 5, 1}),
                                     surface);
                }
                if (blocker)
                    context.DrawCube({0, 2, -7}, {10, .2, 13}, wall);
                context.EndScene();
                return context.GetLastAssetError().empty();
            })) {
            std::printf("  froxel frame failed: %s / %s\n", context.GetLastAssetError().c_str(),
                        session.gpu.GetLastError().c_str());
            return false;
        }
        center = At(frame, .5f, .5f);
        return true;
    };

    constexpr float density = .15f;
    auto fog = settings;
    fog.fog.density = density;
    std::array<int, 4> baseline, near, far, waterBaseline, waterFog;
    if (!render(settings, 12, false, false, baseline))
        return Check(false, "fog-disabled reference frame captures");
    Check(session.gpu.GetFrameStats().volumetricFogPasses == 0, "zero density leaves fog disabled");
    if (!render(fog, 3, false, false, near) || !render(fog, 12, false, false, far) ||
        !render(settings, 12, true, false, waterBaseline) ||
        !render(fog, 12, true, false, waterFog))
        return Check(false, "froxel frames capture at different scene and water depths");
    const auto attenuated = [density](int sample, double depth) {
        const double srgb = sample / 255.;
        const double linear = srgb <= .04045 ? srgb / 12.92 : std::pow((srgb + .055) / 1.055, 2.4);
        const double absorbed = linear * std::exp(-density * depth);
        return static_cast<int>(
            std::lround(255 * (absorbed <= .0031308 ? absorbed * 12.92
                                                    : 1.055 * std::pow(absorbed, 1 / 2.4) - .055)));
    };
    std::printf("  froxel base=%d near=%d far=%d water=%d->%d\n", baseline[0], near[0], far[0],
                waterBaseline[0], waterFog[0]);
    Check(baseline[0] > 100 && far[0] + 30 < near[0] &&
              std::abs(near[0] - attenuated(baseline[0], 3)) <= 3 &&
              std::abs(far[0] - attenuated(baseline[0], 12)) <= 3,
          "the froxel transmittance follows Beer-Lambert over metric scene depth");
    Check(waterBaseline[0] > 45 && std::abs(waterFog[0] - attenuated(waterBaseline[0], 3)) <= 3,
          "fog integrates to the composited water depth");
    const auto counters = session.gpu.GetFrameStats();
    Check(counters.volumetricFogPasses == 1 && counters.computeDispatches == 1,
          "the scene dispatches one froxel integration pass");

    auto thinner = fog;
    thinner.fog.density = .12f;
    thinner.fog.historyWeight = 0;
    std::array<int, 4> fresh{}, blended{}, cut{}, recovered{};
    if (!render(thinner, 12, false, false, fresh))
        return Check(false, "unfiltered fog reference captures");
    thinner.fog.historyWeight = .9f;
    auto dense = fog;
    dense.fog.historyWeight = 0;
    if (!render(dense, 12, false, false, far) || !render(thinner, 12, false, false, blended) ||
        !render(dense, 12, false, false, far))
        return Check(false, "fog history is seeded with the denser medium");
    camera.SetUp({1, 0, 0});
    if (!render(thinner, 12, false, false, cut) || !render(dense, 12, false, false, far) ||
        !render(thinner, 12, false, false, recovered))
        return Check(false, "fog roll cut and recovery capture");
    std::printf("  fog reference=%d accumulated=%d cut=%d recovered=%d\n", fresh[0], blended[0],
                cut[0], recovered[0]);
    Check(blended[0] + 2 < fresh[0] && std::abs(cut[0] - fresh[0]) <= 1 &&
              std::abs(recovered[0] - blended[0]) <= 1,
          "fog ignores stale density on a roll cut and resumes filtering afterward");
    camera.SetUp({0, 1, 0});

    auto local = settings;
    local.fog.volumes.push_back({{0, 0, -6}, 3.f, .8f});
    local.fog.historyWeight = .76f;
    local.fog.densityVariation = .15f;
    std::array<int, 4> inside, outside, redFog;
    if (!render(local, 12, false, false, inside))
        return Check(false, "local fog volume captures");
    local.fog.volumes.front().center[0] = 9;
    if (!render(local, 12, false, false, outside))
        return Check(false, "moved local volume captures");
    Check(inside[0] + 30 < outside[0] && outside[0] >= baseline[0] - 3,
          "a local medium attenuates inside its volume and rejects obsolete history");
    local.fog.volumes.front().center[0] = 0;
    local.environmentColor = {};
    local.fog.color = {1, 1, 1};
    const std::array<PointLight, 1> localSources{{{{0, 0, -6}, {1, 0, 0}, 10.f, 3.f}}};
    if (!render(local, 12, false, false, redFog, localSources))
        return Check(false, "local light scattering captures");
    Check(redFog[0] > redFog[1] + 30,
          "point lights scatter in the local medium before the unlit wall");

    auto sun = fog;
    sun.fog.color = {1, 1, 1};
    sun.fog.anisotropy = 0;
    sun.sun.direction = {0, -1, 0};
    sun.sun.intensity = 7;
    sun.environmentColor = {};
    std::array<int, 4> unshadowed, shadowed;
    if (!render(sun, 12, false, true, unshadowed))
        return Check(false, "unshadowed froxel scattering captures");
    sun.fog.rayTracedShadows = true;
    if (!render(sun, 12, false, true, shadowed))
        return Check(false, "ray-traced froxel scattering captures");
    if (session.gpu.GetInfo().rayTracingCompute) {
        std::printf("  froxel sunlight unoccluded=%d occluded=%d\n", unshadowed[0], shadowed[0]);
        Check(session.gpu.GetFrameStats().rayVolumetricFogPasses == 1 &&
                  shadowed[0] + 20 < unshadowed[0],
              "hardware visibility occludes the sun inside the fog volume");
    } else {
        Check(session.gpu.GetFrameStats().rayVolumetricFogPasses == 0 && shadowed == unshadowed,
              "fog retains its raster fallback without hardware ray queries");
    }
    Check(session.gpu.GetCounters().validationErrors == 0, "froxel barriers validate");
}

void OceanFft() {
    Session session(144, 144, {}, true);
    if (!session.ok)
        return Check(false, "session for GPU ocean");

    OceanSpectrumSettings spectrumSettings;
    constexpr uint32 n = 16, stride = n + 1;
    spectrumSettings.resolution = n;
    spectrumSettings.patchLength = 20;
    spectrumSettings.spectrumAmplitude = .025;
    spectrumSettings.choppiness = 1.6;
    spectrumSettings.foamThreshold = .97;
    spectrumSettings.swells[0] = {2, -1, .18, .65};
    OceanSpectrum spectrum;
    Mesh3D gpuMesh, cpuMesh;
    if (!spectrum.Initialize(spectrumSettings) || !gpuMesh.UploadOcean(&session.gpu, spectrum))
        return Check(false, "GPU ocean spectrum upload");
    Check(!gpuMesh.UpdateOcean(0), "GPU ocean requires an open frame");
    Mesh3D coarse;
    Check(coarse.ShareOceanGrid(&session.gpu, gpuMesh, 4) && coarse.IsValid() &&
              coarse.GetIndexCount() < gpuMesh.GetIndexCount() &&
              coarse.GetIndexCount() >= 4 * n * 3,
          "a decimated ocean shares all edge vertices");
    const auto countBeforeFailure = coarse.GetIndexCount();
    Check(!coarse.ShareOceanGrid(&session.gpu, gpuMesh, 3) &&
              !coarse.ShareOceanGrid(nullptr, gpuMesh, 2) &&
              !coarse.ShareOceanGrid(&session.gpu, cpuMesh, 2) &&
              !coarse.ShareOceanGrid(&session.gpu, gpuMesh, 32) && coarse.IsValid() &&
              coarse.GetIndexCount() == countBeforeFailure &&
              coarse.ShareOceanGrid(&session.gpu, gpuMesh, 2) &&
              coarse.GetIndexCount() > countBeforeFailure,
          "invalid ocean detail requests preserve the last good grid and allow retry");

    std::vector<uint32> indices;
    for (uint32 z = 0; z < n; ++z)
        for (uint32 x = 0; x < n; ++x) {
            const uint32 a = z * stride + x, b = a + stride;
            indices.insert(indices.end(), {a, b, a + 1, a + 1, b, b + 1});
        }
    std::array<Vertex3D, stride * stride> vertices;
    const auto sampleCpu = [&](float time) {
        if (!spectrum.Update(time))
            return false;
        const auto grid = spectrum.Grid();
        for (uint32 z = 0; z <= n; ++z)
            for (uint32 x = 0; x <= n; ++x) {
                const auto& sample = grid[(z % n) * n + (x % n)];
                const double u = static_cast<double>(x) / n;
                const double v = static_cast<double>(z) / n;
                const Vec3 base{(u - .5) * spectrumSettings.patchLength, 0,
                                (v - .5) * spectrumSettings.patchLength};
                vertices[z * stride + x] = {base + sample.displacement,
                                            sample.normal,
                                            {u, v},
                                            {1, 1, 1, static_cast<float>(1 - sample.foam)}};
            }
        return cpuMesh.Upload(&session.gpu, vertices, indices);
    };

    Renderer3D::Context context(&session.gpu);
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.shadows = false;
    settings.environmentColor = {.35, .35, .35};
    settings.sun.direction = {-.5, -1, -.25};
    PerspectiveCamera camera(ToRadians(55), 1, .1, 80);
    camera.SetPosition({8, 10, 13});
    camera.SetTarget({0, 0, 0});
    const auto material = WaterSurface::MakeMaterial();
    const auto capture = [&](GpuFrameCapture& frame, Mesh3D& mesh, float time, bool compute,
                             std::optional<CoastalWaterFrame> coastalWater = std::nullopt) {
        return CaptureFrame(session, frame, [&] {
            if ((compute && !mesh.UpdateOcean(time)) || !session.gpu.Clear(.04f, .05f, .07f, 1))
                return false;
            if (coastalWater)
                context.BeginScene(camera, SceneRenderView(settings, 1, {}, coastalWater));
            else
                context.BeginScene(camera, SceneRenderView(settings, 1));
            Material3D bottom;
            bottom.albedoColor = {.1f, .18f, .28f, 1};
            context.DrawCube({0, -3, 0}, {30, 1, 30}, bottom);
            context.DrawMesh(mesh, Mat4::Identity(), material);
            context.EndScene();
            return context.GetStats().meshCount == 2;
        });
    };

    const auto differentPixels = [](const GpuFrameCapture& a, const GpuFrameCapture& b) {
        size_t different = 0;
        for (size_t pixel = 0; pixel < a.rgba.size(); pixel += 4)
            if (std::abs(a.rgba[pixel] - b.rgba[pixel]) > 3 ||
                std::abs(a.rgba[pixel + 1] - b.rgba[pixel + 1]) > 3 ||
                std::abs(a.rgba[pixel + 2] - b.rgba[pixel + 2]) > 3)
                ++different;
        return different;
    };
    GpuFrameCapture previousGpu;
    for (float time : {.375f, 1.75f}) {
        GpuFrameCapture cpu, gpu;
        if (!sampleCpu(time) || !capture(cpu, cpuMesh, time, false) ||
            !capture(gpu, gpuMesh, time, true) || cpu.rgba.size() != gpu.rgba.size() ||
            cpu.rgba.empty() ||
            (!previousGpu.rgba.empty() && previousGpu.rgba.size() != gpu.rgba.size())) {
            std::printf("  %s / %s\n", session.gpu.GetLastError().c_str(),
                        context.GetLastAssetError().c_str());
            return Check(false, "CPU and GPU ocean frames render and capture");
        }
        Check(session.gpu.GetFrameStats().computeDispatches == 3,
              "GPU dispatches both FFT axes and vertex assembly");
        const auto pixels = gpu.rgba.size() / 4;
        const auto differences = differentPixels(cpu, gpu);
        std::printf("  FFT %.3f: %zu of %zu pixels differ by more than 3 levels\n", time,
                    differences, pixels);
        Check(differences * 100 < pixels, "GPU displacement, normals and foam match CPU render");
        if (!previousGpu.rgba.empty())
            Check(differentPixels(previousGpu, gpu) * 20 > pixels,
                  "GPU ocean changes between simulation times");
        previousGpu = std::move(gpu);
    }
    GpuFrameCapture plainWater, beforeBreaker, withBreaker, plainAfter;
    if (!capture(plainWater, gpuMesh, 2, true) ||
        !capture(beforeBreaker, gpuMesh, 2, true, CoastalWaterFrame{2, 0}))
        return Check(false, "water with and without coastal shading captures");
    if (!capture(withBreaker, gpuMesh, 2, true, CoastalWaterFrame{2, 1.28f}) ||
        beforeBreaker.rgba.size() != withBreaker.rgba.size())
        return Check(false, "water with the coastal breaker captures");
    Check(differentPixels(beforeBreaker, withBreaker) * 40 > withBreaker.rgba.size() / 4,
          "coastal breaker changes the GPU water at a fixed FFT time");
    GpuFrameCapture arcFrame, shiftedArc, coarsened;
    const CoastalWaterFrame arc{1.6f, 1.2f, 1.f, CoastalArc{{0, 0}, 730, 92, 5.33f}};
    auto displacedArc = arc;
    displacedArc.arc->center.x = -80;
    if (!capture(arcFrame, gpuMesh, 2, true, arc) ||
        !capture(shiftedArc, gpuMesh, 2, true, displacedArc) ||
        !capture(coarsened, coarse, 2, false, arc))
        return Check(false, "arc and decimated water captures");
    Check(differentPixels(arcFrame, shiftedArc) * 40 > arcFrame.rgba.size() / 4 &&
              differentPixels(arcFrame, coarsened) > 0,
          "translated shoreline changes breakers and shared indices change detail");
    Check(session.gpu.GetFrameStats().computeDispatches == 0,
          "coarser ocean reuses FFT results without another dispatch");
    if (!capture(plainAfter, gpuMesh, 2, true) || plainWater.rgba.size() != plainAfter.rgba.size())
        return Check(false, "water after the coastal breaker captures");
    Check(differentPixels(plainWater, plainAfter) == 0,
          "the next scene uses plain water when no coastal frame is supplied");
    if (!Begin(session.window, session.gpu))
        return Check(false, "begin frame for coastal input validation and abort");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const auto invalid :
         {CoastalWaterFrame{-1, 0}, CoastalWaterFrame{257, 0}, CoastalWaterFrame{2, -1},
          CoastalWaterFrame{2, 5}, CoastalWaterFrame{nan, 0}, CoastalWaterFrame{2, nan},
          CoastalWaterFrame{2, 1, 0, CoastalArc{}}, CoastalWaterFrame{2, 1, 1, CoastalArc{{}, 0}},
          CoastalWaterFrame{2, 1, 1, CoastalArc{{}, 12, nan}},
          CoastalWaterFrame{301, 1, 1, CoastalArc{{}, 70, 4, 4}},
          CoastalWaterFrame{2, 0, 1, std::nullopt, std::numeric_limits<double>::max()},
          CoastalWaterFrame{2, 0, 1, std::nullopt, nan},
          CoastalWaterFrame{2, 0, 1, std::nullopt, 0.0, {.extinction = {-1, 1, 1}}},
          CoastalWaterFrame{2, 0, 1, std::nullopt, 0.0, {.scatterColor = {1, nan, 1}}},
          CoastalWaterFrame{2, 0, 1, std::nullopt, 0.0, {.cameraWaveHeight = nan}},
          CoastalWaterFrame{2, 0, 1, std::nullopt, 0.0, {.cameraSlope = {nan, 1}}},
          CoastalWaterFrame{2, 1, 1, std::nullopt, 0.0}}) {
        bool rejected = false;
        try {
            context.BeginScene(camera, SceneRenderView(settings, 1, {}, invalid));
            context.AbortScene();
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        Check(rejected, "invalid coastal time or height is rejected");
    }
    context.BeginScene(camera, SceneRenderView(settings, 1, {}, CoastalWaterFrame{256, 4}));
    context.AbortScene();
    context.BeginScene(
        camera, SceneRenderView(settings, 1, {}, CoastalWaterFrame{0, 0, 1, std::nullopt, 0.0}));
    context.AbortScene();
    if (!session.gpu.EndFrame())
        return Check(false, "finish frame after aborting the coastal scene");
    GpuFrameCapture afterAbort;
    if (!capture(afterAbort, gpuMesh, 2, true) || plainWater.rgba.size() != afterAbort.rgba.size())
        return Check(false, "water after aborting the coastal scene captures");
    Check(differentPixels(plainWater, afterAbort) == 0,
          "aborting a coastal scene preserves plain water on the next draw");
    settings.motionBlurShutter = 1;
    GpuFrameCapture movingWaves, stillWaves;
    if (!capture(movingWaves, gpuMesh, 2, true) || !capture(movingWaves, gpuMesh, 7, true) ||
        !capture(stillWaves, gpuMesh, 7, true))
        return Check(false, "moving and still GPU wave frames capture");
    const size_t waveMotion = differentPixels(movingWaves, stillWaves);
    std::printf("  FFT velocity changes %zu pixels at identical final wave time\n", waveMotion);
    Check(waveMotion > 20 && session.gpu.GetFrameStats().waterMotionDraws == 1,
          "FFT motion blur consumes previous GPU wave positions and a paused simulation stops "
          "blurring");
    Check(session.gpu.GetCounters().validationErrors == 0, "GPU ocean barriers validate");
}

} // namespace ForgeTests
