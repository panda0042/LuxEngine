#include "ForgeTestSupport.hpp"

namespace ForgeTests {

// HDR scene renderer (Renderer3D in PBR mode on the Forge backend): same checks as the Vulkan
// suites pbr/hdr/shadows, plus the Forge-specific target lifetime and environment threading.
void EmissiveModelPostProcessing() {
    const std::string gltf = LUX_EMISSIVE_FIXTURE_DIR "/EmissiveQuad.gltf";
    const std::string fbx = LUX_EMISSIVE_FIXTURE_DIR "/EmissiveQuad.fbx";
    std::string error;
    const auto gltfAsset = ModelAsset::Load(gltf, error);
    if (!gltfAsset || gltfAsset->materials.empty()) {
        std::printf("  glTF emissive fixture: %s\n", error.c_str());
        return Check(false, "glTF emissive fixture imports");
    }
    const auto fbxAsset = ModelAsset::Load(fbx, error);
    if (!fbxAsset || fbxAsset->materials.empty()) {
        std::printf("  FBX emissive fixture: %s\n", error.c_str());
        return Check(false, "FBX emissive fixture imports");
    }
    const auto& gltfMaterial = gltfAsset->materials.front();
    const auto& fbxMaterial = fbxAsset->materials.front();
    Check(gltfMaterial.emissiveTexture >= 0 && std::abs(gltfMaterial.emissive.x - 1.95) < .001 &&
              std::abs(fbxMaterial.emissive.z - 1.7) < .001,
          "glTF and FBX retain authored HDR emission factors and the glTF texture");

    Session session(320, 180, {}, true);
    if (!session.ok)
        return Check(false, "session for imported emissive models");
    uint32 width = 0, height = 0;
    if (!session.window.GetFramebufferSize(width, height) || !width || !height)
        return Check(false, "emissive test framebuffer has a usable size");
    PerspectiveCamera camera(ToRadians(60), double(width) / height, .1, 100);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Renderer3D::Context context(&session.gpu);
    Render3DSettings settings;
    settings.imageBasedLighting = settings.shadows = settings.toneMapping = false;
    settings.sun.intensity = settings.environmentIntensity = 0;
    settings.environmentColor = {};
    settings.bloomThreshold = .15f;
    Material3D material;
    material.albedoColor = {0, 0, 0, 1};
    material.doubleSided = true;
    Material3D backdrop;
    backdrop.albedoColor = {0, 0, 0, 1};
    const auto capture = [&](GpuFrameCapture& frame) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawCube({0, 0, -2}, {12, 12, .1}, backdrop);
            const bool gltfDrawn =
                context.DrawMeshAsset(gltf, Mat4::Translate({-.73, 0, 0}), material, 0);
            const bool fbxDrawn =
                context.DrawMeshAsset(fbx, Mat4::Translate({.73, 0, 0}), material, 0);
            context.EndScene();
            return gltfDrawn && fbxDrawn && context.GetLastAssetError().empty();
        });
    };
    GpuFrameCapture base, bloom, suppressed;
    if (!capture(base))
        return Check(false, "imported emissive models capture with lighting and bloom disabled");
    settings.bloomIntensity = 1;
    if (!capture(bloom) || bloom.width != base.width || bloom.height != base.height)
        return Check(false, "imported emissive models capture with bloom enabled");
    settings.bloomIntensity = 0;
    material.overrideEmissive = true;
    if (!capture(suppressed))
        return Check(false, "imported emissive models capture with a zero RGB override");

    const auto darkRed = At(base, .34f, .5f);
    const auto brightRed = At(base, .43f, .5f);
    const auto blue = At(base, .62f, .5f);
    Check(darkRed[0] > 40 && brightRed[0] > darkRed[0] + 45 && brightRed[0] > brightRed[1] + 45,
          "the glTF emissive texture modulates output with scene lighting disabled");
    Check(blue[2] > 115 && blue[2] > blue[1] + 45,
          "the FBX material emits blue with scene lighting disabled");
    int redHalo = 0, blueHalo = 0;
    for (uint32 y = 0; y < base.height; ++y)
        for (uint32 x = 0; x < base.width; ++x) {
            const auto* before = Pixel(base, x, y);
            if (before[0] > 1 || before[1] > 1 || before[2] > 1)
                continue;
            const auto* after = Pixel(bloom, x, y);
            if (x < base.width / 2)
                redHalo = std::max(redHalo, int(after[0]) - before[0]);
            else
                blueHalo = std::max(blueHalo, int(after[2]) - before[2]);
        }
    std::printf("  imported bloom halo on dark HDR surfaces: glTF +%d red, FBX +%d blue\n", redHalo,
                blueHalo);
    Check(redHalo > 3 && blueHalo > 3, "both imported emissions bloom onto the dark backdrop");
    Check(At(suppressed, .43f, .5f)[0] < 5 && At(suppressed, .62f, .5f)[2] < 5,
          "an explicit zero RGB material override silences both imported emissions");
}

void FogAndGlassAntialiasing() {
    Session session(128, 128, {}, true);
    if (!session.ok)
        return Check(false, "session for fog and glass antialiasing");
    const std::array<Vertex3D, 4> quad{{{{-.5, -.5, 0}, {0, 0, 1}, {0, 0}},
                                        {{.5, -.5, 0}, {0, 0, 1}, {1, 0}},
                                        {{.5, .5, 0}, {0, 0, 1}, {1, 1}},
                                        {{-.5, .5, 0}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D plane;
    if (!plane.Upload(&session.gpu, quad, indices))
        return Check(false, "fog antialiasing fixture uploads");

    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(60), 1, .1, 100);
    camera.SetTarget({0, 0, -1});
    camera.SetPosition({0, 0, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = settings.shadows = settings.toneMapping = false;
    settings.sun.intensity = 0;
    settings.environmentColor = {1, 1, 1};
    settings.fog.color = {};
    settings.fog.heightFalloff = 0;
    const auto capture = [&](GpuFrameCapture& frame, std::optional<double> glassX = {}) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            Material3D wall;
            wall.albedoColor = {.01f, .01f, .01f, 1};
            context.DrawMesh(plane, Mat4::Translate({0, 0, -5}) * Mat4::Scale({12, 12, 1}), wall);
            wall.albedoColor = {1, 1, 1, 1};
            context.DrawMesh(plane, Mat4::Translate({2, 0, -4}) * Mat4::Scale({4, 8, 1}), wall);
            if (glassX) {
                Material3D glass;
                glass.alphaMode = MaterialAlphaMode::Blend;
                glass.albedoColor = {1, 0, 0, .8f};
                context.DrawMesh(
                    plane, Mat4::Translate({*glassX, 0, -2.5}) * Mat4::Scale({.6, .6, 1}), glass);
            }
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };

    GpuFrameCapture noFog, fog, fogWithAA;
    if (!capture(noFog))
        return Check(false, "the opaque edge fixture captures without fog");
    settings.fog.density = .08f;
    if (!capture(fog))
        return Check(false, "the opaque edge fixture captures with fog");
    settings.screenSpaceAntialiasing = true;
    if (!capture(fogWithAA))
        return Check(false, "the opaque edge fixture captures with fog and spatial AA");
    const int brightInterior = At(fog, .75f, .5f)[0];
    int edgeChange = 0;
    for (int dx = -4; dx <= 4; ++dx) {
        const float x = .5f + float(dx) / fog.width;
        edgeChange = std::max(edgeChange, std::abs(At(fog, x, .5f)[0] - At(fogWithAA, x, .5f)[0]));
    }
    Check(session.gpu.GetFrameStats().volumetricFogPasses == 1 &&
              brightInterior + 10 < At(noFog, .75f, .5f)[0] && edgeChange >= 8 &&
              std::abs(At(fogWithAA, .75f, .5f)[0] - brightInterior) <= 2,
          "fog attenuates the scene while spatial AA acts only near the opaque edge");

    settings.fog.density = 0;
    double wireX = .5;
    const auto wire = [&](GpuFrameCapture& image) {
        return CaptureFrame(session, image, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            Material3D wall;
            wall.albedoColor = {0, 0, 0, 1};
            context.DrawMesh(plane, Mat4::Translate({0, 0, -5}) * Mat4::Scale({12, 12, 1}), wall);
            const auto pixel = 8.0 * std::tan(ToRadians(30)) / 128.0;
            wall.albedoColor = {1, 1, 1, 1};
            context.DrawMesh(
                plane, Mat4::Translate({pixel * wireX, 0, -4}) * Mat4::Scale({pixel, 8, 1}), wall);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    GpuFrameCapture wireAA, wireRaw;
    if (!wire(wireAA))
        return Check(false, "filtered wire capture");
    settings.screenSpaceAntialiasing = false;
    if (!wire(wireRaw))
        return Check(false, "unfiltered wire capture");
    const auto sharp = At(wireRaw, .5f, .5f)[0];
    const auto filtered = At(wireAA, .5f, .5f)[0];
    std::printf("  one pixel wire %d -> %d\n", sharp, filtered);
    Check(sharp > 150 && filtered >= sharp - 10,
          "spatial antialiasing preserves straight one-pixel details");
    settings.physicallyBasedBloom = true;
    settings.bloomIntensity = 1;
    settings.bloomScatter = 0;
    settings.bloomFireflySuppression = 0;
    const auto centroid = [](const GpuFrameCapture& image) {
        double total = 0, weighted = 0;
        for (uint32 x = 0; x < image.width; ++x) {
            const double luma = Pixel(image, x, image.height / 2)[0] / 255.;
            const double linear =
                luma <= .04045 ? luma / 12.92 : std::pow((luma + .055) / 1.055, 2.4);
            weighted += x * linear;
            total += linear;
        }
        return weighted / std::max(1e-6, total);
    };
    GpuFrameCapture firstWire, secondWire;
    if (!wire(firstWire))
        return Check(false, "first bloom wire capture");
    settings.screenSpaceAntialiasing = true;
    if (!wire(wireAA))
        return Check(false, "HDR spatial edge capture");
    Check(std::abs(At(firstWire, .5f, .5f)[0] - At(wireAA, .5f, .5f)[0]) <= 10,
          "spatial AA protects a one-pixel feature during physical bloom");
    settings.screenSpaceAntialiasing = false;
    wireX += 1.;
    if (!wire(secondWire))
        return Check(false, "second bloom wire capture");
    const auto shift = centroid(secondWire) - centroid(firstWire);
    std::printf("  one pixel physical bloom shift %.4f\n", shift);
    Check(std::abs(shift - 1.) < .08,
          "physical bloom follows a single pixel without a two-pixel snap");
    settings.bloomIntensity = 0;
    settings.physicallyBasedBloom = false;
    settings.temporalAntialiasing = true;
    GpuFrameCapture opaque, glass, movedGlass, foggedGlass;
    if (!capture(opaque) || !capture(glass, 1))
        return Check(false, "opaque and first glass frames capture with TAA");
    auto stats = session.gpu.GetFrameStats();
    Check(stats.temporalResolvePasses == 1 && stats.temporalHistoryPasses == 1,
          "adding glass preserves the opaque scene's temporal history");
    if (!capture(movedGlass, -1))
        return Check(false, "moved glass frame captures with TAA");
    const auto rightGlass = At(glass, .84f, .5f);
    const auto leftGlass = At(movedGlass, .16f, .5f);
    Check(session.gpu.GetFrameStats().temporalHistoryPasses == 1 &&
              rightGlass[0] > rightGlass[1] + 30 && leftGlass[0] > leftGlass[1] + 30 &&
              std::abs(At(movedGlass, .84f, .5f)[1] - At(opaque, .84f, .5f)[1]) <= 3,
          "moved glass blends at its present position without coloring the opaque history");

    settings.fog.density = .08f;
    settings.screenSpaceAntialiasing = true;
    if (!capture(foggedGlass, -1))
        return Check(false, "glass captures with fog, spatial AA and TAA enabled together");
    stats = session.gpu.GetFrameStats();
    Check(stats.volumetricFogPasses == 1 && stats.temporalHistoryPasses == 1 &&
              At(foggedGlass, .16f, .5f)[0] + 10 < leftGlass[0],
          "fog attenuates the glass overlay while opaque temporal history continues");
    Check(session.gpu.GetCounters().validationErrors == 0, "fog and glass AA transitions validate");
}

void PostProcessing() {
    Session s(256, 256);
    if (!s.ok)
        return Check(false, "postprocessing device available");
    Renderer3D::Context context(&s.gpu);
    Renderer3D::ScopedContext scope(context);
    PerspectiveCamera camera(ToRadians(60), 1, .1f, 100);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = settings.shadows = false;
    settings.sun.intensity = 0;
    settings.environmentIntensity = 4;
    settings.environmentColor = {1, 1, 1};
    Material3D bright, dark;
    bright.albedoColor = {1, 1, 1, 1};
    dark.albedoColor = {.005f, .005f, .005f, 1};
    float lampWidth = 1.f;
    const auto capture = [&] {
        GpuFrameCapture image;
        Check(CaptureFrame(s, image,
                           [&] {
                               s.gpu.Clear(.5f, 0, 0, 1);
                               Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
                               Renderer3D::DrawCube({0, 0, -2}, {9, 9, .1f}, dark);
                               Renderer3D::DrawCube({0, 0, 0}, {lampWidth, lampWidth, .1f}, bright);
                               Renderer3D::EndScene();
                               return true;
                           }),
              "camera postprocessing image captured");
        return image;
    };
    const auto base = capture();
    if (base.rgba.empty())
        return;
    settings.bloomIntensity = 1.f;
    settings.bloomThreshold = .5f;
    const auto halo = capture();
    if (halo.rgba.empty())
        return;
    Check(At(halo, .67f, .5f)[0] > At(base, .67f, .5f)[0] + 3,
          "HDR bloom spreads highlights onto a neighbouring dark surface");
    settings.physicallyBasedBloom = true;
    settings.bloomThreshold = 65504; // A thresholded implementation would reject every pixel.
    const auto scattered = capture();
    if (scattered.rgba.empty())
        return;
    Check(At(scattered, .67f, .5f)[0] > At(base, .67f, .5f)[0] + 3 &&
              At(scattered, .64f, .5f)[0] < At(base, .64f, .5f)[0],
          "optical bloom redistributes sub-threshold light from the source to its surround");
    bright.albedoColor = dark.albedoColor;
    const auto uniformScatter = capture();
    settings.bloomIntensity = 0;
    const auto uniformBase = capture();
    if (uniformBase.rgba.empty() || uniformScatter.rgba.empty())
        return;
    Check(At(uniformScatter, .5f, .5f) == At(uniformBase, .5f, .5f),
          "energy-conserving bloom leaves constant radiance unchanged");
    bright.albedoColor = {1, 1, 1, 1};
    settings.physicallyBasedBloom = false;
    settings.bloomIntensity = 1;
    settings.bloomThreshold = .5f;
    settings.environmentIntensity = 0;
    bright.emissive = {3, .25, .04};
    const auto lamp = capture();
    settings.bloomIntensity = 0;
    const auto lampWithoutBloom = capture();
    if (lamp.rgba.empty() || lampWithoutBloom.rgba.empty())
        return;
    Check(At(lamp, .5f, .5f)[0] > 175 &&
              At(lamp, .67f, .5f)[0] > At(lampWithoutBloom, .67f, .5f)[0] + 3,
          "a self-luminous HDR material blooms with every scene light switched off");
    settings.environmentIntensity = 4;
    bright.emissive = {};
    settings.autoExposure = true;
    const auto exposed = capture();
    if (exposed.rgba.empty())
        return;
    Check(At(exposed, .75f, .5f)[0] > At(base, .75f, .5f)[0] + 5,
          "dark surroundings raise metered exposure");
    settings.environmentIntensity = 40;
    const auto transition = capture();
    settings.autoExposure = false;
    capture(); // A frame without metering invalidates this view's exposure history.
    settings.autoExposure = true;
    const auto remetered = capture();
    if (transition.rgba.empty() || remetered.rgba.empty())
        return;
    Check(At(transition, .75f, .5f)[0] > At(remetered, .75f, .5f)[0] + 3,
          "exposure adapts over time across an abrupt lighting transition");
    // Both cameras meter from cold history so interpolation cannot hide a leaking highlight.
    lampWidth = .10f;
    bright.emissive = {4000, 4000, 4000};
    settings.autoExposure = false;
    capture();
    settings.autoExposure = true;
    const auto tinySun = capture();
    settings.autoExposure = false;
    capture();
    bright.emissive = {};
    settings.autoExposure = true;
    const auto noSun = capture();
    if (tinySun.rgba.empty() || noSun.rgba.empty())
        return;
    Check(std::abs(At(tinySun, .75f, .5f)[0] - At(noSun, .75f, .5f)[0]) <= 1,
          "upper histogram percentile rejects an isolated HDR light");
    settings.environmentIntensity = 4;
    const auto enteringShade = capture();
    settings.autoExposure = false;
    capture();
    settings.autoExposure = true;
    const auto indoorSettled = capture();
    if (enteringShade.rgba.empty() || indoorSettled.rgba.empty())
        return;
    Check(At(indoorSettled, .75f, .5f)[0] > At(enteringShade, .75f, .5f)[0] + 3,
          "eye adaptation brightens a dark interior gradually after leaving daylight");
    lampWidth = 1;
    settings.environmentIntensity = 4;
    settings.autoExposure = false;
    // Disable the filmic curve so the one-stop ratio is observable after decoding SDR.
    settings.toneMapping = false;
    auto& physical = settings.physicalCamera;
    physical = {true, false, 100, 1.f / 64, 2, 24, 12};
    const auto iso100 = capture();
    physical.iso = 200;
    const auto iso200 = capture();
    physical.iso = 100;
    physical.shutterSeconds *= 2;
    const auto longerShutter = capture();
    if (iso100.rgba.empty() || iso200.rgba.empty() || longerShutter.rgba.empty())
        return;
    const auto linearCentre = [&](const GpuFrameCapture& im) {
        const auto encoded = At(im, .5f, .5f)[0] / 255.;
        return std::pow((encoded + .055) / 1.055, 2.4);
    };
    Check(std::abs(linearCentre(iso200) / linearCentre(iso100) - 2.) < .06 &&
              At(iso200, .5f, .5f) == At(longerShutter, .5f, .5f),
          "doubling ISO or shutter duration gives one stop of linear scene exposure");
    physical = {true, false, 100, 1.f / 125, 16, 24, 25000};
    const auto originalSun = settings.sun;
    settings.sun = {{0, 0, -1}, {1, 1, 1}, 4};
    settings.environmentIntensity = 0;
    bright.albedoColor = {.18f, .18f, .18f, 1};
    bright.roughness = 1;
    const auto grayCard = capture();
    if (grayCard.rgba.empty())
        return;
    // At normal incidence the unit-rough dielectric has F0=.04 and D=1/pi, V=1/4.
    const double expectedCd = 100000. * (.96 * .18 + .04 * .25) / std::numbers::pi;
    const double measuredCd = linearCentre(grayCard) * 1.2 * 125. * 16. * 16.;
    std::printf("  18%% reference: %.0f cd/m2 from GPU pixel; %.0f cd/m2 predicted\n", measuredCd,
                expectedCd);
    Check(std::abs(measuredCd / expectedCd - 1.) < .025,
          "100 klx noon irradiance and the EV100 camera agree on a neutral reference surface");
    settings.sun = originalSun;
    bright.albedoColor = {1, 1, 1, 1};
    bright.roughness = .5f;
    settings.environmentIntensity = 4;
    physical = {};
    settings.toneMapping = true;
    settings.localExposure = 1;
    const auto local = capture();
    if (local.rgba.empty())
        return;
    Check(
        At(local, .75f, .5f)[0] > At(base, .75f, .5f)[0] + 4 &&
            At(local, .5f, .5f)[0] < At(base, .5f, .5f)[0] - 4 &&
            std::abs(At(local, .67f, .5f)[0] - At(local, .85f, .5f)[0]) < 4,
        "local exposure lifts the shadow plane and restrains the highlight across its silhouette");
    settings.localExposure = 0;
    settings.focusDistance = 20;
    settings.depthOfFieldRadius = 16;
    const auto defocused = capture();
    if (defocused.rgba.empty())
        return;
    size_t blurredEdges = 0;
    for (size_t i = 0; i < base.rgba.size(); i += 4)
        if (std::abs(int(defocused.rgba[i]) - base.rgba[i]) > 4)
            ++blurredEdges;
    Check(blurredEdges > 10 && At(base, .5f, .5f) == At(defocused, .5f, .5f),
          "depth of field blurs the out-of-focus edge and preserves uniform interiors");
    lampWidth = .05f;
    bright.emissive = {6, 2, 1};
    settings.apertureBlades = 3;
    const auto triangle = capture();
    settings.apertureBlades = 8;
    const auto octagon = capture();
    if (triangle.rgba.empty() || octagon.rgba.empty())
        return;
    size_t pupilPixels = 0;
    for (size_t i = 0; i < octagon.rgba.size(); i += 4)
        if (std::abs(int(triangle.rgba[i]) - octagon.rgba[i]) > 4)
            ++pupilPixels;
    Check(pupilPixels > 4, "aperture blade count changes the footprint of a defocused HDR point");
    lampWidth = 1;
    bright.emissive = {};
    settings.depthOfFieldRadius = 0;
    lampWidth = .055f;
    bright.emissive = {2, 1, .2};
    const auto pinpoint = capture();
    physical.depthOfField = true;
    physical.sensorHeightMm = 100;
    physical.fNumber = .8f;
    settings.focusDistance = 2.95f; // The front face is 5 cm ahead of the cube centre.
    const auto planeFocus = capture();
    settings.focusDistance = 20;
    const auto openLens = capture();
    physical.fNumber = 8;
    const auto stoppedDown = capture();
    if (pinpoint.rgba.empty() || planeFocus.rgba.empty() || openLens.rgba.empty() ||
        stoppedDown.rgba.empty())
        return;
    const auto footprintError = [&](const GpuFrameCapture& im) {
        uint64 difference = 0;
        for (size_t i = 0; i < im.rgba.size(); i += 4)
            difference += std::abs(int(im.rgba[i]) - int(pinpoint.rgba[i]));
        return difference;
    };
    const auto openDifference = footprintError(openLens);
    Check(openDifference > footprintError(planeFocus) + 50 &&
              openDifference > footprintError(stoppedDown) + 50,
          "thin-lens point spread grows off the focus plane and shrinks as the iris stops down");
    lampWidth = 1;
    physical.fNumber = .8f;
    settings.focusDistance = 20;
    settings.physicalCamera.autofocusSpeed = 4;
    const auto automatic = capture();
    settings.physicalCamera.autofocusSpeed = 0;
    settings.focusDistance = 2.95f;
    const auto manualFocus = capture();
    settings.focusDistance = 20;
    const auto manualMiss = capture();
    if (automatic.rgba.empty() || manualFocus.rgba.empty() || manualMiss.rgba.empty())
        return;
    uint64 focusError = 0, missError = 0;
    for (size_t i = 0; i < automatic.rgba.size(); i += 4) {
        focusError += std::abs(int(automatic.rgba[i]) - int(manualFocus.rgba[i]));
        missError += std::abs(int(automatic.rgba[i]) - int(manualMiss.rgba[i]));
    }
    Check(focusError + 50 < missError,
          "median depth autofocus places the foreground object on the focal plane");
    settings.colorGrade.saturation = 0;
    const auto grayGrade = capture();
    if (grayGrade.rgba.empty())
        return;
    const auto gray = At(grayGrade, .5f, .5f);
    Check(std::abs(gray[0] - gray[2]) < 2,
          "scene-linear saturation at zero preserves a neutral highlight");
    settings.colorGrade = {};
    physical = {};
    lampWidth = 1;
    bright.emissive = {};
    const auto file = std::filesystem::temp_directory_path() /
                      ("lux-grade-" + std::to_string(SDL_GetTicksNS()) + ".cube");
    {
        std::ofstream cube(file);
        cube << "LUT_3D_SIZE 2\n";
        for (unsigned i = 0; i < 8; ++i)
            cube << "0 1 0\n";
    }
    settings.colorGradingLut = file.string();
    const auto graded = capture();
    settings.fog.density = .1f;
    const auto fogged = capture();
    std::error_code ignored;

    for (const auto* image : {&graded, &fogged}) {
        if (image->rgba.empty())
            return;
        const auto pixel = At(*image, .5f, .5f);
        Check(pixel[0] < 3 && pixel[1] > 252 && pixel[2] < 3,
              "color grading applies the authored LUT after fog and tone mapping");
    }
    settings.fog.density = 0;
    const auto otherFile = file.parent_path() / ("blue-" + file.filename().string());
    {
        std::ofstream cube(otherFile);
        cube << "LUT_3D_SIZE 2\n";
        for (unsigned i = 0; i < 8; ++i)
            cube << "0 0 1\n";
    }
    const auto threeViews = [&](GpuFrameCapture& image) {
        return CaptureFrame(s, image, [&] {
            s.gpu.Clear(0, 0, 0, 1);
            const std::array<std::string, 3> paths{otherFile.string(), "", file.string()};
            for (size_t i = 0; i < paths.size(); ++i) {
                settings.colorGradingLut = paths[i];
                Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
                Renderer3D::DrawCube({double(i) - 1, 0, 0}, {.45, .45, .1}, bright);
                Renderer3D::EndScene();
            }
            return true;
        });
    };
    GpuFrameCapture views;
    const bool first = threeViews(views);
    const auto coldUploads = s.gpu.GetFrameStats().uploadBytes;
    const bool second = threeViews(views);
    const auto warmUploads = s.gpu.GetFrameStats().uploadBytes;
    settings.secondaryColorGradingLut = otherFile.string();
    settings.colorGradingMix = .5f;
    const auto blendedLut = capture();
    if (blendedLut.rgba.empty())
        return;
    const auto mixedColor = At(blendedLut, .5f, .5f);
    Check(mixedColor[0] < 3 && std::abs(mixedColor[1] - 128) < 3 &&
              std::abs(mixedColor[2] - 128) < 3,
          "two display-referred 3D LUTs crossfade at the authored weight");
    settings.colorGradingMix = 0;
    settings.secondaryColorGradingLut.clear();
    std::filesystem::remove(otherFile, ignored);
    std::filesystem::remove(file, ignored);
    Check(first && second && coldUploads >= warmUploads + 32,
          "alternating two LUTs and bypass in one frame uploads only the cold LUT once");
    if (second) {
        const auto blue = At(views, .21f, .5f), green = At(views, .79f, .5f);
        Check(blue[2] > 252 && blue[1] < 3 && green[1] > 252 && green[2] < 3,
              "separate scene passes retain distinct authored LUTs in one frame");
    }
    Check(context.GetLastAssetError().empty() && s.gpu.GetCounters().validationErrors == 0,
          "postprocessing completed with clean renderer diagnostics");
}

void Scene3D() {
    std::printf("[scene3d]\n");
    GpuDeviceConfig config;
    config.vsync = false; // The shutdown latency check must not measure display pacing.
    Session s(128, 128, config);
    if (!s.ok)
        return Check(false, "session for scene3d");
    Renderer3D::Context context(&s.gpu);
    Renderer3D::ScopedContext scoped(context);
    PerspectiveCamera camera(ToRadians(60), 1, .1f, 10);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    const std::array<Vertex3D, 4> vertices{{{{-1, -1, 0}, {0, 0, 1}, {0, 0}},
                                            {{1, -1, 0}, {0, 0, 1}, {1, 0}},
                                            {{1, 1, 0}, {0, 0, 1}, {1, 1}},
                                            {{-1, 1, 0}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D plane;
    Check(plane.Upload(&s.gpu, vertices, indices), "scene plane uploads");
    GpuFrameCapture c;

    std::vector<RenderVertex> cubeVertices;
    std::vector<uint32> cubeIndices;
    CubeMesh::Build({1, 1, 1, 1}, cubeVertices, cubeIndices);
    std::vector<Vertex3D> orientationVertices;
    for (const auto& vertex : cubeVertices)
        orientationVertices.push_back({vertex.position, vertex.normal, vertex.uv});
    Mesh3D orientationCube;
    Check(orientationCube.Upload(&s.gpu, orientationVertices, cubeIndices),
          "orientation cube uploads");
    for (int path = 0; path < 3; ++path) {
        const auto mode = path == 2 ? Render3DMode::Pbr : Render3DMode::Legacy;
        const char* label = path == 0   ? "procedural cube"
                            : path == 1 ? "migrated scene mesh"
                                        : "PBR scene mesh";
        const bool captured = CaptureFrame(s, c, [&] {
            s.gpu.Clear(0, 0, 0, 1);
            Render3DSettings settings;
            settings.mode = mode;
            settings.sun.direction = {0, 0, -1};
            settings.shadows = false;
            settings.imageBasedLighting = false;
            Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
            Material3D red, green;
            red.albedoColor = {1, 0, 0, 1};
            green.albedoColor = {0, 1, 0, 1};
            red.metallic = green.metallic = 1;
            red.roughness = green.roughness = 1;
            if (path == 0) {
                Renderer3D::DrawCube({0, .75f, 0}, {.44f, .44f, .44f}, red);
                Renderer3D::DrawCube({0, -.75f, 0}, {.44f, .44f, .44f}, green);
            } else {
                Renderer3D::DrawMesh(
                    orientationCube,
                    Mat4::Translate({0, .75f, 0}) * Mat4::Scale({.22f, .22f, .22f}), red);
                Renderer3D::DrawMesh(
                    orientationCube,
                    Mat4::Translate({0, -.75f, 0}) * Mat4::Scale({.22f, .22f, .22f}), green);
            }
            Renderer3D::EndScene();
            return true;
        });
        Check(captured, "vertical orientation frame captured");
        if (!captured)
            continue;
        const auto top = At(c, .5f, .28f);
        const auto bottom = At(c, .5f, .72f);
        std::printf("  %s orientation: top=%d,%d,%d bottom=%d,%d,%d\n", label, top[0], top[1],
                    top[2], bottom[0], bottom[1], bottom[2]);
        Check(top[0] > 20 && top[0] > top[1] && bottom[1] > 20 && bottom[1] > bottom[0],
              "PBR geometry places positive world Y above negative world Y");
    }

    // PBR materials (Engine_pbr).
    auto material = [&](float metallic, float roughness, bool modern) {
        Check(CaptureFrame(s, c,
                           [&] {
                               s.gpu.Clear(0, 0, 0, 1);
                               Render3DSettings r;
                               r.mode = modern ? Render3DMode::Pbr : Render3DMode::Legacy;
                               r.sun.direction = {0, 0, -1};
                               r.shadows = false;
                               r.imageBasedLighting = false;
                               Renderer3D::BeginScene(camera, SceneRenderView(r, 1));
                               Material3D m;
                               m.albedoColor = {.3f, .1f, .03f, 1};
                               m.metallic = metallic;
                               m.roughness = roughness;
                               Renderer3D::DrawMesh(plane, Mat4{}, m);
                               Renderer3D::EndScene();
                               return true;
                           }),
              "PBR frame captured");
        return At(c, .5f, .5f);
    };
    const auto dielectric = material(0, .65f, true);
    Check(context.GetLastAssetError().empty(), "HDR scene renders without fallback");
    if (!context.GetLastAssetError().empty())
        std::printf("  scene error: %s\n", context.GetLastAssetError().c_str());
    const auto metal = material(1, .65f, true);
    const auto glossy = material(0, .2f, true);
    std::printf("  dielectric=%d,%d metal=%d,%d glossy=%d\n", dielectric[0], dielectric[1],
                metal[0], metal[1], glossy[0]);
    Check(dielectric[0] > 5, "lit dielectric is visible");
    Check(dielectric != metal, "metallic changes the GPU output");
    Check(glossy[0] > dielectric[0] + 10, "roughness changes the specular highlight");
    Check(material(1, .65f, false) == metal,
          "legacy compatibility input uses PBR metallic and roughness");

    // Untouched pixels keep the clear colour; a 2D overlay after the scene keeps its colour.
    Check(CaptureFrame(s, c,
                       [&] {
                           s.gpu.Clear(0, 0, 1, 1);
                           Render3DSettings r;
                           r.mode = Render3DMode::Pbr;
                           r.imageBasedLighting = false;
                           r.shadows = false;
                           Renderer3D::BeginScene(camera, SceneRenderView(r, 1));
                           Renderer3D::DrawCube({0, 0, 0}, {.5f, .5f, .5f}, {});
                           Renderer3D::EndScene();
                           const std::array<RenderVertex, 3> overlay{
                               {{{-1, -1, 0}, {0, 1, 0, 1}, {0, 0}},
                                {{-.6f, -1, 0}, {0, 1, 0, 1}, {0, 0}},
                                {{-1, -.6f, 0}, {0, 1, 0, 1}, {0, 0}}}};
                           return s.gpu.DrawTriangles(overlay, Mat4{});
                       }),
          "scene with overlay captured");
    const auto corner = At(c, .98f, .02f);
    Check(corner[0] == 0 && corner[1] == 0 && corner[2] == 255,
          "background outside the scene keeps the clear colour");
    const auto centre = At(c, .5f, .5f);
    Check(centre != corner, "cube covers the centre");
    std::printf("  centre=%d,%d,%d corner=%d,%d,%d\n", centre[0], centre[1], centre[2], corner[0],
                corner[1], corner[2]);
    int greens = 0;
    for (size_t i = 0; i < c.rgba.size(); i += 4)
        greens += c.rgba[i] == 0 && c.rgba[i + 1] == 255 && c.rgba[i + 2] == 0;
    Check(greens > 20, "2D overlay drawn after tone mapping keeps its colour");

    // Shadows (Engine_shadows) and shadow map lifetime (#36).
    PerspectiveCamera view(ToRadians(55), 1, .1f, 100);
    view.SetPosition({6, 7, 9});
    view.SetTarget({0, 1, 0});
    Render3DSettings shadowed;
    shadowed.mode = Render3DMode::Pbr;
    shadowed.imageBasedLighting = false;
    shadowed.environmentColor = {.04f, .04f, .04f};
    shadowed.sun.direction = {.7f, -1, .3f};
    shadowed.sun.intensity = 3;
    shadowed.shadows = false;
    Material3D ground;
    ground.albedoColor = {.5f, .5f, .5f, 1};
    ground.roughness = .7f;
    Material3D object;
    object.albedoColor = {.6f, .15f, .04f, 1};
    object.roughness = .4f;
    auto shadowFrame = [&](float shift = 0) {
        GpuFrameCapture out;
        Check(CaptureFrame(s, out,
                           [&] {
                               s.gpu.Clear(.03f, .04f, .05f, 1);
                               Renderer3D::BeginScene(view, SceneRenderView(shadowed, 1));
                               Renderer3D::DrawCube({0, -.1f, 0}, {10, .2f, 10}, ground);
                               Renderer3D::DrawCube({shift, 1, 0}, {1, 2, 1}, object);
                               Renderer3D::EndScene();
                               return true;
                           }),
              "shadow frame captured");
        return out;
    };
    const auto lit = shadowFrame();
    const uint64 noShadowBytes = s.gpu.GetMemoryStats().allocationBytes;
    shadowed.shadows = true;
    const auto dark = shadowFrame();
    Check(context.GetLastAssetError().empty(), "shadow pass renders without fallback");
    size_t darker = 0;
    for (size_t i = 0; i < lit.rgba.size(); i += 4)
        darker += lit.rgba[i] > dark.rgba[i] + 20;
    std::printf("  shadow darkened_pixels=%zu\n", darker);
    Check(darker > 50, "directional shadow darkens receiver pixels");
    Check(shadowFrame(2).rgba != dark.rgba, "moving the caster moves the shadow");
    shadowed.shadowResolution = 4096;
    shadowFrame();
    const uint64 bigShadowBytes = s.gpu.GetMemoryStats().allocationBytes;
    Check(bigShadowBytes >= noShadowBytes + 4096ull * 4096 * 4, "4096 shadow map is accounted");
    shadowed.shadows = false;
    for (int i = 0; i < 4; ++i)
        shadowFrame();
    std::printf("  scene bytes: no shadow %llu, 4096 shadow %llu, after off %llu\n",
                static_cast<unsigned long long>(noShadowBytes),
                static_cast<unsigned long long>(bigShadowBytes),
                static_cast<unsigned long long>(s.gpu.GetMemoryStats().allocationBytes));
    Check(s.gpu.GetMemoryStats().allocationBytes == noShadowBytes,
          "turning shadows off releases the shadow map");
    const uint64 before = s.gpu.GetMemoryStats().allocationBytes;
    for (int i = 0; i < 40; ++i) {
        shadowed.shadows = (i % 2) == 0;
        shadowFrame();
    }
    shadowed.shadows = false;
    for (int i = 0; i < 4; ++i)
        shadowFrame();
    Check(s.gpu.GetMemoryStats().allocationBytes == before,
          "shadow toggles leave no allocations behind");

    // Image-based lighting and sky (Engine_hdr): the procedural sky of an empty path.
    Render3DSettings sky;
    sky.mode = Render3DMode::Pbr;
    sky.shadows = false;
    sky.showSkybox = true;
    sky.imageBasedLighting = true;
    auto skyFrame = [&] {
        GpuFrameCapture out;
        CaptureFrame(s, out, [&] {
            s.gpu.Clear(1, 0, 1, 1);
            Renderer3D::BeginScene(camera, SceneRenderView(sky, 1));
            Material3D m;
            m.albedoColor = {.8f, .8f, .8f, 1};
            m.roughness = .3f;
            Renderer3D::DrawMesh(plane, Mat4::Scale({.3f, .3f, .3f}), m);
            Renderer3D::EndScene();
            return true;
        });
        return out;
    };
    const auto start = SDL_GetTicks();
    while (!context.IsEnvironmentReady() && SDL_GetTicks() - start < 20000)
        skyFrame();
    Check(context.IsEnvironmentReady(), "environment prepared in the background");
    const auto withSky = skyFrame();
    const auto skyCorner = At(withSky, .02f, .02f);
    std::printf("  sky corner=%d,%d,%d centre=%d,%d,%d\n", skyCorner[0], skyCorner[1], skyCorner[2],
                At(withSky, .5f, .5f)[0], At(withSky, .5f, .5f)[1], At(withSky, .5f, .5f)[2]);
    Check(!(skyCorner[0] == 255 && skyCorner[1] == 0 && skyCorner[2] == 255),
          "sky replaces the clear colour");
    Check(context.GetLastAssetError().empty(), "IBL scene renders without errors");
    sky.showSkybox = false;
    const auto noSky = skyFrame();
    const auto plain = At(noSky, .02f, .02f);
    Check(plain[0] == 255 && plain[1] == 0 && plain[2] == 255,
          "without the sky the clear colour stays");
    const auto iblCentre = At(noSky, .5f, .5f);
    Check(iblCentre[0] > 20, "image-based lighting lights the plane");

    // Renderer shutdown while an environment is still being prepared never waits for it (#38).
    {
        Renderer3D::Context other(&s.gpu);
        Renderer3D::ScopedContext otherScope(other);
        Render3DSettings fresh = sky;
        fresh.environmentRotation = 10;
        CaptureFrame(s, c, [&] {
            s.gpu.Clear(0, 0, 0, 1);
            Renderer3D::BeginScene(camera, SceneRenderView(fresh, 1));
            Renderer3D::DrawCube({0, 0, 0}, {.5f, .5f, .5f}, {});
            Renderer3D::EndScene();
            return true;
        });
        other.Shutdown();
    }
    const auto quick = SDL_GetTicksNS();
    for (int i = 0; i < 4; ++i)
        Check(Begin(s.window, s.gpu) && s.gpu.Clear(0, 0, 0, 1) && s.gpu.EndFrame(),
              "frame after shutdown");
    const double ms = (SDL_GetTicksNS() - quick) / 1e6;
    std::printf("  4 frames after shutdown during preparation: %.1f ms\n", ms);
    Check(ms < 250, "shutdown during environment preparation does not stall later frames");

    // Window resize: the HDR target follows the swap chain.
    Check(s.window.SetSize(200, 150), "window resized for the scene");
    s.window.PollEvents();
    Check(CaptureFrame(s, c,
                       [&] {
                           s.gpu.Clear(0, 0, 1, 1);
                           Render3DSettings r;
                           r.mode = Render3DMode::Pbr;
                           r.imageBasedLighting = false;
                           r.shadows = false;
                           Renderer3D::BeginScene(camera, SceneRenderView(r, 1));
                           Renderer3D::DrawCube({0, 0, 0}, {.5f, .5f, .5f}, {});
                           Renderer3D::EndScene();
                           return true;
                       }),
          "scene after resize captured");
    std::printf("  after resize: %ux%u\n", c.width, c.height);
    Check(c.width == 200 && c.height == 150, "capture follows the new window size");
    Check(At(c, .5f, .5f) != At(c, .02f, .02f) && At(c, .02f, .02f)[2] == 255,
          "scene drawn at the new size");
    Check(context.GetLastAssetError().empty(), "no scene errors after resize");
}

void MaterialModes() {
    Session session(96, 96);
    if (!session.ok)
        return Check(false, "material session initializes");
    Renderer3D::Context context(&session.gpu);
    Renderer3D::ScopedContext scoped(context);
    PerspectiveCamera camera(ToRadians(60), 1, .1f, 10);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    const std::array<Vertex3D, 4> vertices{{{{-1, -1, 0}, {0, 0, 1}, {0, 0}},
                                            {{1, -1, 0}, {0, 0, 1}, {1, 0}},
                                            {{1, 1, 0}, {0, 0, 1}, {1, 1}},
                                            {{-1, 1, 0}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D plane;
    Check(plane.Upload(&session.gpu, vertices, indices), "material plane uploads");
    for (auto renderMode : {Render3DMode::Legacy, Render3DMode::Pbr}) {
        Render3DSettings settings;
        settings.mode = renderMode;
        settings.shadows = false;
        settings.imageBasedLighting = false;
        settings.toneMapping = false;
        settings.sun.direction = {0, 0, -1};
        const auto render = [&](Material3D nearMaterial, Material3D farMaterial, bool reverse) {
            GpuFrameCapture capture;
            Check(CaptureFrame(session, capture,
                               [&] {
                                   session.gpu.Clear(0, 0, 1, 1);
                                   Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
                                   const auto nearDraw = [&] {
                                       Renderer3D::DrawMesh(plane, Mat4::Translate({0, 0, .25f}),
                                                            nearMaterial);
                                   };
                                   const auto farDraw = [&] {
                                       Renderer3D::DrawMesh(plane, Mat4::Translate({0, 0, -.25f}),
                                                            farMaterial);
                                   };
                                   if (reverse) {
                                       nearDraw();
                                       farDraw();
                                   } else {
                                       farDraw();
                                       nearDraw();
                                   }
                                   Renderer3D::EndScene();
                                   return true;
                               }),
                  "material frame captures");
            return At(capture, .5f, .5f);
        };
        Material3D red, green;
        red.albedoColor = {1, 0, 0, .5f};
        green.albedoColor = {0, 1, 0, .5f};
        red.metallic = green.metallic = 1;
        red.roughness = green.roughness = 1;
        red.alphaMode = green.alphaMode = MaterialAlphaMode::Blend;
        const auto forward = render(red, green, false);
        const auto reverse = render(red, green, true);
        Check(forward == reverse && forward[0] > 10 && forward[1] > 10 && forward[2] > 10,
              "transparent layers sort independently of insertion order");
        red.alphaMode = MaterialAlphaMode::Opaque;
        const auto opaque = render(red, green, true);
        Check(opaque[0] > 10 && opaque[1] < 3 && opaque[2] < 3,
              "opaque material writes depth and ignores alpha");
        red.alphaMode = MaterialAlphaMode::Mask;
        red.alphaCutoff = .75f;
        const auto masked = render(red, green, true);
        Check(masked[0] < 3 && masked[1] > 10 && masked[2] > 10,
              "mask cutoff exposes geometry behind it");
        red.alphaCutoff = .25f;
        Check(render(red, green, true)[1] < 3, "mask passing cutoff writes depth");
        red.alphaMode = MaterialAlphaMode::Blend;
        green.alphaMode = MaterialAlphaMode::Opaque;
        green.albedoColor.w = 1;
        red.albedoColor.w = 0;
        const auto zero = render(red, green, false);
        Check(zero[0] < 3 && zero[1] > 10 && zero[2] < 3,
              "zero-alpha blend preserves opaque background");
        Check(context.GetLastAssetError().empty(), "material renderer reports no errors");
    }
}

void MaterialTextures() {
    std::printf("[material textures]\n");
    Session session(96, 96);
    if (!session.ok)
        return Check(false, "texture session initializes");
    for (const auto dimensions : {std::array<uint32, 2>{1, 1}, {1, 9}, {13, 1}, {7, 5}}) {
        const auto [width, height] = dimensions;
        std::vector<uint8> pixels(static_cast<size_t>(width) * height * 4, 255);
        GpuTexture texture;
        TextureSampling sampling{true, TextureAddressMode::Repeat, true, false};
        Check(texture.Initialize(&session.gpu, width, height, pixels.data(), TextureFilter::Linear,
                                 TextureColorSpace::Srgb, sampling),
              "odd or one-dimensional mip texture uploads");
        Check(texture.GetMipCount() > 0 && texture.GetStorageBytes() >= pixels.size(),
              "GPU mip accounting is exposed");
        std::vector<TextureMipLevel> levels;
        Check(BuildTextureMipChain(width, height, pixels, TextureColorSpace::Srgb, false, levels) &&
                  texture.GetMipCount() == levels.size(),
              "GPU receives every CPU mip level");
        std::vector<RenderVertex> quad;
        PushQuad(quad, 48, 48, 24, 0, {1, 1, 1, 1});
        GpuFrameCapture capture;
        Check(CaptureFrame(session, capture,
                           [&] {
                               session.gpu.Clear(0, 0, 0, 1);
                               return session.gpu.DrawTriangles(
                                   quad, Mat4::Orthographic(0, 96, 96, 0, -1, 1), &texture);
                           }),
              "one-dimensional mip texture renders");
        const auto center = At(capture, .5f, .5f);
        Check(center[0] > 250 && center[1] > 250 && center[2] > 250,
              "one-dimensional mip texture samples valid white texels");
    }
    Renderer3D::Context context(&session.gpu);
    Renderer3D::ScopedContext scoped(context);
    PerspectiveCamera camera(ToRadians(60), 1, .1f, 10);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    const std::array<Vertex3D, 4> vertices{{{{-1, -1, 0}, {0, 0, 1}, {0, 0}},
                                            {{1, -1, 0}, {0, 0, 1}, {1, 0}},
                                            {{1, 1, 0}, {0, 0, 1}, {1, 1}},
                                            {{-1, 1, 0}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D plane;
    Check(plane.Upload(&session.gpu, vertices, indices), "mapped material plane uploads");
    const auto folder = std::filesystem::temp_directory_path() /
                        ("LuxMaterialMaps-" + std::to_string(SDL_GetTicksNS()));
    std::filesystem::create_directories(folder);

    struct Cleanup {
        std::filesystem::path path;

        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{folder};

    const auto image = [&](const char* name, std::array<uint8, 4> pixel) {
        std::array<uint8, 22> bytes{};
        bytes[2] = 2;
        bytes[12] = bytes[14] = 1;
        bytes[16] = 32;
        bytes[17] = 40;
        bytes[18] = pixel[2];
        bytes[19] = pixel[1];
        bytes[20] = pixel[0];
        bytes[21] = pixel[3];
        const auto path = folder / name;
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const auto utf8 = path.u8string();
        return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    };
    const auto black = image("black.tga", {0, 0, 0, 255});
    const auto white = image("white.tga", {255, 255, 255, 255});
    const auto tilted = image("normal.tga", {255, 128, 128, 255});
    Render3DSettings settings;
    settings.mode = Render3DMode::Pbr;
    settings.shadows = settings.imageBasedLighting = settings.toneMapping = false;
    settings.environmentColor = {.2f, .2f, .2f};
    settings.sun.direction = {0, 0, -1};
    settings.sun.intensity = 2;
    const MaterialTextures3D* runtimeTextures = nullptr;
    const auto renderFrame = [&](Material3D material, const Mesh3D* geometry = nullptr) {
        GpuFrameCapture capture;
        Check(CaptureFrame(session, capture,
                           [&] {
                               session.gpu.Clear(0, 0, 0, 1);
                               Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
                               if (runtimeTextures)
                                   context.DrawMeshWithTextures(geometry ? *geometry : plane,
                                                                Mat4::Identity(), material,
                                                                *runtimeTextures);
                               else
                                   Renderer3D::DrawMesh(geometry ? *geometry : plane,
                                                        Mat4::Identity(), material);
                               Renderer3D::EndScene();
                               return true;
                           }),
              "mapped material frame captures");
        return capture;
    };
    const auto render = [&](Material3D material, const Mesh3D* geometry = nullptr) {
        return At(renderFrame(material, geometry), .5f, .5f);
    };
    const auto difference = [](auto a, auto b) {
        return std::abs(int(a[0]) - b[0]) + std::abs(int(a[1]) - b[1]) + std::abs(int(a[2]) - b[2]);
    };
    Material3D material;
    material.albedoColor = {.4f, .4f, .4f, 1};
    const auto base = render(material);
    material.normalTexture = tilted;
    const auto normalMapped = render(material);
    Check(difference(base, normalMapped) > 10, "normal texture changes actual lighting");
    const std::array<uint8, 4> normalPixel{255, 128, 128, 255};
    const std::array<uint8, 4> blackPixel{0, 0, 0, 255};
    GpuTexture runtimeNormal, runtimeRoughness;
    Check(runtimeNormal.Initialize(&session.gpu, 1, 1, normalPixel.data()) &&
              runtimeRoughness.Initialize(&session.gpu, 1, 1, blackPixel.data()),
          "runtime material maps upload");
    MaterialTextures3D generatedMaps;
    generatedMaps.normal = &runtimeNormal;
    runtimeTextures = &generatedMaps;
    material.normalTexture.clear();
    Check(render(material) == normalMapped, "runtime normal matches file-backed normal");
    runtimeTextures = nullptr;
    material.normalScale = 0;
    material.normalTexture.clear();
    material.metallic = 1;
    material.metallicTexture = black;
    const auto dielectric = render(material);
    material.metallicTexture = white;
    Check(difference(dielectric, render(material)) > 5,
          "metallic texture changes actual PBR response");
    material.metallic = 0;
    material.metallicTexture.clear();
    material.roughness = 1;
    material.roughnessTexture = black;
    const auto smooth = render(material);
    material.roughnessTexture = white;
    Check(difference(smooth, render(material)) > 5, "roughness texture changes actual highlight");
    material.roughnessTexture.clear();
    generatedMaps.normal = nullptr;
    generatedMaps.roughness = &runtimeRoughness;
    runtimeTextures = &generatedMaps;
    Check(render(material) == smooth, "runtime roughness matches file-backed roughness");
    runtimeTextures = nullptr;
    settings.sun.intensity = 0;
    material.occlusionTexture = black;
    const auto occluded = render(material);
    material.occlusionStrength = 0;
    Check(difference(occluded, render(material)) > 20,
          "AO texture modulates environment lighting with strength");
    auto repeatVertices = vertices;
    for (auto& vertex : repeatVertices)
        vertex.texCoords.x += .75f;
    Mesh3D repeatPlane;
    Check(repeatPlane.Upload(&session.gpu, repeatVertices, indices), "repeat plane uploads");
    std::array<uint8, 26> twoColour{};
    twoColour[2] = 2;
    twoColour[12] = 2;
    twoColour[14] = 1;
    twoColour[16] = 32;
    twoColour[17] = 40;
    twoColour[20] = twoColour[21] = twoColour[23] = twoColour[25] = 255;
    const auto repeatPath = folder / "repeat.tga";
    {
        std::ofstream output(repeatPath, std::ios::binary);
        output.write(reinterpret_cast<const char*>(twoColour.data()), twoColour.size());
    }
    const auto repeatUtf8 = repeatPath.u8string();
    material = {};
    material.baseColorTexture =
        std::string(reinterpret_cast<const char*>(repeatUtf8.data()), repeatUtf8.size());
    material.textureSampling.anisotropic = false;
    material.textureSampling.addressMode = TextureAddressMode::Clamp;
    settings.mode = Render3DMode::Legacy;
    settings.sun.intensity = 1;
    const auto clamped = render(material, &repeatPlane);
    material.textureSampling.addressMode = TextureAddressMode::Repeat;
    const auto repeated = render(material, &repeatPlane);
    Check(clamped[1] > clamped[0] + 30 && repeated[0] > repeated[1] + 30,
          "Repeat sampler wraps UVs while Clamp retains the edge texel");
    material.textureSampling.anisotropic = true;
    Check(render(material, &repeatPlane)[0] > 20, "anisotropic Repeat sampler renders");

    constexpr size_t maskSize = 64;
    std::vector<uint8> mask(18 + maskSize * maskSize * 4, 255);
    std::fill_n(mask.begin(), 18, uint8{0});
    mask[2] = 2;
    mask[12] = mask[14] = maskSize;
    mask[16] = 32;
    mask[17] = 40;
    constexpr std::array<uint8, 4> alpha{192, 64, 0, 0};
    for (size_t i = 0; i < maskSize * maskSize; ++i)
        mask[18 + i * 4 + 3] = alpha[i % alpha.size()];
    const auto maskPath = folder / "coverage.tga";
    {
        std::ofstream output(maskPath, std::ios::binary);
        output.write(reinterpret_cast<const char*>(mask.data()), mask.size());
    }
    const auto maskUtf8 = maskPath.u8string();
    material.baseColorTexture = {reinterpret_cast<const char*>(maskUtf8.data()), maskUtf8.size()};
    auto minifiedVertices = vertices;
    for (auto& vertex : minifiedVertices)
        vertex.texCoords = vertex.texCoords * 16;
    Mesh3D minified;
    Check(minified.Upload(&session.gpu, minifiedVertices, indices), "minified plane uploads");
    for (const auto [cutoff, expected] : {std::pair{.5f, 64}, std::pair{.001f, 128}}) {
        material.alphaCutoff = cutoff;
        const auto capture = renderFrame(material, &minified);
        int covered = 0;
        for (uint32 y = capture.height / 2 - 8; y < capture.height / 2 + 8; ++y)
            for (uint32 x = capture.width / 2 - 8; x < capture.width / 2 + 8; ++x)
                covered += capture.rgba[(size_t(y) * capture.width + x) * 4] > 20;
        Check(std::abs(covered - expected) <= 4, "minified alpha mask retains authored coverage");
    }
    {
        const auto saved = settings;
        settings.motionBlurShutter = 1;
        auto stationary = material;
        stationary.motionInstance = 147;
        stationary.alphaCutoff = .5f;
        const auto first = renderFrame(stationary, &minified);
        const auto second = renderFrame(stationary, &minified);
        const auto changes = [](const GpuFrameCapture& a, const GpuFrameCapture& b) {
            int changed = 0;
            for (int y = 0; y < 32; ++y)
                for (int x = 0; x < 32; ++x) {
                    const float u = .5f + (x - 15.5f) / a.width;
                    const float v = .5f + (y - 15.5f) / a.height;
                    changed += (At(a, u, v)[0] > 20) != (At(b, u, v)[0] > 20);
                }
            return changed;
        };
        const auto delta = changes(first, second);
        ++stationary.motionInstance;
        const auto next = renderFrame(stationary, &minified);
        const auto stable = renderFrame(stationary, &minified);
        std::printf("  Stationary mask coverage changes %d, %d, between instances %d\n", delta,
                    changes(next, stable), changes(second, stable));
        Check(session.gpu.GetFrameStats().objectMotionDraws == 1 && !delta &&
                  !changes(next, stable) && changes(second, stable) > 100,
              "motion history preserves stable per-instance alpha coverage");
        settings = saved;
    }
    auto coloredVertices = vertices;
    for (auto& vertex : coloredVertices)
        vertex.color = {0, 1, 0, 1};
    Mesh3D coloredPlane;
    Check(coloredPlane.Upload(&session.gpu, coloredVertices, indices), "colored plane uploads");
    const auto green = render({}, &coloredPlane);
    Check(green[1] > green[0] + 30, "3D mesh upload preserves vertex color");
    for (auto& vertex : coloredVertices)
        vertex.color = {1, 0, 0, 1};
    Check(coloredPlane.UpdateVertices(coloredVertices), "colored plane updates");
    const auto red = render({}, &coloredPlane);
    Check(red[0] > red[1] + 30, "3D mesh update preserves vertex color");
    // A painted 50% transition must reveal the tops of individual materials.
    auto reliefVertices = vertices;
    for (auto& vertex : reliefVertices)
        vertex.color.w = .5f;
    Mesh3D reliefPlane;
    Check(reliefPlane.Upload(&session.gpu, reliefVertices, indices),
          "terrain relief plane uploads");
    settings.mode = Render3DMode::Pbr;
    settings.environmentColor = {1, 1, 1};
    settings.sun.intensity = 0;
    Material3D terrain;
    terrain.alphaMode = MaterialAlphaMode::Opaque;
    terrain.baseColorTexture = image("red.tga", {255, 0, 0, 255});
    terrain.heightTexture = black;
    terrain.terrainLayer = TerrainLayer3D{image("green.tga", {0, 255, 0, 255}), "", "", white, 0};
    const auto painted = render(terrain, &reliefPlane);
    terrain.terrainLayer->heightBlend = 1;
    const auto meadow = render(terrain, &reliefPlane);
    std::swap(terrain.heightTexture, terrain.terrainLayer->heightTexture);
    const auto gravel = render(terrain, &reliefPlane);
    Check(std::abs(int(painted[0]) - painted[1]) < 10 && meadow[1] > meadow[0] + 60 &&
              gravel[0] > gravel[1] + 60,
          "material height selects the higher terrain layer");
    terrain.terrainLayer.reset();
    terrain.baseColorTexture =
        std::string(reinterpret_cast<const char*>(repeatUtf8.data()), repeatUtf8.size());
    terrain.heightTexture = black;
    camera.SetPosition({1.3, 0, 2});
    const auto flat = render(terrain);
    terrain.parallaxDepth = .45f;
    const auto inset = render(terrain);
    terrain.heightTexture = white;
    const auto top = render(terrain);
    Check(inset[0] > flat[0] + 12 && inset[1] + 12 < flat[1] && difference(flat, top) <= 2,
          "oblique POM offsets a recessed texel while white relief stays on the mesh surface");
    settings.environmentColor = {};
    settings.sun.intensity = 2.f;
    settings.sun.direction = {0, 0, 1};
    Material3D leaf;
    leaf.alphaMode = MaterialAlphaMode::Opaque;
    leaf.albedoColor = {.12f, .48f, .07f, 1};
    const auto backlitSolid = render(leaf);
    auto& foliage = leaf.surface.emplace();
    foliage.model = SurfaceModel::Foliage;
    foliage.transmission = .8f;
    leaf.subsurfaceRadius = {.0003, .0009, .0002};
    leaf.subsurfaceThickness = .00028f;
    const auto thinLeaf = render(leaf);
    leaf.subsurfaceThickness = .008f;
    const auto thickLeaf = render(leaf);
    std::printf("  backlit green solid/thin/thick = %d/%d/%d\n", backlitSolid[1], thinLeaf[1],
                thickLeaf[1]);
    Check(thinLeaf[1] > backlitSolid[1] + 20 && thinLeaf[1] > thickLeaf[1] + 20,
          "foliage transmission responds to measured leaf thickness under backlighting");

    {
        const auto saved = settings;
        settings.postDebugView = PostDebugView::BaseColor;
        auto needles = vertices;
        Mesh3D card;
        const auto orient = [&](double y) {
            for (auto& vertex : needles)
                vertex.normal = {0, y, 0};
            return card.Upload(&session.gpu, needles, indices);
        };
        Check(orient(1), "upward foliage card uploads");
        auto twig = leaf;
        twig.alphaMode = MaterialAlphaMode::Mask;
        twig.alphaCutoff = .5f;
        twig.albedoColor = {1, 1, 1, 1};
        twig.baseColorTexture = image("twig.tga", {100, 48, 24, 255});
        const auto bare = render(twig, &card);
        twig.surface->foliageSnow = 1;
        const auto snow = render(twig, &card);
        std::printf("  Foliage twig RGB %d,%d,%d -> %d,%d,%d\n", bare[0], bare[1], bare[2], snow[0],
                    snow[1], snow[2]);
        Check(bare[0] > bare[1] + 15 && snow[1] > 165 && snow[0] <= snow[1] + 5 &&
                  snow[2] >= snow[1] && snow[2] < 255,
              "snow covers reddish stems without amplifying their red channel");
        twig.surface->foliageSnow = .5f;
        const auto dusted = render(twig, &card);
        Check(dusted[1] > bare[1] && dusted[1] < snow[1], "partial snow blends continuously");
        twig.surface->foliageSnow = 1;
        Check(orient(-1) && render(twig, &card) == bare, "undersides retain the bare material");
        twig.baseColorTexture = image("cutout.tga", {100, 48, 24, 0});
        Check(orient(1) && render(twig, &card)[0] == 0, "snow preserves alpha-cutout holes");
        settings = saved;
    }

    settings.temporalDebugView = TemporalDebugView::Transparency;
    Material3D glass;
    glass.alphaMode = MaterialAlphaMode::Blend;
    glass.albedoColor = {.7f, .3f, .2f, .5f};
    const auto coverage = render(glass);
    Check(session.gpu.GetFrameStats().temporalResolvePasses == 1 && coverage[0] > 80 &&
              coverage[0] < 230 && std::abs(coverage[0] - coverage[1]) < 2 &&
              std::abs(coverage[0] - coverage[2]) < 2,
          "ordinary blended geometry composites its measured alpha in the transparency diagnostic");
    settings.temporalDebugView = TemporalDebugView::Off;

    Check(context.GetLastAssetError().empty(), "material texture loading has no hidden errors");
}

} // namespace ForgeTests
