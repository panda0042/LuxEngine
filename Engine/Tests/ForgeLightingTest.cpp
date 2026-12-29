#include "ForgeTestSupport.hpp"

namespace ForgeTests {

void LocalPhotometricLights() {
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(96, 96, config);
    if (!session.ok)
        return Check(false, "session for photometric lights");
    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(60), 1, .1, 20);
    camera.SetPosition({0, 0, 4});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.sun.intensity = 0;
    settings.environmentIntensity = 0;
    settings.environmentColor = {};
    settings.imageBasedLighting = false;
    settings.toneMapping = false;
    settings.shadows = false;
    settings.localLights = {
        {{0, 0, 1.1}, {1, 1, 1}, 1, 12, false, LocalLightUnits::Candela, {0, 0, -1}, 15, 30}};
    auto& lamp = settings.localLights.front();
    const auto sample = [&](std::span<const PointLight> points = {}) {
        GpuFrameCapture frame;
        const bool captured = CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1, points));
            Material3D material;
            material.albedoColor = {.7f, .7f, .7f, 1};
            context.DrawCube({0, 0, -.4}, {1, 1, 1}, material);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
        Check(captured, "capture photometric receiver");
        return captured ? At(frame, .5f, .5f)[0] : 0;
    };
    const int closeLight = sample();
    lamp.position.z += 1;
    const int distant = sample();
    lamp.direction = {1, 0, 0};
    const int outside = sample();
    Check(closeLight > distant + 16 && distant > outside + 16 && outside < 5,
          "candela spotlight falls with distance and excludes its side");
    lamp.direction = {0, 0, -1};
    std::array<PointLight, Renderer3D::MaxPointLights> points{};
    for (auto& point : points)
        point.intensity = 0;
    Check(Near(sample(points), outside) && context.GetStats().droppedPointLights == 1,
          "per-frame lights occupy all slots before scene lights");
    Check(Near(sample(std::span(points).first(points.size() - 1)), distant) &&
              context.GetStats().droppedPointLights == 0,
          "authored spotlight returns when the final slot is available");
    Check(session.gpu.GetCounters().validationErrors == 0, "photometric frames validate");
}

void RayTracedLighting() {
    std::printf("[ray_traced_lighting]\n");
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(128, 128, config, true);
    if (!session.ok)
        return Check(false, "session for hardware ray tracing");

    constexpr std::array<Vec3, 4> horizontal{
        {{-.5, -.5, 0}, {.5, -.5, 0}, {.5, .5, 0}, {-.5, .5, 0}}};
    constexpr std::array<Vec3, 4> vertical{
        {{0, -.5, -.5}, {0, .5, -.5}, {0, .5, .5}, {0, -.5, .5}}};
    constexpr std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    const auto quad = [&](Mesh3D& mesh, const std::array<Vec3, 4>& positions, Vec3 normal) {
        std::array<Vertex3D, 4> vertices;
        for (size_t i = 0; i < vertices.size(); ++i)
            vertices[i] = {positions[i], normal, {}};
        return mesh.Upload(&session.gpu, vertices, indices);
    };
    Mesh3D screenPlane;
    if (!quad(screenPlane, horizontal, {0, 0, 1}))
        return Check(false, "ray tracing fixture geometry uploads");

    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(35), 1, .1, 50);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.shadows = false;
    settings.toneMapping = false;
    settings.environmentColor = {.12, .12, .12};
    settings.sun.direction = {-2, 0, -1};
    settings.sun.intensity = 3;
    const auto capture = [&](GpuFrameCapture& frame, auto&& draw,
                             std::span<const PointLight> points = {}) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1, points));
            draw();
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    Material3D matte;
    matte.alphaMode = MaterialAlphaMode::Opaque;
    matte.albedoColor = {.9f, .9f, .9f, 1};
    const auto shadowScene = [&] {
        context.DrawMesh(screenPlane, Mat4::Scale({3, 3, 1}), matte);
        // The center's ray toward the sun intersects this quad at (2, 0, 1),
        // outside the camera frustum. The raster shadow pass is disabled.
        const Mat4 caster = Mat4::Translate({2, 0, 1}) * Mat4::Scale({.55, .55, 1});
        context.DrawMesh(screenPlane, caster, matte);
    };
    GpuFrameCapture unshadowed, shadowed;
    if (!capture(unshadowed, shadowScene))
        return Check(false, "raster receiver frame captures");
    settings.rayTracing.shadows = true;
    if (!capture(shadowed, shadowScene)) {
        std::printf("  graphics error: %s / %s\n", context.GetLastAssetError().c_str(),
                    session.gpu.GetLastError().c_str());
        return Check(false, "ray tracing receiver frame captures");
    }
    const auto light = At(unshadowed, .5f, .5f);
    const auto shade = At(shadowed, .5f, .5f);
    const auto rayStats = session.gpu.GetFrameStats();
    std::printf("  shadow pixel %d -> %d, RT passes %u, AS builds %u\n", light[0], shade[0],
                rayStats.rayTracedPasses, rayStats.accelerationStructureBuilds);
    if (!session.gpu.GetInfo().rayTracing) {
        Check(light == shade && rayStats.rayTracedPasses == 0 &&
                  rayStats.accelerationStructureBuilds == 0,
              "ray tracing settings preserve raster output without ray query support");
        return;
    }
    Check(rayStats.rayTracedPasses > 0 && rayStats.accelerationStructureBuilds >= 2,
          "builds a BLAS and TLAS and submits the ray-traced scene pass");
    Check(light[0] > shade[0] + 25, "an off-screen caster blocks sunlight through the TLAS");
    settings.shadowLightAngularRadius = .035f;
    GpuFrameCapture soft;
    if (!capture(soft, shadowScene))
        return Check(false, "finite sun ray shadow renders without a raster map");
    const auto penumbra = [&](const GpuFrameCapture& image) {
        unsigned partial = 0;
        for (uint32 x = 0; x < image.width; ++x) {
            const auto p = (size_t(image.height / 2) * image.width + x) * 4;
            const int value = image.rgba[p];
            partial += value > shade[0] + 8 && value + 8 < unshadowed.rgba[p];
        }
        return partial;
    };
    std::printf("  finite sun penumbra pixels %u -> %u\n", penumbra(shadowed), penumbra(soft));
    Check(penumbra(soft) >= penumbra(shadowed) + 4 &&
              std::abs(At(soft, .5f, .5f)[0] - shade[0]) <= 3,
          "finite angular radius softens ray shadow edges and preserves the umbra");
    settings.shadowLightAngularRadius = 0;
    GpuFrameCapture hard;
    Check(capture(hard, shadowScene) && hard.rgba == shadowed.rgba,
          "zero angular radius restores the single-ray shadow");
    {
        Mesh3D caster;
        std::array<Vertex3D, 81> vertices;
        std::vector<uint32> faces;
        for (uint32 y = 0; y <= 8; ++y) {
            for (uint32 x = 0; x <= 8; ++x) {
                const uint32 i = y * 9 + x;
                vertices[i] = {{x / 8. - .5, y / 8. - .5, 0}, {0, 0, 1}, {}};
                if (x && y)
                    faces.insert(faces.end(), {i - 10, i - 9, i, i - 10, i, i - 1});
            }
        }
        if (!caster.Upload(&session.gpu, vertices, faces))
            return Check(false, "dynamic ray caster uploads");
        const auto draw = [&] {
            context.DrawMesh(screenPlane, Mat4::Scale({3, 3, 1}), matte);
            context.DrawMesh(caster, Mat4::Translate({2, 0, 1}), matte);
        };
        GpuFrameCapture frame;
        if (!capture(frame, draw))
            return Check(false, "dynamic ray caster warms up");
        const auto invalid = std::span(vertices).first(80);
        Check(!caster.UpdateVertices(invalid) && capture(frame, draw) &&
                  At(frame, .5f, .5f) == shade &&
                  session.gpu.GetFrameStats().accelerationStructureBuilds == 1,
              "rejected vertex update preserves the cached BLAS and shadow");
        uint32 allocations = 0, reuses = 0;
        bool correct = true;
        for (int step = 0; step < 8; ++step) {
            const bool occludes = step % 2 != 0;
            for (size_t i = 0; i < vertices.size(); ++i)
                vertices[i].position.x = -.5 + double(i % 9) * (occludes ? .125 : .025);
            if (!caster.UpdateVertices(vertices) || !capture(frame, draw))
                return Check(false, "updated ray geometry captures");
            const auto stats = session.gpu.GetFrameStats();
            allocations += stats.rayTriangleBufferAllocations;
            reuses += stats.rayTriangleRangeReuses;
            correct &= At(frame, .5f, .5f) == (occludes ? shade : light) &&
                       stats.accelerationStructureBuilds == 2 && !stats.rayTriangleBudgetMisses;
        }
        std::printf("  dynamic ray atlas allocations %u, range reuses %u\n", allocations, reuses);
        Check(correct,
              "only the changed BLAS and TLAS rebuild and the shadow follows the vertices");
        Check(!allocations && reuses == 8,
              "completed ray triangle ranges recycle without repacking");
        const auto twoPasses = [&] {
            const auto pass = [&] {
                context.BeginScene(camera, SceneRenderView(settings, 1));
                draw();
                context.EndScene();
                return context.GetLastAssetError().empty();
            };
            return session.gpu.Clear(0, 0, 0, 1) && pass() && caster.UpdateVertices(vertices) &&
                   pass();
        };
        Check(CaptureFrame(session, frame, twoPasses) &&
                  session.gpu.GetFrameStats().rayTracedPasses == 2 &&
                  !session.gpu.GetFrameStats().rayTriangleRangeReuses,
              "a second pass cannot overwrite triangle data recorded earlier in the frame");
        Mesh3D overflow;
        if (!overflow.Upload(&session.gpu, vertices, std::vector<uint32>(3 * 2'000'000)))
            return Check(false, "ray triangle budget fixture uploads");
        Check(capture(frame,
                      [&] {
                          draw();
                          context.DrawMesh(overflow, Mat4::Translate({2, 0, 1}), matte);
                      }) &&
                  session.gpu.GetFrameStats().rayTriangleBudgetMisses == 1 &&
                  !session.gpu.GetFrameStats().rayTriangleBufferAllocations &&
                  At(frame, .5f, .5f) == shade,
              "an over-budget draw leaves the active ray geometry intact");
        Check(capture(frame, draw) && !session.gpu.GetFrameStats().rayTriangleBudgetMisses &&
                  session.gpu.GetFrameStats().accelerationStructureBuilds == 1 &&
                  At(frame, .5f, .5f) == shade,
              "the next pass reuses both cached meshes after a budget miss");
    }
    {
        std::array<uint8, 16> pixels;
        pixels.fill(255);
        GpuTexture solid, cutout;
        if (!solid.Initialize(&session.gpu, 2, 2, pixels.data()))
            return Check(false, "Opaque mask texture uploads");
        pixels.back() = 0;
        if (!cutout.Initialize(&session.gpu, 2, 2, pixels.data()))
            return Check(false, "Cutout mask texture uploads");
        Material3D mask = matte;
        mask.alphaMode = MaterialAlphaMode::Mask;
        mask.alphaCutoff = .5f;
        const auto shadowPixel = [&](GpuTexture& texture) {
            GpuFrameCapture frame;
            if (!capture(frame, [&] {
                    context.DrawMesh(screenPlane, Mat4::Scale({3, 3, 1}), matte);
                    context.DrawMesh(screenPlane,
                                     Mat4::Translate({2, 0, 1}) * Mat4::Scale({.55, .55, 1}), mask,
                                     &texture);
                }))
                return -1;
            return int(At(frame, .5f, .5f)[0]);
        };
        Check(shadowPixel(solid) == shade[0], "Fully covered textured masks occlude sunlight");
        Check(shadowPixel(cutout) == light[0], "Partial masks must not cast a solid rectangle");
        mask.albedoColor.w = .25f;
        Check(shadowPixel(solid) == light[0], "Tint below the mask cutoff rejects ray occlusion");
        mask.albedoColor.w = 1.f;
        Check(shadowPixel(solid) == shade[0], "Ray visibility recovers after restoring coverage");
    }
    {
        const float sunlight = settings.sun.intensity;
        settings.sun.intensity = 0;
        settings.rayTracing.shadows = false;
        std::array<PointLight, 1> points;
        points[0].position = {4, 0, 2};
        points[0].radius = 8;
        points[0].intensity = 6;
        points[0].castsShadow = false;
        GpuFrameCapture pointLit, pointShade, directionalFlag;
        const bool lit = capture(pointLit, shadowScene, points);
        points[0].castsShadow = true;
        const bool shaded = capture(pointShade, shadowScene, points);
        settings.rayTracing.shadows = true;
        const bool withFlag = capture(directionalFlag, shadowScene, points);
        Check(lit && shaded && withFlag &&
                  At(pointShade, .5f, .5f)[0] + 20 < At(pointLit, .5f, .5f)[0] &&
                  At(pointShade, .5f, .5f) == At(directionalFlag, .5f, .5f),
              "Point shadows include offscreen occluders without directional rays");
        points[0].position = {0, 0, -2};
        auto receiver = matte;
        const auto drawReceiver = [&] {
            context.DrawMesh(screenPlane, Mat4::Scale({3, 3, 1}), receiver);
        };
        GpuFrameCapture backlit, transmitted, outOfRange;
        if (!capture(backlit, drawReceiver, points))
            return Check(false, "backlit opaque receiver captures");
        auto& leaf = receiver.surface.emplace();
        leaf.model = SurfaceModel::Foliage;
        leaf.transmission = .8f;
        receiver.subsurfaceRadius = {.0003, .0009, .0002};
        receiver.subsurfaceThickness = .00028f;
        if (!capture(transmitted, drawReceiver, points))
            return Check(false, "backlit transmitting receiver captures");
        points[0].radius = 1;
        Check(capture(outOfRange, drawReceiver, points) &&
                  At(transmitted, .5f, .5f)[1] > At(backlit, .5f, .5f)[1] + 20 &&
                  At(transmitted, .5f, .5f)[1] > At(outOfRange, .5f, .5f)[1] + 20,
              "point backlighting preserves leaf transmission only within the light radius");
        settings.rayTracing.shadows = false;
        settings.sun.intensity = sunlight;
    }

    Mesh3D firstMirror, secondMirror, tiltedWater;
    if (!quad(firstMirror, horizontal, {.555570233, 0, .831469612}) ||
        !quad(secondMirror, vertical, {1, 0, 0}) ||
        !quad(tiltedWater, horizontal, {.906307787, 0, .422618262}))
        return Check(false, "reflection and refraction fixture geometry uploads");

    settings.sun.intensity = 0;
    settings.rayTracing = {};
    settings.rayTracing.reflections = true;
    settings.rayTracing.maxBounces = 1;
    Material3D mirror;
    mirror.alphaMode = MaterialAlphaMode::Opaque;
    mirror.albedoColor = {1, 1, 1, 1};
    mirror.metallic = 1;
    mirror.roughness = .045f;
    Material3D red;
    red.alphaMode = MaterialAlphaMode::Opaque;
    red.albedoColor = {1, 0, 0, 1};
    const auto reflectionScene = [&] {
        context.DrawMesh(firstMirror, Mat4::Scale({2, 2, 2}), mirror);
        context.DrawMesh(secondMirror, Mat4::Translate({3, 0, 1.24}), mirror);
        // From the first mirror, the center ray reaches x=3, z=1.24 and
        // bounces back toward this red plane at x=1.55, z=1.84.
        context.DrawMesh(secondMirror, Mat4::Translate({1.55, 0, 1.84}) * Mat4::Scale({1, .8, .45}),
                         red);
    };
    GpuFrameCapture oneBounce, twoBounces;
    if (!capture(oneBounce, reflectionScene))
        return Check(false, "single-bounce reflection captures");
    settings.rayTracing.maxBounces = 2;
    if (!capture(twoBounces, reflectionScene))
        return Check(false, "multi-bounce reflection captures");
    const auto once = At(oneBounce, .5f, .5f);
    const auto twice = At(twoBounces, .5f, .5f);
    std::printf("  reflection one=%d,%d,%d two=%d,%d,%d\n", once[0], once[1], once[2], twice[0],
                twice[1], twice[2]);
    Check(std::abs(once[0] - once[1]) < 10 && twice[0] > twice[1] + 25,
          "the second specular bounce reaches the off-screen red plane");

    settings.rayTracing = {};
    settings.rayTracing.waterReflections = true;
    GpuFrameCapture opaqueOnly;
    if (!capture(opaqueOnly, reflectionScene))
        return Check(false, "water-only reflection settings render an opaque scene");
    Check(session.gpu.GetFrameStats().rayTracedPasses == 0 &&
              session.gpu.GetFrameStats().accelerationStructureBuilds == 0,
          "water-only reflections skip ray dispatch and AS builds without water");

    settings.rayTracing = {};
    Material3D water;
    water.albedoColor = {0, 0, 0, 1};
    water.roughness = .06f;
    water.water = WaterMaterial3D{{}, 2};
    const auto refractionScene = [&] {
        context.DrawMesh(tiltedWater, Mat4::Scale({2, 2, 2}), water);
        context.DrawMesh(screenPlane, Mat4::Translate({-3.14, 0, -4}), red);
    };
    GpuFrameCapture rasterWater, tracedWater;
    if (!capture(rasterWater, refractionScene))
        return Check(false, "raster water frame captures");
    settings.rayTracing.refractions = true;
    if (!capture(tracedWater, refractionScene))
        return Check(false, "ray-traced water frame captures");
    const auto rasterColor = At(rasterWater, .5f, .5f);
    const auto tracedColor = At(tracedWater, .5f, .5f);
    std::printf("  refraction raster=%d,%d,%d RT=%d,%d,%d\n", rasterColor[0], rasterColor[1],
                rasterColor[2], tracedColor[0], tracedColor[1], tracedColor[2]);
    Check(std::abs(rasterColor[0] - rasterColor[1]) < 10 && tracedColor[0] > tracedColor[1] + 25,
          "ray-traced water refraction sees geometry absent from opaque scene color");
    settings.rayTracing = {};
    settings.imageBasedLighting = true;
    settings.environmentIntensity = .6f;
    Material3D ceramic;
    ceramic.alphaMode = MaterialAlphaMode::Opaque;
    ceramic.albedoColor = {0, 0, 0, 1};
    ceramic.roughness = 1;
    ceramic.surface.emplace();
    ceramic.surface->indexOfRefraction = 2.25f;
    ceramic.surface->specularTint = {1, .1, .1};
    const auto chart = [&] { context.DrawMesh(screenPlane, Mat4::Scale({3, 3, 1}), ceramic); };
    GpuFrameCapture rasterIbl, tracedIbl;
    const auto start = SDL_GetTicks();
    do {
        if (!capture(rasterIbl, chart))
            return Check(false, "rough specular IBL fixture captures");
    } while (!context.IsEnvironmentReady() && SDL_GetTicks() - start < 20000);
    if (!context.IsEnvironmentReady() || !capture(rasterIbl, chart))
        return Check(false, "rough specular environment ready");
    settings.rayTracing.reflections = true;
    if (!capture(tracedIbl, chart))
        return Check(false, "rough specular ray fixture captures");
    const auto before = At(rasterIbl, .5f, .5f);
    const auto after = At(tracedIbl, .5f, .5f);
    std::printf("  rough IBL RGB %d,%d,%d -> %d,%d,%d\n", before[0], before[1], before[2], after[0],
                after[1], after[2]);
    Check(session.gpu.GetFrameStats().rayTracedPasses == 1 && before[0] > before[1] + 5 &&
              Near(before[0], after[0]) && Near(before[1], after[1]) && Near(before[2], after[2]),
          "enabling ray reflections preserves IOR, tint and multiple scattering at full roughness");
    Check(session.gpu.GetCounters().validationErrors == 0,
          "ray queries and acceleration structure barriers validate");
}

void RayInstancePool() {
    const auto verify = [](uint32 framesInFlight, bool pooled) {
        GpuDeviceConfig config;
        config.vsync = false;
        config.framesInFlight = framesInFlight;
        config.disableRayInstancePool = !pooled;
        Session session(128, 128, config, true);
        if (!session.ok)
            return Check(false, "session for ray instance buffer lifetime");
        const auto info = session.gpu.GetInfo();
        if (!info.rayTracing)
            return;

#if defined(_WIN32)
        const std::unique_ptr<SDL_SharedObject, decltype(&SDL_UnloadObject)> module(
            SDL_LoadObject((std::string(SDL_GetBasePath()) + "LuxForge.dll").c_str()),
            SDL_UnloadObject);
        if (!module)
            return Check(false, "load the DXR scene probes");
        const auto tlasAllocations = reinterpret_cast<uint32 (*)()>(
            SDL_LoadFunction(module.get(), "LuxForgeTestTlasAllocations"));
        const auto failRefresh = SDL_LoadFunction(module.get(), "LuxForgeTestFailNextTlasRefresh");
        if (!tlasAllocations || !failRefresh)
            return Check(false, "DXR scene probes available");
        const auto initial = tlasAllocations();
#endif

        constexpr std::array<Vertex3D, 4> vertices{{
            {{-.5, -.5, 0}, {0, 0, 1}, {0, 0}},
            {{.5, -.5, 0}, {0, 0, 1}, {1, 0}},
            {{.5, .5, 0}, {0, 0, 1}, {1, 1}},
            {{-.5, .5, 0}, {0, 0, 1}, {0, 1}},
        }};
        constexpr std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
        Mesh3D plane;
        if (!plane.Upload(&session.gpu, vertices, indices))
            return Check(false, "ray instance buffer geometry uploads");
        Renderer3D::Context context(&session.gpu);
        PerspectiveCamera camera(ToRadians(35), 1, .1, 50);
        camera.SetPosition({0, 0, 3});
        camera.SetTarget({0, 0, 0});
        Render3DSettings settings;
        settings.imageBasedLighting = settings.shadows = settings.toneMapping = false;
        settings.sun.intensity = settings.environmentIntensity = 0;
        settings.environmentColor = {};
        settings.rayTracing.reflections = true;
        settings.rayTracing.maxBounces = 1;
        Material3D mirror, light;
        mirror.albedoColor = {1, 1, 1, 1};
        mirror.roughness = .045f;
        mirror.metallic = 1;
        light.albedoColor = {0, 0, 0, 1};

        const auto draw = [&](unsigned emitterCopies, double rightOffset = 0.) {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            for (int side : {-1, 1}) {
                context.BeginScene(camera, SceneRenderView(settings, 1));
                context.DrawMesh(
                    plane, Mat4::Translate({.43 * side, 0, 0}) * Mat4::Scale({.5, .5, .5}), mirror);
                light.emissive = side < 0 ? Vec3{4, 0, 0} : Vec3{0, 4, 0};
                const unsigned copies = side < 0 ? 1 : emitterCopies;
                const double offset = side < 0 ? 0. : rightOffset;
                for (unsigned i = 0; i < copies; ++i)
                    context.DrawMesh(
                        plane, Mat4::Translate({offset, 0, 4 + .02 * i}) * Mat4::Scale({4, 4, 4}),
                        light);
                context.EndScene();
                if (!context.GetLastAssetError().empty())
                    return false;
            }
            return true;
        };
        const auto submit = [&](unsigned emitterCopies) {
            return Begin(session.window, session.gpu) && draw(emitterCopies) &&
                   session.gpu.EndFrame();
        };
        const auto counts = [&](uint32 allocations, uint32 reuses) {
            const auto stats = session.gpu.GetFrameStats();
            return stats.rayTracedPasses == 2 &&
                   stats.rayInstanceBufferAllocations == allocations &&
                   stats.rayInstanceBufferReuses == reuses;
        };

        bool warmed = true;
        for (uint32 frame = 0; frame <= info.framesInFlight; ++frame) {
            if (!submit(1))
                return Check(false, "two ray scenes submit during instance buffer warmup");
            const bool reuse = pooled && frame == info.framesInFlight;
            warmed &= counts(reuse ? 0 : 2, reuse ? 2 : 0);
        }
        Check(warmed, "each ray pass allocates once per completed frame slot with pooling");
        GpuFrameCapture frame;
        if (!CaptureFrame(session, frame, [&] { return draw(1); }))
            return Check(false, "same-frame ray metadata capture");
        const auto left = At(frame, .27f, .5f), right = At(frame, .73f, .5f);
        Check(left[0] > 170 && left[1] < 25 && right[0] < 25 && right[1] > 170 &&
                  counts(pooled ? 0 : 2, pooled ? 2 : 0),
              "same-frame ray passes preserve separate metadata with and without pooling");
#if defined(_WIN32)
        Check(tlasAllocations() - initial == 2 * (info.framesInFlight + (pooled ? 0 : 2)),
              "DXR allocates one TLAS per pass and completed slot when pooling");
        const auto allocated = tlasAllocations();
        Check(CaptureFrame(session, frame, [&] { return draw(1, 12); }) &&
                  At(frame, .27f, .5f)[0] > 170 && At(frame, .73f, .5f)[1] < 25 &&
                  session.gpu.GetFrameStats().accelerationStructureBuilds == 2 &&
                  tlasAllocations() - allocated == (pooled ? 0u : 2u),
              "rebuilt TLAS follows a moving emitter without changing the other view");
        if (pooled) {
            failRefresh();
            Check(CaptureFrame(session, frame, [&] { return draw(1); }) &&
                      At(frame, .27f, .5f)[0] > 170 && At(frame, .73f, .5f)[1] > 170 &&
                      tlasAllocations() == allocated + 1,
                  "failed TLAS refresh replaces just the affected pass");
            for (uint32 i = 0; i < info.framesInFlight; ++i)
                if (!submit(1))
                    return Check(false, "replay both ray passes after a failed TLAS refresh");
            Check(tlasAllocations() == allocated + 1,
                  "replacement TLAS is reusable on the next visit");
        }
#endif
        if (pooled) {
            bool grew = true;
            for (uint32 iteration = 0; iteration <= info.framesInFlight; ++iteration) {
                if (!submit(5))
                    return Check(false, "ray pass grows its metadata capacity");
                const bool needsCapacity = iteration < info.framesInFlight;
                grew &= counts(needsCapacity ? 1 : 0, needsCapacity ? 1 : 2);
            }
            Check(grew, "only the growing ray pass reallocates each completed frame slot");
#if defined(_WIN32)
            Check(tlasAllocations() == allocated + 1 + info.framesInFlight,
                  "only the pass that gained instances needs new TLAS storage");
            const auto beforeShrink = tlasAllocations();
            Check(submit(1) && tlasAllocations() == beforeShrink + 1 && counts(0, 2),
                  "shrinking a TLAS does not shrink the independently sized metadata");
            if (info.framesInFlight == 1) {
                for (int i = 0; i < 62; ++i)
                    if (!Begin(session.window, session.gpu) || !session.gpu.Clear(0, 0, 0, 1) ||
                        !session.gpu.EndFrame())
                        return Check(false, "complete idle frames before ray scene eviction");
                Check(submit(1) && tlasAllocations() == beforeShrink + 3 && counts(2, 0),
                      "idle ray passes release TLAS storage and metadata together");
            }
#endif
        }
        Check(session.gpu.WaitIdle() && session.gpu.GetCounters().validationErrors == 0,
              "ray instance buffers complete without validation errors");
    };

    verify(1, true);
    verify(3, true);
    verify(3, false);
}

void VirtualShadowMap() {
    std::printf("[virtual_shadow_map]\n");
    Session session(160, 160, {}, true);
    if (!session.ok)
        return Check(false, "session for virtual shadows");

    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(55), 1, .1, 100);
    camera.SetPosition({6, 7, 9});
    camera.SetTarget({0, 1, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.environmentColor = {.04, .04, .04};
    settings.sun.direction = {.7, -1, .3};
    settings.sun.intensity = 3;
    settings.shadowResolution = 1024;
    Material3D ground, object;
    ground.albedoColor = {.5f, .5f, .5f, 1};
    ground.alphaMode = MaterialAlphaMode::Opaque;
    object.albedoColor = {.6f, .15f, .04f, 1};

    const auto capture = [&](GpuFrameCapture& frame, double receiverWidth = 10.,
                             double receiverDepth = 0., double receiverZ = 0.) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(.03f, .04f, .05f, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawCube({0, -.1, receiverZ},
                             {receiverWidth, .2, receiverDepth > 0 ? receiverDepth : receiverWidth},
                             ground);
            context.DrawCube({0, 1, 0}, {1, 2, 1}, object);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };

    GpuFrameCapture lit, paged, dense;
    settings.shadows = false;
    if (!capture(lit))
        return Check(false, "unshadowed receiver renders");
    const auto baselineBytes = session.gpu.GetMemoryStats().allocationBytes;

    settings.shadows = true;
    settings.virtualShadows = true;
    if (!capture(paged) || lit.rgba.size() != paged.rgba.size())
        return Check(false, "virtual shadow pages render");
    const auto pages = session.gpu.GetFrameStats().virtualShadowPages;
    const auto pagedBytes = session.gpu.GetMemoryStats().allocationBytes - baselineBytes;
    GpuFrameCapture reused;
    Check(capture(reused) && paged.rgba == reused.rgba &&
              session.gpu.GetFrameStats().reusedShadowPages == pages,
          "unchanged virtual pages reuse identical depth without caster redraws");
    settings.textureLodBias = 3;
    Check(capture(reused) && session.gpu.GetFrameStats().reusedShadowPages < pages &&
              capture(reused) && session.gpu.GetFrameStats().reusedShadowPages == pages,
          "A changed alpha mip bias invalidates cached pages until the next frame");
    settings.textureLodBias = 0;
    const auto originalSun = settings.sun.direction;
    settings.sun.direction = {-.8, -1, .45};
    Check(capture(reused) && session.gpu.GetFrameStats().reusedShadowPages == 0 &&
              paged.rgba != reused.rgba,
          "sun rotation invalidates cached virtual shadow pages");
    settings.sun.direction = originalSun;
    Check(pages > 1 && pages <= 9 && pagedBytes == 768ull * 768 * 4,
          "receiver coverage maps multiple pages into the smaller physical atlas");
    int darkened = 0;
    for (size_t i = 0; i < paged.rgba.size(); i += 4)
        darkened += lit.rgba[i] > paged.rgba[i] + 20;
    Check(darkened > 25, "casters darken receivers through the page table");

    settings.virtualShadows = false;
    if (!capture(dense) || dense.rgba.size() != paged.rgba.size())
        return Check(false, "dense reference shadows render");
    int changed = 0;
    for (size_t i = 0; i < dense.rgba.size(); i += 4)
        changed += std::abs(int(dense.rgba[i]) - int(paged.rgba[i])) > 2;
    std::printf("  resident pages %u, atlas bytes %llu, changed pixels %d\n", pages,
                static_cast<unsigned long long>(pagedBytes), changed);
    Check(changed < 16, "paged PCF matches dense shadow edges across virtual page boundaries");

    settings.virtualShadows = true;
    Check(capture(dense, 120.) && session.gpu.GetFrameStats().virtualShadowPages == 0,
          "oversubscribed atlas falls back to dense coverage");
    Check(session.gpu.GetFrameStats().requestedShadowPages == 16,
          "dense fallback reports the requested virtual pages");

    settings.sun.direction = {0, -1, 0};
    GpuFrameCapture rectangular;
    const bool rectangleCaptured = capture(rectangular, 40., 24., -9.);
    const auto rectangleStats = session.gpu.GetFrameStats();
    Check(rectangleCaptured && rectangleStats.requestedShadowPages == 12 &&
              rectangleStats.virtualShadowPages == 12,
          "a rectangular atlas keeps twelve requested pages resident");
    settings.virtualShadows = false;
    if (!capture(dense, 40., 24., -9.) || rectangular.rgba.size() != dense.rgba.size())
        return Check(false, "rectangular and dense reference frames capture");
    changed = 0;
    for (size_t i = 0; i < dense.rgba.size(); i += 4)
        changed += std::abs(int(dense.rgba[i]) - int(rectangular.rgba[i])) > 2;
    Check(changed < 16, "rectangular atlas preserves dense shadow coverage");

    camera.SetPosition({0, 5, 5});
    camera.SetTarget({});
    settings.shadowRange = 60;
    settings.cascadedShadows = true;
    object.gpuInstancing = false;
    const auto cascades = [&](GpuFrameCapture& frame, double casterX) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(.03f, .04f, .05f, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawCube({0, -.1, 0}, {10, .2, 10}, ground);
            context.DrawCube({casterX, 12, 0}, {2, 1, 2}, object);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    GpuFrameCapture outside, farOnly, overhead;
    if (!cascades(outside, 200))
        return Check(false, "empty cascade reference captures");
    const auto baseDraws = session.gpu.GetFrameStats().drawCalls;
    if (!cascades(farOnly, 36))
        return Check(false, "outer cascade captures");
    const auto farDraws = session.gpu.GetFrameStats().drawCalls;
    if (!cascades(overhead, 0))
        return Check(false, "offscreen caster captures");
    std::printf("  cascade draws: outside %u outer %u overhead %u\n", baseDraws, farDraws,
                session.gpu.GetFrameStats().drawCalls);
    Check(farDraws == baseDraws + 1 && outside.rgba == farOnly.rgba,
          "a caster outside all inner crops only draws in the outer cascade");
    Check(At(overhead, .5f, .5f)[0] + 20 < At(outside, .5f, .5f)[0],
          "offscreen casters along the light axis still shadow near receivers");
    Check(session.gpu.GetCounters().validationErrors == 0,
          "virtual shadow pass reports no GPU validation errors");
}

void RadianceCascades() {
    std::printf("[radiance_cascades]\n");
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(128, 128, config, true);
    if (!session.ok)
        return Check(false, "session for radiance cascades");

    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(35), 1, .1, 50);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.shadows = false;
    settings.toneMapping = false;
    settings.environmentColor = {0, 0, 0};
    settings.sun.direction = {1, 0, 0};
    settings.sun.color = {1, 1, 1};
    settings.sun.intensity = 9;
    settings.radianceCascades.spacing = 2;
    Material3D receiver;
    receiver.alphaMode = MaterialAlphaMode::Opaque;
    Material3D red;
    red.alphaMode = MaterialAlphaMode::Opaque;
    red.albedoColor = {1, 0, 0, 1};
    const auto capture = [&](GpuFrameCapture& frame) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawCube({0, 0, -.1}, {3, 3, .2}, receiver);
            // The sun illuminates this red wall from the left. It lies outside the
            // camera frustum and beyond the nearest interval around the center probes.
            context.DrawCube({8, 0, 4}, {.2, 16, 16}, red);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };

    GpuFrameCapture baseline, withCascades;
    if (!capture(baseline))
        return Check(false, "radiance baseline captures");
    settings.radianceCascades.strength = 1;
    if (!capture(withCascades))
        return Check(false, "radiance cascades frame captures");
    const auto without = At(baseline, .5f, .5f);
    const auto with = At(withCascades, .5f, .5f);
    const auto stats = session.gpu.GetFrameStats();
    std::printf("  far-wall transfer RGB %d,%d,%d -> %d,%d,%d, cascade passes %u\n", without[0],
                without[1], without[2], with[0], with[1], with[2], stats.radianceCascadePasses);
    if (session.gpu.GetInfo().rayTracingCompute) {
        Check(stats.radianceCascadePasses == 1 && stats.computeDispatches == 4,
              "three interval dispatches and a probe irradiance projection");
        Check(with[0] > without[0] + 15 && with[0] > with[1] + 15,
              "a non-local interval transfers indirect radiance to the receiver");
    } else {
        Check(stats.radianceCascadePasses == 0 && without == with,
              "unsupported devices keep their raster lighting");
    }
    Check(session.gpu.GetCounters().validationErrors == 0,
          "radiance cascade resources and barriers validate");
}

void TemporalSilhouette() {
    Session session(320, 240, {}, true);
    if (!session.ok)
        return Check(false, "silhouette session");
    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(45), 4.0 / 3.0, .1, 50);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});

    Render3DSettings settings;
    settings.shadows = settings.imageBasedLighting = settings.toneMapping = false;
    settings.temporalAntialiasing = true;
    settings.environmentIntensity = 0;
    settings.sun.intensity = 0;
    Material3D white;
    white.alphaMode = MaterialAlphaMode::Opaque;
    white.emissive = {1, 1, 1};
    white.motionInstance = 702;
    const auto transform = Mat4::RotateZ(.34) * Mat4::Scale({1.7, .55, .03});
    double offset = 0;
    const auto capture = [&](GpuFrameCapture& out) {
        return CaptureFrame(session, out, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawMesh(Mat4::Translate({offset, 0, 0}) * transform, white);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };

    GpuFrameCapture prior;
    for (unsigned i = 0; i < 17; ++i)
        if (!capture(prior))
            return Check(false, "settled diagonal silhouette renders");
    size_t total = 0, worst = 0, gray = 0;
    for (unsigned i = 0; i < 8; ++i) {
        GpuFrameCapture next;
        if (!capture(next) || next.rgba.size() != prior.rgba.size())
            return Check(false, "successive silhouette captures use the same dimensions");
        size_t changed = 0;
        for (size_t j = 0; j < next.rgba.size(); j += 4) {
            changed += std::abs(int(next.rgba[j]) - int(prior.rgba[j])) > 30;
            gray += next.rgba[j] > 4 && next.rgba[j] < 250;
        }
        worst = std::max(worst, changed);
        total += changed;
        prior = std::move(next);
    }
    std::printf(
        "  diagonal silhouette, mean changes over 30: %.1f, worst: %zu, mean partial pixels %.1f\n",
        total / 8.0, worst, gray / 8.0);
    Check(gray > 400 && total <= 1024,
          "TAA resolves partial coverage and limits high-contrast silhouette changes");

    camera.SetPerspective(ToRadians(47), 4.0 / 3.0, .1, 50);
    Check(capture(prior) && session.gpu.GetFrameStats().temporalHistoryPasses == 1,
          "Small camera zoom retains valid history");
    camera.SetPerspective(ToRadians(115), 4.0 / 3.0, .1, 50);
    Check(capture(prior) && session.gpu.GetFrameStats().temporalHistoryPasses == 0,
          "A large projection jump discards temporal history on the cut frame");
    Check(capture(prior) && session.gpu.GetFrameStats().temporalHistoryPasses == 1,
          "Temporal history becomes available again on the next stable frame");
    camera.SetUp({.05, 1, 0});
    Check(capture(prior) && session.gpu.GetFrameStats().temporalHistoryPasses == 1,
          "a small camera roll keeps TAA history even at wide FOV");
    camera.SetUp({0, -1, 0});
    Check(capture(prior) && session.gpu.GetFrameStats().temporalHistoryPasses == 0,
          "an upside-down camera cut rejects TAA history with unchanged forward direction");
    Check(capture(prior) && session.gpu.GetFrameStats().temporalHistoryPasses == 1,
          "TAA recovers on the first stable upside-down frame");
    camera.SetUp({0, 1, 0});
    camera.SetPerspective(ToRadians(45), 4.0 / 3.0, .1, 50);
    Check(capture(prior) && capture(prior) && At(prior, .5f, .5f)[0] > 240,
          "Stationary foreground remains opaque away from its silhouette");
    offset = 1.45;
    Check(capture(prior) && At(prior, .5f, .5f)[0] < 8,
          "Moving foreground does not leave coverage at an exposed background pixel");
    Check(session.gpu.GetCounters().validationErrors == 0, "Silhouette resolve resources validate");
}

void TemporalDetails() {
    Session session(128, 128, {}, true);
    if (!session.ok)
        return Check(false, "temporal detail session");
    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(45), 1, .1, 50);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = settings.shadows = settings.toneMapping = false;
    settings.temporalAntialiasing = true;
    settings.environmentColor = {1, 1, 1};
    settings.sun.intensity = 0;
    const std::array<Vertex3D, 4> quad{{{{-.5, -.5, 0}, {0, 0, 1}, {0, 0}},
                                        {{.5, -.5, 0}, {0, 0, 1}, {1, 0}},
                                        {{.5, .5, 0}, {0, 0, 1}, {1, 1}},
                                        {{-.5, .5, 0}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D mesh;
    GpuTexture texture;
    std::array<uint8, 64 * 4> pixels;
    for (size_t x = 0; x < 64; ++x) {
        const auto gray = uint8(120 + 72 * std::sin(double(x) * 1.5707963268));
        pixels[4 * x] = pixels[4 * x + 1] = pixels[4 * x + 2] = gray;
        pixels[4 * x + 3] = 255;
    }
    if (!mesh.Upload(&session.gpu, quad, indices) ||
        !texture.Initialize(&session.gpu, 64, 1, pixels.data()))
        return Check(false, "temporal detail chart uploads");
    Material3D gray;
    gray.alphaMode = MaterialAlphaMode::Opaque;
    Material3D red = gray;
    red.albedoColor = {1, .003f, .003f, 1};
    red.motionInstance = 42;
    GpuFrameCapture capture;
    const auto draw = [&](double actorX) {
        return CaptureFrame(session, capture, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawMesh(mesh, Mat4::Scale({2.6, 2.6, 1}), gray, &texture);
            // The depth offset is smaller than the rejection epsilon. Motion identity
            // must separate the foreground and the newly visible chart.
            context.DrawMesh(mesh, Mat4::Translate({actorX, 0, .015}) * Mat4::Scale({.52, .65, 1}),
                             red);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    const auto contrast = [](const GpuFrameCapture& image) {
        double total = 0;
        for (unsigned y = 20; y < 40; ++y)
            for (unsigned x = 16; x < 111; ++x) {
                const size_t i = 4 * (y * image.width + x);
                total += std::abs(int(image.rgba[i]) - int(image.rgba[i + 4]));
            }
        return total / (95 * 20);
    };
    settings.temporalSharpness = 0;
    for (unsigned i = 0; i < 8; ++i)
        if (!draw(-.4))
            return Check(false, "unsharpened chart capture");
    const double baseline = contrast(capture);
    settings.temporalSharpness = 1;
    for (unsigned i = 0; i < 8; ++i)
        if (!draw(-.4))
            return Check(false, "sharpened chart capture");
    const double sharpened = contrast(capture);
    if (!draw(.4))
        return Check(false, "disocclusion capture");
    unsigned trail = 0;
    for (unsigned y = 54; y < 74; ++y)
        for (unsigned x = 37; x < 50; ++x) {
            const size_t i = 4 * (y * capture.width + x);
            trail += unsigned(std::abs(int(capture.rgba[i]) - int(capture.rgba[i + 1])));
        }
    std::printf("  chart contrast %.2f -> %.2f; revealed region mean chroma %.3f\n", baseline,
                sharpened, double(trail) / 260);
    Check(baseline > 1 && sharpened > baseline + .4 && sharpened < baseline * 1.6,
          "bounded temporal sharpening increases measured chart contrast");
    Check(trail <= 260 && session.gpu.GetFrameStats().temporalHistoryPasses == 1,
          "a newly exposed near-coplanar surface rejects the moving red silhouette");
    Check(session.gpu.GetCounters().validationErrors == 0, "temporal quality resources validate");
}

void ObjectMotion() {
    Session session(128, 128, {}, true);
    if (!session.ok)
        return Check(false, "session for object motion");
    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(45), 1, .1, 30);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = settings.shadows = settings.toneMapping = false;
    settings.temporalAntialiasing = true;
    settings.environmentColor = {1, 1, 1};
    settings.sun.intensity = 0;
    Material3D material;
    material.albedoColor = {1, .01f, .01f, 1};
    material.alphaMode = MaterialAlphaMode::Opaque;
    material.motionInstance = 17;
    Material3D backdrop;
    backdrop.albedoColor = {0, 0, 1, 1};
    backdrop.alphaMode = MaterialAlphaMode::Opaque;
    GpuFrameCapture capture;
    const auto draw = [&](double x) {
        return CaptureFrame(session, capture, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawCube({0, 0, -1}, {10, 10, .1}, backdrop);
            context.DrawCube({x, 0, 0}, {.5, .5, .5}, material);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    if (!draw(-.48) || !draw(.48))
        return Check(false, "rigid motion captures");
    const auto stats = session.gpu.GetFrameStats();
    const auto left = At(capture, .30f, .5f), right = At(capture, .70f, .5f);
    Check(stats.temporalHistoryPasses == 1 && stats.objectMotionDraws == 1,
          "TAA uses a persistent instance across a transform change");
    Check(left[0] < 10 && right[0] > right[1] + 60,
          "translated object occupies its new position and uncovers its old background");
    settings.temporalAntialiasing = false;
    if (!draw(.48))
        return Check(false, "sharp moving subject reference");
    const auto sharp = capture;
    settings.motionBlurShutter = 1.f;
    if (!draw(0) || !draw(.48))
        return Check(false, "independent shutter frames capture");
    if (capture.width != sharp.width || capture.height != sharp.height ||
        capture.rgba.size() != sharp.rgba.size())
        return Check(false, "rigid shutter reference dimensions match");
    unsigned mixed = 0;
    for (size_t i = 0; i < capture.rgba.size(); i += 4) {
        if (capture.rgba[i] > 25 && capture.rgba[i + 2] > 25 &&
            std::abs(int(capture.rgba[i]) - int(sharp.rgba[i])) > 15)
            ++mixed;
    }
    const auto fixed = At(capture, .2f, .2f), fixedReference = At(sharp, .2f, .2f);
    std::printf("  rigid blur mixed=%u, motion draws=%u, resolves=%u, fixed pixel %d/%d vs %d/%d\n",
                mixed, session.gpu.GetFrameStats().objectMotionDraws,
                session.gpu.GetFrameStats().temporalResolvePasses, fixed[0], fixed[2],
                fixedReference[0], fixedReference[2]);
    Check(
        session.gpu.GetFrameStats().temporalResolvePasses == 0 &&
            session.gpu.GetFrameStats().objectMotionDraws == 1 && mixed > 20 &&
            At(capture, .2f, .2f) == At(sharp, .2f, .2f),
        "standalone motion blur smears the moving silhouette while retaining the static backdrop");
    if (!draw(.48))
        return Check(false, "stationary shutter capture");
    if (capture.rgba.size() != sharp.rgba.size())
        return Check(false, "stationary reference dimensions match");
    unsigned changed = 0, maximumError = 0;
    for (size_t i = 0; i < capture.rgba.size(); ++i) {
        const unsigned error = unsigned(std::abs(int(capture.rgba[i]) - int(sharp.rgba[i])));
        maximumError = std::max(maximumError, error);
        changed += error != 0;
    }
    std::printf("  stationary reference error %u in %u channels\n", maximumError, changed);
    Check(capture.rgba == sharp.rgba, "stationary shutter frame returns to the sharp reference");
    // Keep the transform fixed while the upper vertices of a jointed strip move.
    // The first vertex moves too, rebasing the local stream, just as CPU skinning does.
    const std::array<Vertex3D, 6> bindPose{{{{-.24, .8, 0}, {0, 0, 1}, {}},
                                            {{.24, .8, 0}, {0, 0, 1}, {}},
                                            {{-.24, 0, 0}, {0, 0, 1}, {}},
                                            {{.24, 0, 0}, {0, 0, 1}, {}},
                                            {{-.24, -.8, 0}, {0, 0, 1}, {}},
                                            {{.24, -.8, 0}, {0, 0, 1}, {}}}};
    const std::array<uint32, 12> faces{0, 2, 1, 1, 2, 3, 2, 4, 3, 3, 4, 5};
    Mesh3D skin;
    if (!skin.Upload(&session.gpu, bindPose, faces))
        return Check(false, "pose stream fixture uploads");
    material.doubleSided = true;
    const auto pose = [&](double x) {
        auto v = bindPose;
        v[0].position.x += x;
        v[1].position.x += x;
        return skin.UpdateVertices(v);
    };
    const auto drawPose = [&] {
        return CaptureFrame(session, capture, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawCube({0, 0, -1}, {10, 10, .1}, backdrop);
            context.DrawMesh(skin, Mat4::Identity(), material);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    if (!drawPose() || !pose(-.45) || !pose(.48) || !drawPose())
        return Check(false, "deformed mesh captures");
    const auto moving = capture;
    const auto deformedDraws = session.gpu.GetFrameStats().deformedMotionDraws;
    if (!drawPose())
        return Check(false, "paused mesh captures");
    unsigned bentPixels = 0, staticPixels = 0;
    for (uint32 y = 16; y < capture.height - 16; ++y)
        for (uint32 x = 10; x < capture.width - 10; ++x) {
            const auto i = (size_t(y) * capture.width + x) * 4;
            if (std::abs(int(moving.rgba[i]) - int(capture.rgba[i])) > 8) {
                if (y < capture.height / 2 - 3)
                    ++bentPixels;
                if (y > capture.height / 2 + 3)
                    ++staticPixels;
            }
        }
    std::printf("  pose motion changes %u upper pixels and %u fixed lower pixels\n", bentPixels,
                staticPixels);
    Check(deformedDraws == 1 && bentPixels > 24 && staticPixels < 4,
          "previous submitted vertices blur the bent end and preserve the stationary end after two "
          "pose updates");
    ModelSubmesh rig;
    rig.skinned = true;
    rig.bones.resize(2);
    rig.indices.assign(faces.begin(), faces.end());
    rig.boundsMin = {-.24, -.8, 0};
    rig.boundsMax = {.24, .8, 0};
    for (size_t i = 0; i < bindPose.size(); ++i) {
        ModelVertex v;
        v.position = bindPose[i].position;
        v.normal = bindPose[i].normal;
        v.weights = {{i < 2 ? 1u : 0u, 1.f}};
        rig.vertices.push_back(v);
    }
    Mesh3D computed;
    if (!computed.UploadSkinned(&session.gpu, rig))
        return Check(false, "GPU two-bone fixture uploads");
    const auto drawBones = [&](double tip) {
        return CaptureFrame(session, capture, [&] {
            const std::array palette{Mat4{}, Mat4::Translate({tip, 0, 0})};
            if (!computed.UpdateSkin(palette, {-.24, -.8, 0}, {.24 + tip, .8, 0}) ||
                !session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawCube({0, 0, -1}, {10, 10, .1}, backdrop);
            context.DrawMesh(computed, Mat4::Identity(), material);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    if (!drawBones(0) || !drawBones(.48))
        return Check(false, "GPU two-bone shutter frames capture");
    unsigned skinErrors = 0;
    if (capture.rgba.size() != moving.rgba.size())
        return Check(false, "GPU and CPU pose sizes match");
    for (size_t i = 0; i < capture.rgba.size(); ++i)
        skinErrors += std::abs(int(capture.rgba[i]) - int(moving.rgba[i])) > 3;
    std::printf("  GPU vs CPU moving pose: %u differing channels, %u skin dispatches\n", skinErrors,
                session.gpu.GetFrameStats().skinningDispatches);
    Check(session.gpu.GetFrameStats().skinningDispatches == 1 &&
              session.gpu.GetFrameStats().deformedMotionDraws == 1 && skinErrors < 64,
          "GPU skinning and previous bone motion match the independently submitted CPU pose");
    const auto single = capture;
    auto badRig = rig;
    badRig.vertices.front().weights.front().bone = 2;
    Check(!computed.UploadSkinned(&session.gpu, badRig), "reject an out-of-range skin index");
    badRig.vertices.front().weights = {{0, -1}};
    Check(!computed.UploadSkinned(&session.gpu, badRig), "reject a negative skin weight");
    badRig.vertices.front().weights = {{0, std::numeric_limits<float>::infinity()}};
    Check(!computed.UploadSkinned(&session.gpu, badRig) && computed.IsValid(),
          "reject a non-finite weight without replacing the mesh");
    if (session.gpu.GetInfo().deviceType == "The Forge / Direct3D 12") {
        auto* module = SDL_LoadObject((std::string(SDL_GetBasePath()) + "LuxForge.dll").c_str());
        auto fail = module ? SDL_LoadFunction(module, "LuxForgeTestFailNextSkinBatch") : nullptr;
        Check(fail != nullptr, "skin batch preparation fault available");
        std::array<Mesh3D, 17> others;
        auto otherRig = rig;
        otherRig.bones.resize(3);
        otherRig.vertices.resize(65, rig.vertices.back());
        for (auto& mesh : others)
            if (!mesh.UploadSkinned(&session.gpu, otherRig))
                return Check(false, "different-sized skin batch members upload");
        const auto batch = [&](double tip, bool reject) {
            return CaptureFrame(session, capture, [&] {
                const std::array other{Mat4{}, Mat4::Translate({-tip, 0, 0}), Mat4{}};
                const std::array palette{Mat4{}, Mat4::Translate({tip, 0, 0})};
                if (reject && fail)
                    fail();
                if (computed.UpdateSkin({}, {}, {}) || computed.UpdateSkin(other, {}, {}) ||
                    !computed.UpdateSkin(palette, {-.24, -.8, 0}, {.24 + tip, .8, 0}) ||
                    computed.UpdateSkin(palette, {}, {}))
                    return false;
                for (auto& mesh : others)
                    if (!mesh.UpdateSkin(other, {-.24 - tip, -.8, 0}, {.24, .8, 0}))
                        return false;
                if (!session.gpu.Clear(0, 0, 0, 1))
                    return false;
                context.BeginScene(camera, SceneRenderView(settings, 1));
                context.DrawCube({0, 0, -1}, {10, 10, .1}, backdrop);
                context.DrawMesh(computed, Mat4::Identity(), material);
                context.EndScene();
                return context.GetLastAssetError().empty();
            });
        };
        Check(batch(0, false) && batch(.48, false) && capture.rgba == single.rgba &&
                  session.gpu.GetFrameStats().skinningDispatches == 2,
              "two batches retain the independently moving strip and its previous positions");
        const auto bytes = session.gpu.GetMemoryStats().allocationBytes;
        Check(batch(0, false) && batch(.48, true) && capture.rgba == single.rgba &&
                  session.gpu.GetFrameStats().skinningDispatches == 17,
              "preparation failure dispatches each affected skin exactly once");
        Check(batch(0, false) && batch(.48, false) && capture.rgba == single.rgba &&
                  session.gpu.GetFrameStats().skinningDispatches == 2 &&
                  session.gpu.GetMemoryStats().allocationBytes == bytes,
              "retry recovers batching without changing resources or motion");
        if (module)
            SDL_UnloadObject(module);
    }
    const auto sharedSkin = [&](double tip, bool instanced, bool split) {
        return CaptureFrame(session, capture, [&] {
            const std::array palette{Mat4{}, Mat4::Translate({tip, 0, 0})};
            if (!computed.UpdateSkin(palette, {-.24, -.8, 0}, {.24 + tip, .8, 0}) ||
                !session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            auto left = material;
            left.gpuInstancing = instanced;
            left.motionInstance = 91;
            auto right = left;
            right.motionInstance = 92;
            right.albedoColor = {.01f, 1, .01f, 1};
            if (split)
                right.roughness = .25f;
            context.DrawMesh(computed, Mat4::Translate({-.55 - tip * .5, 0, 0}), left);
            context.DrawMesh(computed, Mat4::Translate({.55, 0, 0}), right);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    if (!sharedSkin(0, false, false) || !sharedSkin(.25, false, false))
        return Check(false, "independent moving skin placements");
    const auto separate = capture;
    Check(sharedSkin(0, true, false) && sharedSkin(.25, true, false) &&
              capture.rgba == separate.rgba &&
              session.gpu.GetFrameStats().instancedDrawCalls == 2 &&
              session.gpu.GetFrameStats().skinningDispatches == 1,
          "one skin buffer instances color and motion with independent transforms and tints");
    Check(sharedSkin(0, true, true) && !session.gpu.GetFrameStats().instancedDrawCalls,
          "different surface parameters split shared skin draws");
    settings.motionBlurShutter = 0;
    settings.temporalAntialiasing = false;
    settings.dlss = true;
    Check(pose(-.25) && drawPose() && pose(.25) && drawPose() &&
              session.gpu.GetFrameStats().deformedMotionDraws == 1,
          "DLSS and its fallback retain previous deformed vertices without the TAA setting");
    Check(session.gpu.GetCounters().validationErrors == 0,
          "motion target and depth transitions validate");
}

void RestirLighting() {
    std::printf("[restir_lighting]\n");
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(128, 128, config, true);
    if (!session.ok)
        return Check(false, "session for ReSTIR lighting");

    constexpr std::array<Vertex3D, 4> quad{{{{-.5, -.5, 0}, {0, 0, 1}, {}},
                                            {{.5, -.5, 0}, {0, 0, 1}, {}},
                                            {{.5, .5, 0}, {0, 0, 1}, {}},
                                            {{-.5, .5, 0}, {0, 0, 1}, {}}}};
    constexpr std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D plane;
    if (!plane.Upload(&session.gpu, quad, indices))
        return Check(false, "ReSTIR fixture geometry uploads");

    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(35), 1, .1, 50);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.shadows = false;
    settings.toneMapping = false;
    settings.sun.intensity = 0;
    settings.environmentColor = {0, 0, 0};
    auto white = Material3D{};
    white.alphaMode = MaterialAlphaMode::Opaque;
    auto red = white;
    red.albedoColor = {1, .015f, .015f, 1};
    const auto capture = [&](GpuFrameCapture& frame, std::span<const PointLight> points,
                             auto&& draw) {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1, points));
            context.DrawMesh(plane, Mat4::Scale({4, 4, 1}), white);
            draw();
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };

    {
        Mesh3D tile;
        const std::array<float, 4> heights{2, 2, 2, 2};
        const auto upload = [&](float start, float end) {
            return tile.UploadTerrain(&session.gpu, quad, indices, heights, start, end);
        };
        Check(upload(4, 5) && !upload(5, 4) && !upload(-1, 2) &&
                  !tile.UploadTerrain(&session.gpu, quad, indices, {}, 1, 2) && tile.IsValid(),
              "terrain rejects invalid distance bands and retains its previous mesh");
        auto beacon = white;
        beacon.emissive = {1, 0, 0};
        auto drawTile = [&] { context.DrawMesh(tile, Mat4::Translate({0, 0, .1}), beacon); };
        GpuFrameCapture closeTile, farTile, restored;
        Check(capture(closeTile, {}, drawTile) && upload(1, 2) && capture(farTile, {}, drawTile) &&
                  upload(4, 5) && capture(restored, {}, drawTile) &&
                  At(closeTile, .5f, .5f)[0] > 200 && At(farTile, .5f, .5f)[0] < 5 &&
                  At(closeTile, .5f, .5f) == At(restored, .5f, .5f),
              "terrain vertex morph follows camera range and recovers after replacement");
    }
    if (session.gpu.GetInfo().rayTracing &&
        session.gpu.GetInfo().deviceType == "The Forge / Direct3D 12") {
        const auto wall = [&] {
            context.DrawMesh(plane, Mat4::Translate({0, 0, 4.5}) * Mat4::Scale({48, 48, 1}), red);
        };
        settings.environmentColor = {.35, .35, .35};
        settings.rayTracing.indirectDiffuse = true;
        settings.rayTracing.indirectStrength = 1.f;
        settings.rayTracing.denoiser = true;
        GpuFrameCapture filtered, empty, retry;
        if (!capture(filtered, {}, wall))
            return Check(false, "DXR filtered indirect captures");
        auto stats = session.gpu.GetFrameStats();
        const auto sample = At(filtered, .5f, .5f);
        std::printf("  DXR spatial GI %d,%d,%d passes %u\n", sample[0], sample[1], sample[2],
                    stats.rayDenoiserPasses);
        Check(stats.rayDenoiserPasses == 1 && stats.restirPasses == 0 &&
                  !stats.rayDiffuseResolvePasses && !stats.rayDiffuseHistoryPasses &&
                  sample[0] > sample[1] + 45,
              "DXR spatial GI keeps offscreen bounce without Vulkan reservoirs");
        settings.rayTracing.indirectDiffuse = false;
        Check(capture(empty, {}, wall) && session.gpu.GetFrameStats().rayDenoiserPasses == 0 &&
                  At(empty, .5f, .5f)[0] == At(empty, .5f, .5f)[1],
              "disabling DXR indirect restores neutral lighting");
        settings.rayTracing.indirectDiffuse = true;
        Check(capture(retry, {}, wall) && At(retry, .5f, .5f) == sample &&
                  session.gpu.GetFrameStats().rayDenoiserPasses == 1,
              "DXR spatial GI resumes deterministically");
        settings.rayTracing.indirectStrength = 0.f;
        Check(capture(retry, {}, wall) && session.gpu.GetFrameStats().rayDenoiserPasses == 0 &&
                  At(retry, .5f, .5f) == At(empty, .5f, .5f),
              "zero bounce strength does not dispatch the DXR filter");
        const auto halfWall = [&] {
            context.DrawMesh(plane, Mat4::Translate({24, 0, 4.5}) * Mat4::Scale({48, 48, 1}), red);
        };
        settings.rayTracing.indirectStrength = 1.f;
        if (!capture(filtered, {}, halfWall))
            return Check(false, "filtered half-wall GI captures");
        settings.rayTracing.denoiser = false;
        if (!capture(retry, {}, halfWall))
            return Check(false, "two-ray half-wall GI captures");
        const auto moments = [](const GpuFrameCapture& frame) {
            double sum = 0, sum2 = 0;
            for (int y = 32; y < 96; ++y)
                for (int x = 32; x < 96; ++x) {
                    const double green = At(frame, (x + .5f) / 128, (y + .5f) / 128)[1] / 255.;
                    const double linear = std::pow((green + .055) / 1.055, 2.4);
                    sum += linear;
                    sum2 += linear * linear;
                }
            const double mean = sum / 4096;
            return std::pair{mean, sum2 / 4096 - mean * mean};
        };
        const auto [rawMean, rawVariance] = moments(retry);
        const auto [mean, variance] = moments(filtered);
        std::printf("  DXR GI green mean %.5f -> %.5f variance %.6f -> %.6f\n", rawMean, mean,
                    rawVariance, variance);
        Check(rawVariance > .001 && variance < rawVariance * .8 && std::abs(rawMean - mean) < .015,
              "DXR quad reuse lowers variance while preserving indirect energy");
        settings.rayTracing.denoiser = true;
        settings.temporalAntialiasing = true;
        settings.temporalSharpness = 0;
        if (!capture(filtered, {}, halfWall))
            return Check(false, "temporal DXR first sample captures");
        const auto diffusePasses = [&](uint32 resolves, uint32 histories) {
            const auto frame = session.gpu.GetFrameStats();
            return frame.rayDiffuseResolvePasses == resolves &&
                   frame.rayDiffuseHistoryPasses == histories;
        };
        Check(diffusePasses(1, 0), "DXR starts with empty diffuse history");
        const auto [startMean, startVariance] = moments(filtered);
        for (int i = 0; i < 12; ++i)
            if (!capture(retry, {}, halfWall))
                return Check(false, "temporal DXR accumulation captures");
        const auto [endMean, endVariance] = moments(retry);
        std::printf("  DXR temporal GI mean %.5f -> %.5f variance %.6f -> %.6f\n", startMean,
                    endMean, startVariance, endVariance);
        Check(session.gpu.GetFrameStats().temporalHistoryPasses == 1 && diffusePasses(1, 1) &&
                  endVariance < startVariance * .3 && std::abs(endMean - startMean) < .035,
              "temporal DXR reuses distinct hemisphere samples");
        const auto foreground = [&] {
            context.DrawMesh(plane, Mat4::Translate({0, 0, 1}) * Mat4::Scale({4, 4, 1}), white);
        };
        for (int i = 0; i < 8; ++i)
            if (!capture(retry, {}, wall))
                return Check(false, "DXR red bounce history warms up");
        const auto prior = At(retry, .5f, .5f);
        if (!capture(retry, {}, foreground))
            return Check(false, "DXR new foreground captures");
        const auto neutral = At(retry, .5f, .5f);
        Check(diffusePasses(1, 1) && prior[0] > prior[1] + 40 &&
                  std::abs(int(neutral[0]) - int(neutral[1])) < 4,
              "a closer surface rejects the previous red bounce even with matching normals");
        const auto radius = settings.gtaoRadius;
        settings.gtaoRadius = .25f;
        Check(capture(retry, {}, foreground) && diffusePasses(1, 1) &&
                  session.gpu.GetFrameStats().rayDepthReusePasses == 1 &&
                  Near(At(retry, .5f, .5f)[0], neutral[0]),
              "reusing opaque screen depth preserves the visible foreground");
        settings.gtaoRadius = radius;
        settings.sun.intensity = 1;
        Check(capture(retry, {}, halfWall) && diffusePasses(1, 0) && capture(retry, {}, halfWall) &&
                  diffusePasses(1, 1),
              "sunlight changes invalidate diffuse lighting without a camera cut");
        settings.sun.intensity = 0;
        if (!capture(retry, {}, halfWall))
            return Check(false, "DXR restores the original sunlight");
        {
            const auto ambient = settings.environmentColor;
            settings.environmentColor = {};
            std::array lamps{PointLight{
                .position = {0, 0, 3.75}, .color = {1, 0, 0}, .intensity = 24.f, .radius = 3.5f}};
            for (int i = 0; i < 8; ++i)
                if (!capture(retry, lamps, wall))
                    return Check(false, "DXR indirect lamp warms up");
            const auto redMean = [](const GpuFrameCapture& image) {
                double sum = 0;
                for (int y = 32; y < 96; ++y)
                    for (int x = 32; x < 96; ++x)
                        sum += At(image, (x + .5f) / 128, (y + .5f) / 128)[0];
                return sum / 4096;
            };
            const double lit = redMean(retry);
            lamps[0].intensity = 0.f;
            if (!capture(retry, lamps, wall))
                return Check(false, "DXR disabled lamp captures");
            const double dark = redMean(retry);
            std::printf("  DXR indirect lamp red %.2f -> %.2f\n", lit, dark);
            Check(lit > 25 && dark < 2 && diffusePasses(1, 0),
                  "extinguishing an indirect lamp removes its bounce immediately");
            lamps[0].intensity = 24.f;
            Check(capture(retry, lamps, wall) && diffusePasses(1, 0) && redMean(retry) > 25 &&
                      capture(retry, lamps, wall) && diffusePasses(1, 1),
                  "a restored lamp starts a fresh diffuse history");
            camera.SetPosition({.075, 0, 3});
            camera.SetTarget({.075, 0, 0});
            Check(capture(retry, lamps, wall) && diffusePasses(1, 1),
                  "moving the camera alone retains world-space point lights");
            lamps[0].position.x += .01;
            lamps[0].intensity = 23.f;
            Check(capture(retry, lamps, wall) && diffusePasses(1, 1),
                  "small lamp changes keep the accumulated samples");
            lamps[0].color = {0, 1, 0};
            Check(capture(retry, lamps, wall) && diffusePasses(1, 0),
                  "switching lamp color clears the previous bounce");
            lamps[0].radius = 6.f;
            Check(capture(retry, lamps, wall) && diffusePasses(1, 0) &&
                      capture(retry, lamps, wall) && diffusePasses(1, 1),
                  "a changed lamp radius resets then resumes accumulation");
            lamps[0].position.x += 4;
            Check(capture(retry, lamps, wall) && diffusePasses(1, 0) &&
                      capture(retry, lamps, wall) && diffusePasses(1, 1),
                  "a relocated lamp rejects stale lighting for one frame");
            lamps[0].castsShadow = true;
            Check(capture(retry, lamps, wall) && diffusePasses(1, 0) && capture(retry, {}, wall) &&
                      diffusePasses(1, 0),
                  "shadow changes and lamp removal invalidate diffuse history");
            camera.SetPosition({0, 0, 3});
            camera.SetTarget({0, 0, 0});
            settings.environmentColor = ambient;
            if (!capture(retry, {}, halfWall))
                return Check(false, "DXR restores ambient light after point lights");
        }
        settings.rayTracing.indirectStrength = .5f;
        Check(capture(retry, {}, halfWall) && diffusePasses(1, 0) && capture(retry, {}, halfWall) &&
                  diffusePasses(1, 1),
              "strength changes invalidate diffuse history for one frame");
        camera.SetPosition({40, 0, 3});
        camera.SetTarget({40, 0, 0});
        const auto shifted = [&] {
            context.DrawMesh(plane, Mat4::Translate({40, 0, 0}) * Mat4::Scale({4, 4, 1}), white);
        };
        Check(capture(retry, {}, shifted) && diffusePasses(1, 0) && capture(retry, {}, shifted) &&
                  diffusePasses(1, 1),
              "camera cuts start new diffuse history and recover");
        camera.SetPosition({0, 0, 3});
        camera.SetTarget({0, 0, 0});
        settings.rayTracing.indirectStrength = 1.f;
        settings.rayTracing.denoiser = false;
        Check(capture(retry, {}, halfWall) && diffusePasses(0, 0),
              "two-ray diffuse bypasses the temporal filter");
        settings.rayTracing.denoiser = true;
        Check(capture(retry, {}, halfWall) && diffusePasses(1, 0),
              "restoring the filter does not reuse stale two-ray lighting");
        settings.rayTracing.indirectDiffuse = false;
        Check(capture(empty, {}, halfWall) && !session.gpu.GetFrameStats().temporalHistoryPasses &&
                  diffusePasses(0, 0),
              "disabling GI clears temporal color history");
        settings.rayTracing.indirectDiffuse = true;
        Check(capture(filtered, {}, halfWall) &&
                  !session.gpu.GetFrameStats().temporalHistoryPasses && diffusePasses(1, 0) &&
                  capture(retry, {}, halfWall) && diffusePasses(1, 1) &&
                  session.gpu.GetFrameStats().temporalHistoryPasses,
              "reenabling GI starts clean then accumulates");
        settings.temporalAntialiasing = false;
        settings.rayTracing = {};
        settings.environmentColor = {};
    }

    // Equal proposal targets make the unoccluded sum exact for every seeded reservoir.
    const std::array lights{PointLight{.position = {3, 0, 2}, .intensity = 1.5f, .radius = 10.f},
                            PointLight{.position = {3, 0, 2}, .intensity = 1.5f, .radius = 10.f}};
    const auto blocker = [&] {
        context.DrawMesh(plane, Mat4::Translate({1.5, 0, 1}) * Mat4::Scale({.55, .55, 1}), white);
    };
    GpuFrameCapture baseline, restirDI;
    if (!capture(baseline, lights, blocker))
        return Check(false, "baseline point-lit frame captures");
    settings.rayTracing.restirDirect = true;
    settings.rayTracing.temporalRestir = false;
    if (!capture(restirDI, lights, blocker))
        return Check(false, "ReSTIR DI frame captures");
    const auto reference = At(baseline, .5f, .5f);
    const auto blocked = At(restirDI, .5f, .5f);
    auto stats = session.gpu.GetFrameStats();
    std::printf("  ReSTIR DI point shadow %d -> %d, passes %u\n", reference[0], blocked[0],
                stats.restirPasses);
    if (!session.gpu.GetInfo().rayTracingCompute) {
        Check(stats.restirPasses == 0 && reference == blocked,
              "ReSTIR preserves raster output without ray query support");
        return;
    }
    Check(stats.restirPasses == 1 && stats.computeDispatches >= 2,
          "ReSTIR DI submits the candidate and spatial reuse dispatches");
    Check(reference[0] > blocked[0] + 40, "ReSTIR DI samples point-light visibility through TLAS");
    GpuFrameCapture unblocked;
    if (!capture(unblocked, lights, [] {}))
        return Check(false, "unoccluded ReSTIR point-light frame captures");
    Check(std::abs(int(reference[0]) - int(At(unblocked, .5f, .5f)[0])) <= 3,
          "weighted reservoirs recover the sum of unoccluded point lights");

    const auto redWall = [&] {
        // Behind the camera, this wall contributes through indirect transport only.
        context.DrawMesh(plane, Mat4::Translate({0, 0, 4.5}) * Mat4::Scale({24, 24, 1}), red);
    };
    settings.environmentColor = {.25, .25, .25};
    settings.rayTracing.restirDirect = false;
    GpuFrameCapture neutral, bounce;
    if (!capture(neutral, {}, redWall))
        return Check(false, "baseline indirect frame captures");
    settings.rayTracing.restirIndirect = true;
    if (!capture(bounce, {}, redWall))
        return Check(false, "ReSTIR GI frame captures");
    const auto original = At(neutral, .5f, .5f);
    const auto indirect = At(bounce, .5f, .5f);
    stats = session.gpu.GetFrameStats();
    std::printf("  ReSTIR GI bounce %d,%d,%d -> %d,%d,%d, passes %u\n", original[0], original[1],
                original[2], indirect[0], indirect[1], indirect[2], stats.restirPasses);
    Check(stats.restirPasses == 1 && indirect[0] > indirect[1] + 50,
          "ReSTIR GI transfers off-screen secondary diffuse radiance");
    settings.rayTracing.temporalRestir = true;
    settings.rayTracing.denoiser = true;
    settings.rayTracing.reflections = true;
    GpuFrameCapture filtered;
    if (!capture(filtered, {}, redWall) || !capture(filtered, {}, redWall))
        return Check(false, "temporal denoised indirect frames capture");
    stats = session.gpu.GetFrameStats();
    const auto denoised = At(filtered, .5f, .5f);
    Check(stats.rayDenoiserPasses == 1 && stats.computeDispatches >= 4 &&
              stats.temporalRestirPasses == 1 && denoised[0] > denoised[1] + 45,
          "reprojected reservoirs and denoised GI retain offscreen color without TAA");
    camera.SetUp({1, 0, 0});
    Check(capture(filtered, {}, redWall) && session.gpu.GetFrameStats().temporalRestirPasses == 0 &&
              capture(filtered, {}, redWall) &&
              session.gpu.GetFrameStats().temporalRestirPasses == 1,
          "a camera roll cut resets reservoirs for just the cut frame");
    camera.SetUp({0, 1, 0});
    if (!capture(filtered, {}, redWall) || !capture(filtered, {}, redWall))
        return Check(false, "reservoirs stabilize again before the translation cut");
    camera.SetPosition({30, 0, 3});
    camera.SetTarget({30, 0, 0});
    if (!capture(filtered, {}, redWall))
        return Check(false, "camera cut with ray denoising captures");
    Check(session.gpu.GetFrameStats().temporalRestirPasses == 0 && At(filtered, .5f, .5f)[0] < 10,
          "camera cut discards prior reservoirs and indirect radiance");
    Check(session.gpu.GetCounters().validationErrors == 0,
          "ReSTIR reservoir and lighting buffer barriers validate");
}

// A tilted camera sees both a red post and its reflection in the foreground receiver.
// Keep odd target extents to exercise partial cells at both levels of the depth hierarchy.
void ScreenLighting() {
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(193, 145, config, true);
    if (!session.ok)
        return Check(false, "session for raster screen lighting");
    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(48), 193.f / 145.f, .1, 60);
    camera.SetPosition({2.5, 2.3, 5.5});
    camera.SetTarget({0, .35, 0});
    Render3DSettings settings;
    settings.shadows = settings.imageBasedLighting = settings.toneMapping = false;
    settings.environmentColor = {.4, .4, .4};
    settings.sun.direction = {.9, -1, -.6};
    settings.sun.intensity = 1.7f;
    Material3D floor, post;
    floor.albedoColor = {.55f, .55f, .55f, 1.f};
    floor.roughness = .15f;
    post.albedoColor = {.9f, .08f, .03f, 1.f};
    post.roughness = .85f;
    const auto capture = [&](GpuFrameCapture& result) {
        return CaptureFrame(session, result, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawCube({0, -.1, 0}, {10, .2, 10}, floor);
            context.DrawCube({0, 1, 0}, {1, 2, 1}, post);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    GpuFrameCapture baseline, variant;
    if (!capture(baseline))
        return Check(false, "reference receiver captures");
    const auto compare = [&](const char* label, auto matches) {
        if (!capture(variant) || baseline.rgba.size() != variant.rgba.size())
            return Check(false, "screen-lighting variant captures");
        size_t pixels = 0;
        for (size_t i = 0; i < baseline.rgba.size(); i += 4)
            pixels += matches(&baseline.rgba[i], &variant.rgba[i]) ? 1 : 0;
        std::printf("  %s: %zu affected pixels\n", label, pixels);
        Check(pixels > 12, label);
    };
    const auto darker = [](const uint8* a, const uint8* b) { return b[0] + 3 < a[0]; };
    settings.gtaoRadius = 1.3f;
    compare("GTAO occludes indirect light", darker);
    settings.gtaoRadius = 0;
    settings.contactShadowDistance = 1.5f;
    compare("screen contacts shadow the receiver", darker);
    settings.contactShadowDistance = 0;
    settings.shadows = true;
    settings.shadowRange = 8;
    settings.shadowResolution = 1024;
    if (!capture(baseline))
        return Check(false, "fixed PCF reference captures");
    settings.shadowLightAngularRadius = .13f;
    compare("PCSS produces variable penumbrae",
            [](const uint8* a, const uint8* b) { return std::abs(int(a[0]) - int(b[0])) > 3; });
    settings.shadowLightAngularRadius = .00465f;
    settings.shadowRange = 30.f;
    settings.shadows = false;
    if (!capture(baseline))
        return Check(false, "unshadowed cascade reference captures");
    settings.shadows = settings.cascadedShadows = true;
    compare("four practical splits shadow the post and ground", darker);
    settings.virtualShadows = true;
    compare("virtual far cascade and near tiles shadow the same scene", darker);
    settings.virtualShadows = settings.cascadedShadows = false;
    settings.shadows = false;
    settings.shadowLightAngularRadius = 0;
    floor.metallic = 1.f;
    if (!capture(baseline))
        return Check(false, "metal receiver reference captures");
    settings.hierarchicalReflections = true;
    compare("Hi-Z SSR reflects the red post onto metal",
            [](const uint8* a, const uint8* b) { return b[0] > a[0] + 6 && b[0] > b[1] + 6; });
    settings.postDebugView = PostDebugView::BaseColor;
    GpuFrameCapture baseColor, faceNormals, confidence;
    if (!capture(baseColor))
        return Check(false, "material color diagnostic captures");
    settings.postDebugView = PostDebugView::GeometricNormal;
    if (!capture(faceNormals))
        return Check(false, "triangle normal diagnostic captures");
    settings.postDebugView = PostDebugView::SsrConfidence;
    if (!capture(confidence))
        return Check(false, "SSR hit confidence captures");
    size_t redPost = 0, upwardFaces = 0, validHits = 0;
    for (size_t i = 0; i < baseColor.rgba.size(); i += 4) {
        redPost += baseColor.rgba[i] > baseColor.rgba[i + 1] + 65;
        upwardFaces += faceNormals.rgba[i + 1] > faceNormals.rgba[i] + 45;
        validHits += confidence.rgba[i] > 12 &&
                     std::abs(int(confidence.rgba[i]) - int(confidence.rgba[i + 1])) < 3;
    }
    Check(redPost > 100 && upwardFaces > 100 && validHits > 12,
          "diagnostics expose authored color, upward triangles and accepted SSR hits");
    Check(session.gpu.GetCounters().validationErrors == 0,
          "screen-lighting image transitions validate");
}

void LargeMipTexture() {
    Session session(96, 96);
    if (!session.ok)
        return Check(false, "8K mip session initializes");
    constexpr uint32 size = 8192;
    if (session.gpu.GetInfo().maxTextureSize < size) {
        std::printf("[large mip texture] adapter does not support 8192px textures\n");
        return;
    }
    constexpr uint64 expectedBytes = 357913940;
    const auto baseline = session.gpu.GetMemoryStats();
    GpuTexture texture;
    TextureSampling sampling;
    sampling.mipmaps = true;
    if (!texture.Initialize(&session.gpu, size, size, nullptr, TextureFilter::Linear,
                            TextureColorSpace::Srgb, sampling))
        return Check(false, "8K texture uploads with mipmaps enabled");
    const auto allocated = session.gpu.GetMemoryStats();
    Check(texture.GetWidth() == size && texture.GetHeight() == size &&
              texture.GetMipCount() == 14 && texture.GetStorageBytes() == expectedBytes &&
              allocated.allocationBytes - baseline.allocationBytes == expectedBytes &&
              allocated.liveTextures == baseline.liveTextures + 1,
          "GPU accounts for all 14 mip levels of the 8K texture");
    texture.Release();
    Check(session.gpu.WaitIdle() &&
              session.gpu.GetMemoryStats().allocationBytes == baseline.allocationBytes,
          "8K mip texture storage is reclaimed");
}

} // namespace ForgeTests
