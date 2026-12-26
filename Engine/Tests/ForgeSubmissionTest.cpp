#include "ForgeTestSupport.hpp"

namespace ForgeTests {

void GpuVisibility() {
    GpuDeviceConfig config;
    config.vsync = false;
    config.framesInFlight = 1;
    Session session(192, 192, config, true);
    if (!session.ok)
        return Check(false, "GPU visibility session");
    const bool supported = session.gpu.GetInfo().deviceType == "The Forge / Direct3D 12";
    const std::array<Vec3, 4> quad{{{-.5, -.5, 0}, {.5, -.5, 0}, {.5, .5, 0}, {-.5, .5, 0}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D mesh;
    if (!mesh.Upload(&session.gpu, quad, indices))
        return Check(false, "GPU visibility mesh");
    Renderer3D::Context context(&session.gpu);
    Render3DSettings settings;
    settings.imageBasedLighting = settings.shadows = false;
    settings.sun.intensity = 0;
    settings.environmentColor = {1, 1, 1};
    constexpr double origin = 1e12;
    PerspectiveCamera camera(ToRadians(60), 1, .1, 100);
    camera.SetPosition({origin, 0, 4});
    camera.SetTarget({origin, 0, 0});
    const auto render = [&](bool enabled, int pattern, GpuFrameCapture& capture) {
        settings.gpuFrustumCulling = enabled;
        return CaptureFrame(session, capture, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            Material3D m;
            m.gpuInstancing = true;
            m.alphaMode = MaterialAlphaMode::Opaque;
            const int count = pattern == 3 ? 16385 : 513;
            for (int i = 0; i < count; ++i) {
                const bool hidden =
                    pattern == 2 || (pattern == 1 && i % 3 == 0) || (pattern == 3 && i < count - 1);
                const Vec3 pos{origin + (i % 23 - 11) * .17 + (hidden ? 40 : 0),
                               (i / 23 - 11) * .17, 0};
                m.motionInstance = i + 1;
                m.albedoColor = {float(i % 5) / 4, float(i % 7) / 6, 1, 1};
                const auto location = pattern == 3 && !hidden ? Vec3{origin, 0, 0} : pos;
                context.DrawMesh(mesh, Mat4::Translate(location) * Mat4::Scale({.14, .14, .14}), m);
            }
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    GpuFrameCapture reference, result;
    for (int pattern : {0, 1, 2, 1}) {
        Check(render(false, pattern, reference) && render(true, pattern, result) &&
                  result.rgba == reference.rgba,
              "CPU and GPU preserve per-object pixels including a hidden run leader");
        const auto first = session.gpu.GetFrameStats();
        Check((first.computeDispatches != 0) == supported,
              "GPU frustum compaction dispatches even with zero survivors");
        Check(first.indirectDrawCalls == (supported ? 1u : 0u) &&
                  first.cullingCandidates == (supported ? 513u : 0u),
              "one GPU-written indexed command for a multi-tile run");
        Check(render(true, pattern, result) && result.rgba == reference.rgba,
              "reusing a slot resets the compacted list");
        const auto completed = session.gpu.GetFrameStats();
        const uint32 expected = pattern == 0 ? 513 : pattern == 1 ? 342 : 0;
        std::printf("  expected %u, GPU %u/%u, indirect %u\n", expected,
                    completed.completedVisibleInstances, completed.completedCullingCandidates,
                    completed.indirectDrawCalls);
        Check(!supported || (completed.completedCullingCandidates == 513 &&
                             completed.completedVisibleInstances == expected),
              "completed indexed argument count matches the CPU set");
    }
    if (supported) {
        auto* module = SDL_LoadObject((std::string(SDL_GetBasePath()) + "LuxForge.dll").c_str());
        auto fail = module ? SDL_LoadFunction(module, "LuxForgeTestFailNextVisibility") : nullptr;
        Check(fail != nullptr, "visibility preparation fault available");
        if (fail) {
            const auto bytes = session.gpu.GetMemoryStats().allocationBytes;
            fail();
            Check(render(true, 1, result) && result.rgba == reference.rgba &&
                      !session.gpu.GetFrameStats().indirectDrawCalls &&
                      session.gpu.GetMemoryStats().allocationBytes == bytes,
                  "failed preparation uses CPU visibility without changing the frame or buffers");
            Check(render(true, 1, result) && result.rgba == reference.rgba &&
                      session.gpu.GetFrameStats().indirectDrawCalls == 1 &&
                      session.gpu.GetMemoryStats().allocationBytes == bytes,
                  "retry reuses resources and emits a single command");
        }
        if (module)
            SDL_UnloadObject(module);
    }
    Check(render(false, 3, reference) && render(true, 3, result) &&
              !session.gpu.GetFrameStats().indirectDrawCalls && result.rgba == reference.rgba &&
              At(result, .5f, .5f)[2] > 128,
          "over-budget input falls back before hidden records displace the last visible mesh");
    camera.SetTarget({origin, 0, 8});
    Check(render(true, 0, result) && render(true, 0, result) &&
              !session.gpu.GetFrameStats().completedVisibleInstances,
          "turning away removes objects behind the eye");
    camera.SetTarget({origin, 0, 0});
    camera.SetPerspective(ToRadians(38), 1.25, .1, 100);
    Check(session.window.SetSize(240, 192) && render(false, 0, reference) &&
              render(true, 0, result) && result.rgba == reference.rgba,
          "reappearing objects match after a rotation, resize and field-of-view change");
    settings.shadows = true;
    settings.shadowRange = 10;
    settings.sun.direction = {0, 0, -1};
    Check(render(false, 1, reference) && render(true, 1, result) && result.rgba == reference.rgba &&
              (!supported || (session.gpu.GetFrameStats().drawCalls == 3 &&
                              session.gpu.GetFrameStats().indirectDrawCalls == 2)),
          "alternating light visibility must not fragment shadow submissions");
    settings.temporalAntialiasing = true;
    Check(render(true, 1, result) && render(true, 1, result) &&
              (!supported || session.gpu.GetFrameStats().indirectDrawCalls == 3) &&
              session.gpu.GetFrameStats().temporalHistoryPasses == 1,
          "color and motion share compacted indices while shadows remain independent");
    Check(!session.gpu.GetCounters().validationErrors, "visibility validates");
}

void SceneSubmission() {
    std::printf("[scene_submission]\n");
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(192, 192, config, true);
    if (!session.ok)
        return Check(false, "session for repeated scene submission");

    const std::array<Vertex3D, 4> quad{{{{-.5f, -.5f, 0}, {0, 0, 1}, {0, 0}},
                                        {{.5f, -.5f, 0}, {0, 0, 1}, {1, 0}},
                                        {{.5f, .5f, 0}, {0, 0, 1}, {1, 1}},
                                        {{-.5f, .5f, 0}, {0, 0, 1}, {0, 1}}}};
    const std::array<uint32, 6> indices{0, 1, 2, 0, 2, 3};
    Mesh3D mesh;
    const std::array<uint8, 4> red{255, 0, 0, 255}, green{0, 255, 0, 255};
    GpuTexture redMap, greenMap;
    if (!mesh.Upload(&session.gpu, quad, indices) ||
        !redMap.Initialize(&session.gpu, 1, 1, red.data()) ||
        !greenMap.Initialize(&session.gpu, 1, 1, green.data()))
        return Check(false, "repeated scene mesh and textures upload");

    Renderer3D::Context context(&session.gpu);
    Render3DSettings settings;
    settings.imageBasedLighting = false;
    settings.shadowResolution = 1024;
    settings.sun.direction = {0, 0, -1};
    settings.sun.intensity = 0;
    PerspectiveCamera camera(ToRadians(60), 1, .1f, 100);
    camera.SetPosition({0, 0, 8});

    constexpr uint32 drawCount = 128;
    const auto render = [&](bool grouped, GpuFrameCapture& capture, bool instanced = false,
                            bool mixedShadows = false) {
        return CaptureFrame(session, capture, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            for (uint32 i = 0; i < drawCount; ++i) {
                const uint32 index = grouped ? (i % 64) * 2 + i / 64 : i;
                const auto position = Vec3{(static_cast<int>(index % 16) - 7.5) * .4,
                                           (static_cast<int>(index / 16) - 3.5) * .4, 0};
                Material3D material;
                material.gpuInstancing = instanced;
                if (mixedShadows && i >= drawCount / 4)
                    material.alphaMode = MaterialAlphaMode::Opaque;
                material.motionInstance = index + 1;
                context.DrawMesh(mesh, Mat4::Translate(position) * Mat4::Scale({.32, .32, .32}),
                                 material, index % 2 == 0 ? &redMap : &greenMap);
            }
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };

    GpuFrameCapture interleaved, grouped;
    if (!render(false, interleaved))
        return Check(false, "interleaved material submission renders");
    const auto before = session.gpu.GetFrameStats();
    if (!render(true, grouped))
        return Check(false, "grouped material submission renders");
    const auto after = session.gpu.GetFrameStats();
    uint32 redPixels = 0, greenPixels = 0;
    for (size_t i = 0; i < grouped.rgba.size(); i += 4) {
        redPixels += grouped.rgba[i] > 64 && grouped.rgba[i + 1] == 0;
        greenPixels += grouped.rgba[i + 1] > 64 && grouped.rgba[i] == 0;
    }
    std::printf("  %u indexed scene draws across two passes, pipeline binds=%u, "
                "descriptor binds interleaved=%u grouped=%u\n",
                2 * drawCount, after.pipelineBinds, before.descriptorBinds, after.descriptorBinds);
    Check(grouped.rgba == interleaved.rgba && redPixels > 100 && greenPixels > 100,
          "reusing material sets retains geometry and both base-color textures");
    Check(before.drawCalls == 2 * drawCount + 1 && after.drawCalls == before.drawCalls,
          "reusing state retains every shadow and HDR submission");
    Check(before.pipelineBinds == 3 && after.pipelineBinds == 3,
          "the shadow, HDR and tone passes each bind one pipeline");
    Check(before.descriptorBinds == 4 * drawCount + 4 && after.descriptorBinds == 2 * drawCount + 8,
          "a material run only binds its shared texture descriptors once per pass");
    Check(session.gpu.GetCounters().validationErrors == 0,
          "reusing draw state creates no GPU validation errors");
    GpuFrameCapture mixed;
    if (!render(false, mixed, false, true))
        return Check(false, "mixed opaque and masked casters render");
    const auto mixedStats = session.gpu.GetFrameStats();
    Check(mixed.rgba == interleaved.rgba && mixedStats.drawCalls == before.drawCalls &&
              mixedStats.descriptorBinds + drawCount / 2 <= before.descriptorBinds,
          "opaque shadow casters skip texture bindings even when a masked caster is present");
    GpuFrameCapture batched;
    settings.gpuFrustumCulling = true;
    if (!render(true, batched, true))
        return Check(false, "instanced scene captures");
    const auto batchStats = session.gpu.GetFrameStats();
    std::printf("  Instancing draws %u -> %u, batches %u, instances %u\n", after.drawCalls,
                batchStats.drawCalls, batchStats.instancedDrawCalls, batchStats.instancedObjects);
    Check(batched.rgba == grouped.rgba && batchStats.drawCalls == 5 &&
              batchStats.instancedDrawCalls == 4 && batchStats.instancedObjects == 256,
          "two texture runs instance in both HDR and shadow passes without changing pixels");
    Check(render(false, batched, true) && batched.rgba == grouped.rgba &&
              !session.gpu.GetFrameStats().instancedDrawCalls,
          "interleaved textures preserve submission order");
    settings.temporalAntialiasing = true;
    Check(render(true, batched, true) && render(true, batched, true) &&
              session.gpu.GetFrameStats().objectMotionDraws == 2 &&
              session.gpu.GetFrameStats().instancedDrawCalls == 6 &&
              session.gpu.GetFrameStats().temporalHistoryPasses == 1,
          "instanced motion retains per-object history");
    settings.temporalAntialiasing = false;

    settings.shadows = false;
    settings.environmentColor = {1, 1, 1};
    camera.SetPosition({0, 0, 3});
    const auto pair = [&](bool instanced, bool mirror, bool blend, bool split, double offset,
                          GpuFrameCapture& pixels) {
        camera.SetPosition({offset, 0, 3});
        camera.SetTarget({offset, 0, 0});
        return CaptureFrame(session, pixels, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            Material3D object;
            object.gpuInstancing = instanced;
            object.alphaMode = blend ? MaterialAlphaMode::Blend : MaterialAlphaMode::Opaque;
            object.albedoColor = {1, 0, 0, 1};
            context.DrawMesh(mesh, Mat4::Translate({offset - .75, 0, 0}), object);
            object.albedoColor = {0, 1, 0, 1};
            if (split)
                object.roughness = .75f;
            context.DrawMesh(mesh,
                             Mat4::Translate({offset + .75, 0, 0}) *
                                 Mat4::Scale({mirror ? -1. : 1., 1, 1}),
                             object);
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    GpuFrameCapture reference;
    Check(pair(false, false, false, false, 0, reference) &&
              pair(true, false, false, false, 1e12, batched) &&
              session.gpu.GetFrameStats().instancedDrawCalls == 1 &&
              batched.rgba == reference.rgba && At(batched, .28f, .5f)[0] > 128 &&
              At(batched, .72f, .5f)[1] > 128,
          "instance tint and transforms remain distinct after rebasing");
    Check(pair(true, true, false, false, 0, batched) &&
              !session.gpu.GetFrameStats().instancedDrawCalls &&
              pair(true, false, true, false, 0, batched) &&
              !session.gpu.GetFrameStats().instancedDrawCalls &&
              pair(true, false, false, true, 0, batched) &&
              !session.gpu.GetFrameStats().instancedDrawCalls,
          "mirrors, blending and mismatched materials split instance runs");
    Check(pair(true, false, false, false, 0, batched) && batched.rgba == reference.rgba &&
              session.gpu.GetFrameStats().instancedDrawCalls == 1 &&
              session.gpu.GetCounters().validationErrors == 0,
          "compatible draws batch again after fallback");
    const auto transitions = [&](bool instanced, GpuFrameCapture& pixels) {
        return CaptureFrame(session, pixels, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            Material3D m;
            m.alphaMode = MaterialAlphaMode::Opaque;
            m.gpuInstancing = instanced;
            m.windAmplitude = .1f;
            constexpr std::array weights{0.f, .33f, -.6f, .83f, -.25f, 1.f};
            for (size_t i = 0; i < weights.size(); ++i) {
                m.motionInstance = i + 1;
                m.lodTransition = weights[i];
                const double x = (double(i) - 2.5) * .51;
                context.DrawMesh(mesh, Mat4::Translate({x, 0, 0}) * Mat4::Scale({.45, 1, 1}), m);
            }
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    settings.shadows = true;
    for (bool cull : {false, true}) {
        settings.gpuFrustumCulling = cull;
        for (auto debug : {PostDebugView::Off, PostDebugView::VegetationLod}) {
            settings.postDebugView = debug;
            Check(transitions(false, reference) && transitions(true, batched) &&
                      batched.rgba == reference.rgba,
                  "per-instance LOD coverage and debug weights match separate draws");
            const auto runs = session.gpu.GetFrameStats();
            std::printf("  LOD culling=%d draws=%u instances=%u\n", int(cull), runs.drawCalls,
                        runs.instancedObjects);
            Check(runs.instancedDrawCalls == 2 && runs.instancedObjects == 12,
                  "mixed signed LOD weights form one color and one shadow run");
        }
    }
    settings.postDebugView = PostDebugView::Off;
    settings.temporalAntialiasing = true;
    Check(transitions(true, batched) && transitions(true, batched) &&
              session.gpu.GetFrameStats().objectMotionDraws == 1 &&
              session.gpu.GetFrameStats().instancedDrawCalls == 3 &&
              !session.gpu.GetCounters().validationErrors,
          "motion shares per-instance LOD coverage with color and shadow");
    settings.temporalAntialiasing = false;
    settings.shadows = false;
    settings.gpuFrustumCulling = false;
    std::array<Vertex3D, 3> vertices{quad[0], quad[1], quad[2]};
    const std::array<uint32, 3> triangle{0, 1, 2};
    Mesh3D dynamic;
    Check(dynamic.Upload(&session.gpu, vertices, triangle), "dynamic triangle uploaded");
    vertices[0].position.x = 0;
    for (const bool editAfterDraw : {false, true, false}) {
        GpuFrameCapture capture;
        Check(CaptureFrame(session, capture,
                           [&] {
                               session.gpu.Clear(0, 0, 0, 1);
                               context.BeginScene(camera, SceneRenderView(settings, 1));
                               context.DrawMesh(dynamic, Mat4{}, {}, &redMap);
                               const bool updated =
                                   !editAfterDraw || dynamic.UpdateVertices(vertices);
                               context.EndScene();
                               return updated;
                           }),
              "dynamic triangle frame captured");
        Check(At(capture, .59f, .62f)[0] > 100,
              "dynamic mesh vertices and the queued draw use the same local origin");
    }
    for (auto& vertex : vertices)
        vertex.position.x += 1e12;
    GpuFrameCapture oldLocation, newLocation;
    Check(CaptureFrame(session, oldLocation,
                       [&] {
                           session.gpu.Clear(0, 0, 0, 1);
                           context.BeginScene(camera, SceneRenderView(settings, 1));
                           context.DrawMesh(dynamic, Mat4{}, {}, &redMap);
                           context.EndScene();
                           return dynamic.UpdateVertices(vertices);
                       }) &&
              At(oldLocation, .59f, .62f)[0] > 100,
          "recorded geometry remains intact when an update rebases the mesh before presentation");
    camera.SetPosition({1e12, 0, 3});
    camera.SetTarget({1e12, 0, 0});
    Check(CaptureFrame(session, newLocation,
                       [&] {
                           session.gpu.Clear(0, 0, 0, 1);
                           context.BeginScene(camera, SceneRenderView(settings, 1));
                           context.DrawMesh(dynamic, Mat4{}, {}, &redMap);
                           context.EndScene();
                           return true;
                       }) &&
              At(newLocation, .59f, .62f)[0] > 100,
          "rebased vertices keep their precision at a distant camera");

    Mesh3D streamed;
    Check(streamed.UploadStreamed(&session.gpu, vertices, triangle), "streamed triangle uploads");
    auto invalidUV = vertices;
    invalidUV[1].texCoords.x = std::numeric_limits<double>::max();
    Check(!streamed.UpdateVertices(invalidUV) &&
              !streamed.UploadStreamed(&session.gpu, invalidUV, triangle) && streamed.IsValid(),
          "reject a UV outside the GPU float range and preserve the old stream");
    for (auto& vertex : vertices)
        vertex.position.x += 5;
    GpuFrameCapture streamedBefore, streamedAfter;
    const auto drawStreamed = [&](bool update) {
        if (!session.gpu.Clear(0, 0, 0, 1))
            return false;
        context.BeginScene(camera, SceneRenderView(settings, 1));
        context.DrawMesh(streamed, Mat4{}, {}, &redMap);
        context.EndScene();
        return !update || streamed.UpdateVertices(vertices);
    };
    Check(CaptureFrame(session, streamedBefore, [&] { return drawStreamed(true); }) &&
              At(streamedBefore, .59f, .62f)[0] > 100 &&
              CaptureFrame(session, streamedAfter, [&] { return drawStreamed(false); }) &&
              At(streamedAfter, .59f, .62f)[0] < 30,
          "a streamed update preserves an already recorded draw and appears on the next frame");
    const auto liveBefore = session.gpu.GetMemoryStats().liveBuffers;
    for (int i = 0; i < 10; ++i) {
        for (auto& v : vertices)
            v.position.x += i % 2 == 0 ? -5 : 5;
        Check(streamed.UpdateVertices(vertices), "stream reuse accepts a valid update");
        GpuFrameCapture frame;
        Check(CaptureFrame(session, frame, [&] { return drawStreamed(false); }) &&
                  (At(frame, .59f, .62f)[0] > 100) == (i % 2 == 0),
              "rotating vertex storage preserves each submitted position");
    }
    Check(session.gpu.GetMemoryStats().liveBuffers <= liveBefore + 2,
          "bounded streamed vertex buffer retention");
    SandGrainLayer grains;
    Check(grains.Initialize(session.gpu, 16) && !grains.Initialize(session.gpu, 15) &&
              grains.GrainsPerPatch() == 128,
          "invalid density preserves the grain geometry");
    const std::array<SandPatch, 2> patches{
        {{{-1, -1, 0}, {2, 0, 0}, {0, 2, 0}, 0}, {{1, 1, 0}, {-2, 0, 0}, {0, -2, 0}, 0}}};
    auto invalidPatch = patches;
    invalidPatch[1].moisture = std::numeric_limits<float>::quiet_NaN();
    GpuFrameCapture dense;
    Check(CaptureFrame(session, dense,
                       [&] {
                           if (!session.gpu.Clear(0, 0, 0, 1))
                               return false;
                           camera.SetPosition({0, 0, 8});
                           camera.SetTarget({0, 0, 0});
                           context.BeginScene(camera, SceneRenderView(settings, 1));
                           const auto start = context.GetStats().meshCount;
                           const auto bad = grains.Draw(context, camera, 180, invalidPatch);
                           const auto far = grains.Draw(context, camera, 1, patches);
                           const bool untouched = context.GetStats().meshCount == start;
                           const auto good = grains.Draw(context, camera, 180, patches, true);
                           context.EndScene();
                           return !bad && far && far->subpixel == 2 && untouched && good &&
                                  good->grains == 256;
                       }) &&
              session.gpu.GetFrameStats().instancedObjects >= 2,
          "sand patches use instancing and reject invalid input before submitting any draw");
}

void GltfSceneSnapshot() {
    Session session(160, 120, {}, true);
    if (!session.ok)
        return Check(false, "session for glTF scene snapshot");

    const auto file = std::filesystem::temp_directory_path() /
                      ("LuxGltfScene-" + std::to_string(SDL_GetTicksNS()) + ".gltf");

    struct Cleanup {
        std::filesystem::path file;

        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove(file, error);
        }
    } cleanup{file};

    const auto original = LUX_EMISSIVE_FIXTURE_DIR "/EmissiveQuad.gltf";
    std::filesystem::copy_file(original, file);
    const auto utf8 = file.u8string();
    const std::string path(reinterpret_cast<const char*>(utf8.data()), utf8.size());

    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(60), 160. / 120., .1, 10);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.shadows = false;
    settings.imageBasedLighting = false;
    GpuFrameCapture frame;
    Check(CaptureFrame(session, frame,
                       [&] {
                           if (!session.gpu.Clear(0, 0, 0, 1))
                               return false;
                           context.BeginScene(camera, SceneRenderView(settings, 1));
                           const bool first = context.DrawMeshAsset(path, Mat4{}, {}, 0);
                           {
                               std::ofstream damaged(file, std::ios::binary | std::ios::trunc);
                               damaged << "invalid";
                           }
                           const bool second = context.DrawMeshAsset(path, Mat4{}, {}, 0);
                           context.EndScene();
                           return first && second && context.GetLastAssetError().empty();
                       }),
          "draws within one scene use the same glTF revision");
    const auto draw = [&](bool expectWarning) {
        if (!session.gpu.Clear(0, 0, 0, 1))
            return false;
        context.BeginScene(camera, SceneRenderView(settings, 1));
        const bool rendered = context.DrawMeshAsset(path, Mat4{}, {}, 0);
        context.EndScene();
        const bool warned = !context.GetLastAssetError().empty();
        return rendered && warned == expectWarning;
    };
    Check(CaptureFrame(session, frame, [&] { return draw(true); }),
          "the next scene rechecks invalid files and draws the last valid model");
    std::filesystem::copy_file(original, file, std::filesystem::copy_options::overwrite_existing);
    Check(CaptureFrame(session, frame, [&] { return draw(false); }),
          "repairing the glTF clears the reload warning on the next scene");
}

void PassTimings() {
    GpuDeviceConfig config;
    config.vsync = false;
    Session session(160, 120, config, true);
    if (!session.ok)
        return Check(false, "session for pass timing");

    const auto initial = session.gpu.GetFrameStats();
    Check(initial.gpuTimingFrame == 0 && initial.gpuSceneColorTimeMs < 0 &&
              initial.gpuCompositeTimeMs < 0 && initial.gpuTemporalTimeMs < 0 &&
              initial.gpuPostTimeMs < 0,
          "stage timings are unavailable before a completed frame");
    if (!session.gpu.GetInfo().gpuTimestamps)
        return;

    const std::array<Vec3, 3> vertices{{{-.7, -.5, 0.}, {.7, -.5, 0.}, {0., .7, 0.}}};
    const std::array<uint32, 3> indices{0, 1, 2};
    Mesh3D mesh;
    if (!mesh.Upload(&session.gpu, vertices, indices))
        return Check(false, "pass timing fixture uploads");
    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(60), 160. / 120., .1, 10);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Material3D surface;
    surface.water = WaterMaterial3D{};

    std::array<GpuFrameStats, 3> completed{};
    for (uint32 i = 0; i < session.gpu.GetInfo().framesInFlight + completed.size(); ++i) {
        if (!Begin(session.window, session.gpu) || !session.gpu.Clear(0, 0, 0, 1))
            return Check(false, "pass timing frame begins");
        if (i < 2) {
            Render3DSettings settings;
            settings.shadows = i == 0;
            settings.shadowResolution = 1024;
            settings.temporalAntialiasing = i == 0;
            settings.imageBasedLighting = false;
            const auto draw = [&] {
                context.BeginScene(camera, SceneRenderView(settings, 1));
                context.DrawMesh(mesh, Mat4{}, {});
                if (i == 0)
                    context.DrawMesh(mesh, Mat4::Translate({0, 0, .3}), surface);
                context.EndScene();
            };
            draw();
            if (i == 0)
                draw();
        }
        if (!session.gpu.EndFrame())
            return Check(false, "pass timing frame submits");
        const auto stats = session.gpu.GetFrameStats();
        if (stats.gpuTimingFrame > 0 && stats.gpuTimingFrame <= completed.size())
            completed[stats.gpuTimingFrame - 1] = stats;
    }
    const auto& rich = completed[0];
    Check(rich.gpuTimingFrame == 1 && rich.gpuTimeMs > 0 && rich.gpuShadowTimeMs > 0 &&
              rich.gpuSceneColorTimeMs > 0 && rich.gpuCompositeTimeMs > 0 &&
              rich.gpuTemporalTimeMs > 0 && rich.gpuPostTimeMs > 0,
          "all recorded stage timings resolve with the original frame ID");
    const auto& simple = completed[1];
    Check(simple.gpuTimingFrame == 2 && simple.gpuSceneColorTimeMs > 0 &&
              simple.gpuPostTimeMs > 0 && simple.gpuShadowTimeMs == 0 &&
              simple.gpuCompositeTimeMs == 0 && simple.gpuTemporalTimeMs == 0,
          "optional stages report zero in a completed frame without those passes");
    const auto& clear = completed[2];
    Check(clear.gpuTimingFrame == 3 && clear.gpuTimeMs > 0 && clear.gpuSceneColorTimeMs == 0 &&
              clear.gpuCompositeTimeMs == 0 && clear.gpuTemporalTimeMs == 0 &&
              clear.gpuPostTimeMs == 0 && clear.gpuShadowTimeMs == 0,
          "a clear-only frame has a total GPU time and no stale 3D stage times");
}

#if defined(_WIN32)
void SceneDescriptors() {
    Session first(160, 120, {}, true);
    if (!first.ok)
        return Check(false, "first 3D device initializes");
    const std::unique_ptr<SDL_SharedObject, decltype(&SDL_UnloadObject)> module(
        SDL_LoadObject((std::string(SDL_GetBasePath()) + "LuxForge.dll").c_str()),
        SDL_UnloadObject);
    const auto exhaust =
        module ? SDL_LoadFunction(module.get(), "LuxForgeTestExhaustSceneSamplers") : nullptr;
    if (!exhaust)
        return Check(false, "descriptor exhaustion probe available");

    PerspectiveCamera camera(ToRadians(60), 4.0 / 3, .1, 100);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.shadows = settings.imageBasedLighting = settings.toneMapping = false;
    settings.sun.intensity = settings.environmentIntensity = 0;
    Material3D red, green;
    red.emissive = {1, 0, 0};
    green.emissive = {0, 1, 0};
    const auto render = [&](Session& session, Renderer3D::Context& context,
                            const Material3D& material, bool rejected = false) {
        GpuFrameCapture pixels;
        if (!CaptureFrame(session, pixels, [&] {
                if (!session.gpu.Clear(0, 0, 1, 1))
                    return false;
                context.BeginScene(camera, SceneRenderView(settings, 1));
                context.DrawMesh(Mat4::Identity(), material);
                context.EndScene();
                return true;
            }))
            return false;
        const auto& error = context.GetLastAssetError();
        if (rejected)
            return session.gpu.IsReady() && error.find("descriptor") != std::string::npos;
        const auto pixel = At(pixels, .5f, .5f);
        return error.empty() && pixel[2] < 8 && pixel[0] == (material.emissive.x > 0 ? 255 : 0) &&
               pixel[1] == (material.emissive.y > 0 ? 255 : 0);
    };

    Renderer3D::Context a(&first.gpu);
    Check(render(first, a, red) && render(first, a, red), "render both slots of the first device");
    {
        Session second(160, 120, {}, true);
        if (!second.ok)
            return Check(false, "second 3D device initializes");
        Renderer3D::Context b(&second.gpu);
        for (int i = 0; i < 4; ++i) {
            exhaust();
            Check(render(second, b, green, true) && render(first, a, red),
                  "rejected sampler allocations preserve the peer and return descriptor ranges");
        }
        for (int i = 0; i < 4; ++i)
            Check(render(second, b, green) && render(first, a, red),
                  "two default 3D devices render independent colors after a retry");
    }
    Check(render(first, a, red), "peer teardown preserves the first device");
    for (uint32 slots : {4u, 5u, 8u}) {
        GpuDeviceConfig config;
        config.framesInFlight = slots;
        Session peer(160, 120, config, true);
        if (!peer.ok)
            return Check(false, "high slot count device initializes");
        Renderer3D::Context context(&peer.gpu);
        for (uint32 i = 0; i <= slots; ++i)
            Check(render(peer, context, green), "all 3D frame slots render including wraparound");
        if (slots == 8) {
            for (uint32 frame = 0; frame < slots; ++frame) {
                GpuFrameCapture pixels;
                const auto complete = CaptureFrame(peer, pixels, [&] {
                    if (!peer.gpu.Clear(0, 0, 1, 1))
                        return false;
                    for (uint32 pass = 0; pass < 16; ++pass) {
                        context.BeginScene(camera, SceneRenderView(settings, 1));
                        context.DrawMesh(Mat4::Identity(), pass % 2 ? green : red);
                        context.EndScene();
                        if (!context.GetLastAssetError().empty())
                            return false;
                    }
                    return true;
                });
                Check(complete && At(pixels, .5f, .5f)[1] == 255,
                      "sixteen simple views on every slot use only the required descriptors");
            }
        }
    }
}

static void MatteBlendPipelines(Session& session, SDL_SharedObject* module) {
    const auto draws =
        reinterpret_cast<uint32 (*)()>(SDL_LoadFunction(module, "LuxForgeTestMatteBlendDraws"));
    const auto fail = SDL_LoadFunction(module, "LuxForgeTestFailNextMatteBlend");
    if (!draws || !fail)
        return Check(false, "matte blend pipeline probes available");

    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(60), 4. / 3., .1, 100);
    camera.SetPosition({0, 0, 0});
    camera.SetTarget({0, 0, -1});
    Render3DSettings settings;
    settings.sun.direction = {-.5, -.4, -1};
    settings.sun.intensity = 3;
    settings.shadowResolution = 1024;
    settings.shadowLightAngularRadius = .015f;
    settings.rayTracing.shadows = settings.rayTracing.indirectDiffuse = true;
    settings.rayTracing.reflections = settings.rayTracing.denoiser = true;
    Material3D matte;
    matte.alphaMode = MaterialAlphaMode::Blend;
    matte.roughness = 1;
    matte.albedoColor = {.8f, .4f, .3f, .6f};
    matte.emissive = {.02, .04, .08};
    GpuFrameCapture frame;
    const auto capture = [&](const Material3D* overlay, bool mixed = false) {
        if (!ValidateRender3DSettings(settings))
            return false;
        const auto draw = [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawMesh(Mat4::Translate({0, 0, -5}), Material3D{});
            if (overlay)
                context.DrawMesh(Mat4::Translate({0, 0, -3}), *overlay);
            if (mixed)
                context.DrawMesh(Mat4::Translate({.2, 0, -2}), matte);
            context.EndScene();
            return context.GetLastAssetError().empty();
        };
        return CaptureFrame(session, frame, draw) &&
               session.gpu.GetFrameStats().rayTracedPasses == 1;
    };
    const auto preparationStart = SDL_GetTicks();
    do {
        if (!capture(nullptr))
            return Check(false, "prepare the environment for the blend comparison");
    } while (!context.IsEnvironmentReady() && SDL_GetTicks() - preparationStart < 20000);
    if (!context.IsEnvironmentReady() || !capture(nullptr) || frame.rgba.empty())
        return Check(false, "capture the opaque background for the blend comparison");
    const auto background = frame.rgba;
    const auto start = draws();
    fail();
    if (!capture(&matte) || frame.rgba.empty() || frame.rgba == background)
        return Check(false, "matte pipeline failure keeps the general DXR path");
    const auto reference = frame.rgba;
    Check(draws() == start, "failed specialization draws through the general pipeline");
    const auto matchesReference = [&] {
        return frame.rgba.size() == reference.size() &&
               std::equal(reference.begin(), reference.end(), frame.rgba.begin(),
                          [](uint8 a, uint8 b) { return std::abs(int(a) - int(b)) <= 1; });
    };
    for (int i = 1; i < 60; ++i) {
        if (!capture(&matte) || draws() != start || !matchesReference())
            return Check(false, "missing shader keeps the general pipeline until the retry frame");
    }
    Check(capture(&matte) && draws() == start + 1 && matchesReference(),
          "retry shades both faces within one channel step of the general pipeline");
    auto other = matte;
    other.roughness = .8f;
    Check(capture(&other, true) && draws() == start + 2,
          "glossy and matte overlays sharing textures retain their own pipelines");
    other = matte;
    other.metallic = .2f;
    Check(capture(&other) && draws() == start + 2, "metallic overlays keep their reflections");
    other = matte;
    other.surface.emplace();
    Check(capture(&other) && draws() == start + 2, "authored surface lobes use general shading");
    other = matte;
    other.wettingResponse = 1;
    settings.surfaceWetness = 1;
    Check(capture(&other) && draws() == start + 2, "wet overlays keep the rain film");
    settings.surfaceWetness = 0;
    settings.postDebugView = PostDebugView::WorldNormal;
    Check(capture(&matte) && draws() == start + 2, "diagnostics use general shading");
    settings.postDebugView = PostDebugView::Off;
    Check(capture(&matte) && draws() == start + 3 && !session.gpu.GetCounters().validationErrors,
          "matte pipeline can be reused after mixed draws and diagnostics");
    matte.albedoColor.w = 0;
    Check(capture(&matte) && frame.rgba == background,
          "zero-alpha matte fragments leave the background unchanged");
}

void TemporalPipelineSelection(bool mixed) {
    Session session(192, 144, {}, true);
    if (!session.ok)
        return Check(false, "session for temporal pipeline selection");
    if (!session.gpu.GetInfo().rayTracing) {
        std::printf("SKIP: temporal pipelines require DXR\n");
        return;
    }
    auto* module = SDL_LoadObject((std::string(SDL_GetBasePath()) + "LuxForge.dll").c_str());
    if (!module)
        return Check(false, "load the material pipeline probes");
    const auto count = reinterpret_cast<uint32 (*)()>(
        SDL_LoadFunction(module, "LuxForgeTestSingleTargetPipelines"));
    const auto fail = SDL_LoadFunction(module, "LuxForgeTestFailNextWaterHistory");
    const auto jobs =
        reinterpret_cast<uint32 (*)()>(SDL_LoadFunction(module, "LuxForgeTestRayPipelineJobs"));
    if (!count || !fail || !jobs) {
        SDL_UnloadObject(module);
        return Check(false, "material pipeline probes available");
    }
    Renderer3D::Context context(&session.gpu);
    PerspectiveCamera camera(ToRadians(60), 4. / 3., .1, 100);
    camera.SetPosition({0, 0, 0});
    camera.SetTarget({0, 0, -1});
    Render3DSettings settings;
    settings.shadows = settings.imageBasedLighting = false;
    settings.rayTracing.indirectDiffuse = settings.rayTracing.denoiser = true;
    settings.rayTracing.waterReflections = settings.waterReflection.temporalAntialiasing = true;
    settings.temporalAntialiasing = true;
    const auto water = WaterSurface::MakeMaterial();
    bool blend = mixed;
    GpuFrameCapture frame;
    const auto capture = [&] {
        return CaptureFrame(session, frame, [&] {
            if (!session.gpu.Clear(0, 0, 0, 1))
                return false;
            context.BeginScene(camera, SceneRenderView(settings, 1));
            context.DrawMesh(Mat4::Translate({0, 0, -5}), Material3D{});
            context.DrawMesh(Mat4::Translate({0, -.5, -3}), water);
            if (blend) {
                Material3D overlay;
                overlay.alphaMode = MaterialAlphaMode::Blend;
                overlay.roughness = mixed ? 1.f : .5f;
                overlay.albedoColor = {1, 0, 0, .5f};
                context.DrawMesh(Mat4::Translate({0, 0, -2}), overlay);
            }
            context.EndScene();
            return context.GetLastAssetError().empty();
        });
    };
    const auto stats = [&] { return session.gpu.GetFrameStats(); };
    const auto initial = count();
    const auto initialJobs = jobs();
    if (mixed) {
        fail();
        Check(capture() && stats().rayDiffuseResolvePasses && !stats().waterTemporalResolvePasses &&
                  count() == initial + 2 && jobs() == initialJobs + 1,
              "first-frame overlay job joins before the single-target water fallback");
        Check(capture() && stats().waterTemporalResolvePasses && stats().rayDiffuseHistoryPasses &&
                  count() == initial + 2 && jobs() == initialJobs + 1 &&
                  !session.gpu.GetCounters().validationErrors,
              "recovery does not enqueue another overlay job or rebuild its pipeline");
        SDL_UnloadObject(module);
        return;
    }
    Check(capture() && stats().rayDiffuseResolvePasses && stats().waterTemporalResolvePasses,
          "opaque GI and water both use temporal targets on the first frame");
    std::printf("  Unused single-target pipelines: %u\n", count() - initial);
    Check(count() == initial, "temporal-only draws do not build unused raster or ray pipelines");
    fail();
    Check(capture() && stats().rayTracedPasses && !stats().waterTemporalResolvePasses &&
              count() == initial + 1,
          "failed water history builds only the required ray fallback");
    Check(capture() && stats().waterTemporalResolvePasses && !stats().waterTemporalHistoryPasses &&
              capture() && stats().waterTemporalHistoryPasses && count() == initial + 1,
          "retry rejects stale water history and resumes without redundant pipelines");
    blend = true;
    Check(capture() && stats().waterTemporalResolvePasses && stats().rayDiffuseResolvePasses &&
              count() == initial + 2,
          "transparent overlays use their own single-target ray pipeline");
    settings.hierarchicalReflections = true;
    Check(capture() && stats().rayDepthReusePasses && count() == initial + 3,
          "the screen snapshot retains the opaque raster pipeline alongside temporal GI");
    settings.rayTracing = {};
    Check(capture() && !stats().rayTracedPasses && count() > initial + 3,
          "switching off RT creates the required raster pipelines");
    const auto raster = count();
    Check(capture() && count() == raster && !session.gpu.GetCounters().validationErrors,
          "stable raster frames reuse pipelines without validation errors");
    MatteBlendPipelines(session, module);
    SDL_UnloadObject(module);
}
#endif

} // namespace ForgeTests
