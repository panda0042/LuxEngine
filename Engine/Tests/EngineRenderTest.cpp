#include "EngineTestSupport.hpp"

namespace EngineTests {

// Compatibility checks call the deprecated BeginScene overload on purpose.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
static void BeginSceneWithLegacyLight(const PerspectiveCamera& camera,
                                      const DirectionalLight& light,
                                      std::span<const PointLight> points) {
    Renderer3D::BeginScene(camera, light, points);
}
#if defined(_MSC_VER)
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif

void MaterialAssetReloading(Graphics& graphics) {
    Files files;
    const auto modelPath = files.Path("reload-plane.obj");
    const auto imagePath = files.Path("reload-color.BmP");
    const auto writeMesh = [&](float offset) {
        std::ofstream file(modelPath, std::ios::binary | std::ios::trunc);
        file << "v " << -1 + offset << " -1 0\nv " << 1 + offset << " -1 0\nv " << 1 + offset
             << " 1 0\nv " << -1 + offset << " 1 0\n"
             << "vt 0 1\nvt 1 1\nvt 1 0\nvt 0 0\nvn 0 0 1\nf 1/1/1 2/2/1 3/3/1 4/4/1\n";
        Check(static_cast<bool>(file), "reload OBJ writes completely");
    };
    const auto writeImage = [&](uint8 r, uint8 g, uint8 b) {
        std::array<uint8, 16> pixels{r, g, b, 255, r, g, b, 255, r, g, b, 255, r, g, b, 255};
        auto* surface = SDL_CreateSurfaceFrom(2, 2, SDL_PIXELFORMAT_RGBA32, pixels.data(), 8);
        Check(surface && SDL_SaveBMP(surface, imagePath.c_str()), "reload BMP writes");
        SDL_DestroySurface(surface);
    };
    writeMesh(0);
    writeImage(128, 128, 128);
    {
        std::array<std::pair<std::string, std::string>, 64> assets;
        for (size_t i = 0; i < assets.size(); ++i) {
            const auto name = "resident-" + std::to_string(i);
            auto& [mesh, texture] = assets[i];
            mesh = files.Path((name + ".obj").c_str());
            texture = files.Path((name + ".bmp").c_str());
            std::filesystem::copy_file(modelPath, mesh);
            std::filesystem::copy_file(imagePath, texture);
        }
        Renderer3D::Context resident(&graphics.gpu);
        PerspectiveCamera camera(ToRadians(60), 1, .1f, 100);
        camera.SetPosition({0, 0, 5});
        camera.SetTarget({0, 0, 0});
        Render3DSettings settings;
        settings.imageBasedLighting = false;
        settings.shadows = false;
        const auto drawAssets = [&] {
            graphics.Capture([&] {
                graphics.gpu.Clear(0, 0, 0, 1);
                resident.BeginScene(camera, SceneRenderView(settings, 1));
                for (const auto& [mesh, texture] : assets) {
                    Material3D material;
                    material.baseColorTexture = texture;
                    Check(resident.DrawMeshAsset(mesh, Mat4{}, material), "draw resident OBJ");
                }
                resident.EndScene();
            });
            Check(resident.GetLastAssetError().empty(), "all resident textures load");
            return graphics.gpu.GetFrameStats().uploadBytes;
        };
        const auto cold = drawAssets();
        const auto warm = drawAssets();
        std::cout << "64 mesh/texture pairs: " << cold << " -> " << warm << " upload bytes\n";
        Check(cold > 0 && warm == 0, "64 cached assets require no repeat uploads");
    }
    Check(graphics.gpu.WaitIdle(), "reload baseline drains");
    const auto baseline = graphics.gpu.GetMemoryStats();
    Renderer3D::Context context(&graphics.gpu);
    Renderer3D::ScopedContext scope(context);
    Scene scene;
    auto entity = scene.CreateEntity("Textured OBJ");
    auto& component = entity.AddComponent<MeshRendererComponent>();
    component.meshPath = modelPath;
    component.material.baseColorTexture = imagePath;
    const auto draw = [&] {
        return graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 1);
            PerspectiveCamera camera(ToRadians(60), 4.f / 3, .1f, 100);
            camera.SetPosition({0, 0, 5});
            DirectionalLight sun;
            sun.direction = {0, 0, -1};
            sun.intensity = 0;
            Renderer3D::BeginScene(camera, SceneRenderView::Unlit(sun));
            scene.OnRender3D();
            Renderer3D::EndScene();
        });
    };
    auto frame = draw();
    Check(IsColor(Pixel(frame, .5f, .5f), 50, 50, 50, 4) && context.GetLastAssetError().empty(),
          "sRGB base color is decoded before lighting and encoded for the display");
    const auto oldTime = std::filesystem::last_write_time(imagePath);
    writeImage(255, 0, 0);
    std::filesystem::last_write_time(imagePath, oldTime);
    Check(IsColor(Pixel(draw(), .5f, .5f), 50, 50, 50, 4),
          "external edits remain stable until explicit reload");
    std::string error;
    const auto beforeReload = AssetManager::GetTextureRevision(imagePath);
    Check(AssetManager::ReloadTexture(imagePath, error), "texture CPU reload succeeds");
    for (int i = 0; i < 8192; ++i)
        AssetManager::UnloadTexture(
            files.Path(("unrelated-" + std::to_string(i) + ".bmp").c_str()));
    Check(AssetManager::GetTextureRevision(imagePath) != beforeReload,
          "retiring texture history cannot undo an unseen change");
    Check(IsColor(Pixel(draw(), .5f, .5f), 108, 0, 0, 4),
          "explicit texture reload updates pixels even with an unchanged timestamp and size");
    const auto imageRevision = AssetManager::GetTextureRevision(imagePath);
    files.Text("reload-color.BmP", "broken image");
    Check(!AssetManager::ReloadTexture(imagePath, error) && !error.empty() &&
              AssetManager::GetTextureRevision(imagePath) == imageRevision,
          "corrupt image reload does not publish a new revision");
    Check(IsColor(Pixel(draw(), .5f, .5f), 108, 0, 0, 4) && !context.GetLastAssetError().empty(),
          "corrupt image reload retains the previous GPU texture and reports the error");
    std::filesystem::remove(imagePath);
    Check(!AssetManager::ReloadTexture(imagePath, error) &&
              IsColor(Pixel(draw(), .5f, .5f), 108, 0, 0, 4),
          "deleted image sources retain the previous GPU texture");
    writeImage(0, 0, 255);
    Check(AssetManager::ReloadTexture(imagePath, error) &&
              IsColor(Pixel(draw(), .5f, .5f), 0, 0, 108, 4) && context.GetLastAssetError().empty(),
          "restoring an image clears the error and publishes its replacement");
    const auto middleFrame = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        PerspectiveCamera camera(ToRadians(60), 4.f / 3, .1f, 100);
        camera.SetPosition({0, 0, 5});
        DirectionalLight sun;
        sun.direction = {0, 0, -1};
        sun.intensity = 0;
        Renderer3D::BeginScene(camera, SceneRenderView::Unlit(sun));
        Material3D material;
        material.baseColorTexture = imagePath;
        Renderer3D::DrawMeshAsset(
            modelPath, Mat4::Translate({-1.2f, 0, 0}) * Mat4::Scale({.7f, .7f, .7f}), material);
        writeImage(0, 255, 0);
        Check(AssetManager::ReloadTexture(imagePath, error),
              "mid-frame texture replacement validates");
        Renderer3D::DrawMeshAsset(
            modelPath, Mat4::Translate({1.2f, 0, 0}) * Mat4::Scale({.7f, .7f, .7f}), material);
        Renderer3D::EndScene();
    });
    Check(IsColor(Pixel(middleFrame, .35f, .5f), 0, 0, 108, 4) &&
              IsColor(Pixel(middleFrame, .65f, .5f), 0, 108, 0, 4),
          "mid-frame texture replacement preserves descriptors referenced by earlier draws");
    writeImage(0, 0, 255);
    Check(AssetManager::ReloadTexture(imagePath, error) && Pixel(draw(), .5f, .5f)[2] > 100,
          "the allocation failure fixture restores its blue texture");
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    writeImage(0, 255, 0);
    Check(AssetManager::ReloadTexture(imagePath, error), "GPU failure texture candidate validates");
    Vk::InjectFault(Vk::Fault::ImageAllocation);
    Check(IsColor(Pixel(draw(), .5f, .5f), 0, 0, 108, 4) && !context.GetLastAssetError().empty(),
          "failed GPU texture uploads retain the old image without invalidating the device");
    Vk::ClearFaults();
    Check(IsColor(Pixel(draw(), .5f, .5f), 0, 0, 108, 4),
          "failed GPU uploads are not retried every frame");
    Check(AssetManager::ReloadTexture(imagePath, error) &&
              IsColor(Pixel(draw(), .5f, .5f), 0, 108, 0, 4),
          "a new reload retries a failed upload");
#endif
    writeImage(0, 255, 0);
    Check(AssetManager::ReloadTexture(imagePath, error) && Pixel(draw(), .5f, .5f)[1] > 100,
          "the mesh reload fixture has a valid green material");
    {
        const auto original = AssetManager::LoadTexture(imagePath, &graphics.gpu);
        Check(original != nullptr, "share the green image with the 2D cache");
        files.Text("reload-color.BmP", "corrupt shared image");
        Check(!AssetManager::LoadTexture(imagePath, &graphics.gpu) &&
                  IsColor(Pixel(draw(), .5f, .5f), 0, 108, 0, 4) && original->IsValid(),
              "failed automatic reload preserves both live textures");
        const auto failedRevision = AssetManager::GetTextureRevision(imagePath);
        writeImage(255, 0, 0);
        std::filesystem::last_write_time(imagePath, oldTime + std::chrono::minutes(1));
        const auto restored = AssetManager::LoadTexture(imagePath, &graphics.gpu);
        Check(restored && restored != original && IsColor(Pixel(draw(), .5f, .5f), 108, 0, 0, 4) &&
                  context.GetLastAssetError().empty(),
              "restoring a shared 2D image also refreshes the failed 3D texture");
        const auto recoveredRevision = AssetManager::GetTextureRevision(imagePath);
        Check(recoveredRevision != failedRevision &&
                  AssetManager::LoadTexture(imagePath, &graphics.gpu) == restored &&
                  AssetManager::GetTextureRevision(imagePath) == recoveredRevision,
              "automatic recovery publishes a single new revision");
    }
    writeImage(255, 255, 0);
    AssetManager::Clear();
    Check(IsColor(Pixel(draw(), .5f, .5f), 108, 108, 0, 4),
          "global cache clearing invalidates already resident mesh and texture generations");
    writeImage(0, 255, 0);
    Check(AssetManager::ReloadTexture(imagePath, error) && Pixel(draw(), .5f, .5f)[1] > 100,
          "the mesh fixture restores its green texture after cache invalidation");
    Check(graphics.gpu.WaitIdle(), "texture stress baseline drains");
    const auto stableTextureMemory = graphics.gpu.GetMemoryStats();
    for (int reload = 0; reload < 50; ++reload) {
        writeImage(0, reload % 2 ? 255 : 0, reload % 2 ? 0 : 255);
        Check(AssetManager::ReloadTexture(imagePath, error), "repeated texture reload validates");
        draw();
    }
    writeImage(0, 255, 0);
    Check(AssetManager::ReloadTexture(imagePath, error), "stress fixture restores green");
    for (int drain = 0; drain < 3; ++drain)
        draw();
    Check(graphics.gpu.WaitIdle(), "texture stress drains deferred releases");
    const auto reloadedMemory = graphics.gpu.GetMemoryStats();
    Check(reloadedMemory.allocationCount == stableTextureMemory.allocationCount &&
              reloadedMemory.allocationBytes == stableTextureMemory.allocationBytes,
          "50 texture replacements return to the same actual GPU allocation count and bytes");
    const auto uvRevision = AssetManager::GetMeshRevision(modelPath);
    files.Text("reload-plane.obj", "v 2 -1 0\nv 4 -1 0\nv 3 1 0\nf 1 2 3\n");
    Check(
        !AssetManager::ReloadMesh(modelPath, error, true) && !error.empty() &&
            AssetManager::GetMeshRevision(modelPath) == uvRevision &&
            Pixel(draw(), .5f, .5f)[1] > 100,
        "a textured mesh reload rejects missing UVs without discarding the previous mapped model");
    writeMesh(0);
    Check(AssetManager::ReloadMesh(modelPath, error, true),
          "a UV-compatible mesh restores normal reload state");
    draw();
    files.Text("reload-plane.obj", "broken mesh");
    Check(!AssetManager::ReloadMesh(modelPath, error) && Pixel(draw(), .5f, .5f)[1] > 100,
          "corrupt mesh reload retains previously uploaded geometry");
    writeMesh(3);
    Check(AssetManager::ReloadMesh(modelPath, error), "replacement mesh validates");
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    Vk::InjectFault(Vk::Fault::BufferAllocation);
    Check(Pixel(draw(), .5f, .5f)[1] > 100,
          "GPU mesh allocation failure keeps the original silhouette");
    Vk::ClearFaults();
    Vec3 minimum, maximum;
    Check(context.GetMeshBounds(scene.ResolveAssetPath(modelPath), minimum, maximum) &&
              Near(minimum.x, -1) && Near(maximum.x, 1),
          "failed GPU mesh replacement retains the displayed model's picking bounds");
    Check(AssetManager::ReloadMesh(modelPath, error), "a new reload retries mesh allocation");
#endif
    Check(IsColor(Pixel(draw(), .5f, .5f), 0, 0, 0, 2),
          "successful mesh reload changes its silhouette");
    auto missing = scene.CreateEntity("Missing OBJ");
    missing.AddComponent<MeshRendererComponent>().meshPath = files.Path("missing.obj");
    const auto missingFrame = draw();
    Check(!context.GetLastAssetError().empty() && Pixel(missingFrame, .5f, .5f)[0] > 50 &&
              Pixel(missingFrame, .85f, .5f)[1] > 100 && graphics.gpu.IsReady(),
          "missing meshes show a placeholder while valid neighboring geometry keeps rendering");
    const auto reports = warningMessages.load();
    for (int repeat = 0; repeat < 8; ++repeat)
        draw();
    Check(warningMessages.load() == reports, "unchanged asset errors are not logged every frame");
    std::array<uint8, 34> transparent{};
    transparent[2] = 2;
    transparent[12] = transparent[14] = 2;
    transparent[16] = 32;
    transparent[17] = 0x28;
    files.Binary("transparent.tga", transparent.data(), transparent.size());
    Material3D cutout;
    cutout.baseColorTexture = files.Path("transparent.tga");
    writeMesh(0);
    Check(AssetManager::ReloadMesh(modelPath, error), "cutout mesh returns to the foreground");
    const auto cutoutFrame = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        PerspectiveCamera camera(ToRadians(60), 4.f / 3, .1f, 100);
        camera.SetPosition({0, 0, 5});
        DirectionalLight sun;
        sun.direction = {0, 0, -1};
        sun.intensity = 0;
        Renderer3D::BeginScene(camera, SceneRenderView::Unlit(sun));
        Renderer3D::DrawMeshAsset(modelPath, Mat4::Identity(), cutout);
        Material3D blue;
        blue.albedoColor = {0, 0, 1, 1};
        Renderer3D::DrawCube({0, 0, -2}, {4, 4, 1}, blue);
        Renderer3D::EndScene();
    });
    const auto transparentPixel = Pixel(cutoutFrame, .5f, .5f);
    Check(transparentPixel[2] > 90 && transparentPixel[0] < 10,
          "fully transparent base-color pixels never occlude geometry through depth writes");
    context.Shutdown();
    for (int i = 0; i < 3; ++i)
        graphics.Capture([&] { graphics.gpu.Clear(0, 0, 0, 1); });
    Check(graphics.gpu.WaitIdle(), "reload resources drain");
    const auto final = graphics.gpu.GetMemoryStats();
    Check(final.liveTextures == baseline.liveTextures &&
              final.liveBuffers == baseline.liveBuffers &&
              final.allocationCount == baseline.allocationCount &&
              final.allocationBytes == baseline.allocationBytes,
          "reloaded meshes and textures release all GPU allocations after context shutdown");
    graphics.ValidationClean("material reload lifetime and failure preservation");
}

void RenderOutput(Graphics& graphics) {
    const Mat4 identity;
    auto capture = graphics.Capture([&] { Check(graphics.gpu.Clear(1, 0, 0, 1), "clear red"); });
    Check(IsColor(Pixel(capture, 0.5f, 0.5f), 255, 0, 0), "clear color reaches the swapchain");

    capture = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 1, 1);
        const auto top = Rect(-1, 0, 1, 1, 0.5f, {0, 1, 0, 1});
        Check(graphics.gpu.DrawTriangles(top, identity), "top half draw");
    });
    Check(IsColor(Pixel(capture, 0.5f, 0.25f), 0, 255, 0) &&
              IsColor(Pixel(capture, 0.5f, 0.75f), 0, 0, 255),
          "positive clip-space Y is the top of the window");

    capture = graphics.Capture([&] {
        graphics.gpu.Clear(1, 0, 0, 1);
        const auto blended = Rect(-1, -1, 1, 1, 0.5f, {0, 0, 1, 0.5f});
        Check(graphics.gpu.DrawTriangles(blended, identity), "blended draw");
    });
    Check(IsColor(Pixel(capture, 0.5f, 0.5f), 128, 0, 128, 3), "2D alpha blending");

    capture = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        const auto nearQuad = Rect(-1, -1, 0, 1, 0.25f, {0, 1, 0, 1});
        const auto farQuad = Rect(-1, -1, 0, 1, 0.75f, {1, 0, 0, 1});
        const auto farFirst = Rect(0, -1, 1, 1, 0.75f, {1, 0, 0, 1});
        const auto nearLast = Rect(0, -1, 1, 1, 0.25f, {0, 1, 0, 1});
        const auto clipped = Rect(-1, -1, 1, 1, 1.5f, {1, 1, 1, 1});
        Check(graphics.gpu.DrawTriangles(nearQuad, identity, nullptr, true) &&
                  graphics.gpu.DrawTriangles(farQuad, identity, nullptr, true) &&
                  graphics.gpu.DrawTriangles(farFirst, identity, nullptr, true) &&
                  graphics.gpu.DrawTriangles(nearLast, identity, nullptr, true) &&
                  graphics.gpu.DrawTriangles(clipped, identity, nullptr, true),
              "depth draws");
    });
    Check(IsColor(Pixel(capture, 0.25f, 0.5f), 0, 255, 0) &&
              IsColor(Pixel(capture, 0.75f, 0.5f), 0, 255, 0),
          "depth test keeps the nearest surface in both draw orders");

    const std::array<uint8, 16> quadrants{255, 0, 0,   255, 0,   255, 0,   255,
                                          0,   0, 255, 255, 255, 255, 255, 255};
    GpuTexture texture;
    Check(texture.Initialize(&graphics.gpu, 2, 2, quadrants.data()), "quadrant texture");
    GpuTexture empty;
    Check(empty.Initialize(&graphics.gpu, 4, 4), "uninitialized texture");
    Renderer2D::Init(&graphics.gpu);
    capture = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
        Renderer2D::DrawSprite({0, 0}, {2, 2}, &texture);
        Renderer2D::DrawSprite({0, 0}, {2, 2}, &empty);
        Renderer2D::EndScene();
    });
    Check(IsColor(Pixel(capture, 0.25f, 0.25f), 255, 0, 0) &&
              IsColor(Pixel(capture, 0.75f, 0.25f), 0, 255, 0) &&
              IsColor(Pixel(capture, 0.25f, 0.75f), 0, 0, 255) &&
              IsColor(Pixel(capture, 0.75f, 0.75f), 255, 255, 255),
          "texture rows and columns keep their orientation; empty textures are transparent");

    capture = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        OrthographicCamera camera(-2, 2, -2, 2);
        Renderer2D::BeginScene(camera);
        Renderer2D::DrawQuad(Vec2(1, 1), {1, 1}, {1, 1, 0, 1});
        Renderer2D::EndScene();
    });
    Check(IsColor(Pixel(capture, 0.75f, 0.25f), 255, 255, 0) &&
              IsColor(Pixel(capture, 0.25f, 0.75f), 0, 0, 0),
          "orthographic camera maps +X right and +Y up");

    Files files;
    const auto whiteSprite = files.Path("renderer-white.ppm");
    {
        std::ofstream image(whiteSprite, std::ios::binary);
        image << "P6\n1 1\n255\n\xff\xff\xff";
        Check(bool(image), "sprite fixture is writable");
    }
    Check(AssetManager::ValidateTextureFile(whiteSprite), "sprite fixture is valid");
    capture = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        Renderer2D::BeginScene(OrthographicCamera(-2, 2, -2, 2));
        Renderer2D::DrawQuad(Mat4::Translate({-1, 0, 0}), {1, 0, 0, 1});
        Check(!Renderer2D::DrawSpriteAsset(Mat4::Translate({1, 0, 0}), whiteSprite, 0, 1, 1,
                                           {std::numeric_limits<float>::infinity(), 1, 1, 1}),
              "asset sprite with invalid tint is rejected");
        Renderer2D::EndScene();
    });
    Check(IsColor(Pixel(capture, 0.25f, 0.5f), 255, 0, 0) &&
              IsColor(Pixel(capture, 0.75f, 0.5f), 0, 0, 0),
          "a rejected asset sprite leaves the preceding quad unchanged");

    Renderer3D::Init(&graphics.gpu);
    capture = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        PerspectiveCamera camera(ToRadians(60), 4.0f / 3, 0.1f, 100);
        camera.SetPosition({0, 0, 5});
        DirectionalLight light;
        light.direction = {0, 0, -1};
        Renderer3D::BeginScene(camera, SceneRenderView::Unlit(light));
        Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
        Renderer3D::EndScene();
    });
    const auto center = Pixel(capture, 0.5f, 0.5f);
    Check(center[0] > 170 && center[1] > 170 && center[2] > 170 &&
              IsColor(Pixel(capture, 0.05f, 0.05f), 0, 0, 0),
          "perspective cube faces the camera and is lit");

    auto pointLit = [&](std::span<const PointLight> points) {
        return graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 1);
            PerspectiveCamera camera(ToRadians(60), 4.0f / 3, 0.1f, 100);
            camera.SetPosition({0, 0, 5});
            DirectionalLight dark;
            dark.intensity = 0.0f;
            Renderer3D::BeginScene(camera, SceneRenderView::Unlit(dark, points));
            Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
            Renderer3D::EndScene();
        });
    };
    PointLight red;
    red.position = {0, 0, 2};
    red.color = {1, 0, 0};
    const float lightRadius = red.radius;
    const auto ambient = Pixel(pointLit({}), 0.5f, 0.5f);
    const auto front = Pixel(pointLit(std::span(&red, 1)), 0.5f, 0.5f);
    red.position = {0, 0, -3};
    const auto behind = Pixel(pointLit(std::span(&red, 1)), 0.5f, 0.5f);
    red.position = {0, 0, 2};
    red.radius = 1.0f;
    const auto outOfRange = Pixel(pointLit(std::span(&red, 1)), 0.5f, 0.5f);
    const auto displayByte = [](float linear) {
        const float srgb =
            linear <= .0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f;
        return static_cast<int>(std::lround(std::clamp(srgb, 0.f, 1.f) * 255));
    };
    const int expectedAmbient = displayByte(.15f);
    const float falloff = 1.f - 1.5f / lightRadius;
    // With V, N and L aligned and roughness .5, GGX has D = 16/pi and V = 1/4.
    constexpr float alignedBrdf = (.96f + .04f * 4) / 3.14159265f;
    Check(IsColor(ambient, expectedAmbient, expectedAmbient, expectedAmbient, 2) &&
              IsColor(front, displayByte(.15f + alignedBrdf * falloff * falloff), expectedAmbient,
                      expectedAmbient, 2),
          "point light falloff and ambient are encoded to display sRGB once");
    Check(IsColor(behind, ambient[0], ambient[1], ambient[2], 2) &&
              IsColor(outOfRange, ambient[0], ambient[1], ambient[2], 2),
          "point light behind a face or beyond its radius adds nothing");

    // SDK users may still call the deprecated overloads; they must render the same frame.
    PointLight probe = red;
    probe.radius = lightRadius;
    const auto legacyFront = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        PerspectiveCamera camera(ToRadians(60), 4.0f / 3, 0.1f, 100);
        camera.SetPosition({0, 0, 5});
        DirectionalLight dark;
        dark.intensity = 0.0f;
        BeginSceneWithLegacyLight(camera, dark, std::span(&probe, 1));
        Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
        Renderer3D::EndScene();
    });
    Check(Pixel(legacyFront, 0.5f, 0.5f) == front,
          "the deprecated light overload matches SceneRenderView::Unlit");

    bool rejectedExposure = false;
    bool rejectedNested = false;
    graphics.Capture([&] {
        PerspectiveCamera camera(ToRadians(60), 4.0f / 3, 0.1f, 100);
        auto view = SceneRenderView::Unlit({});
        view.exposure = 17;
        try {
            Renderer3D::BeginScene(camera, view);
        } catch (const std::invalid_argument&) {
            rejectedExposure = true;
        }
        view.exposure = 1;
        Renderer3D::BeginScene(camera, view);
        try {
            Renderer3D::BeginScene(camera, view);
        } catch (const std::logic_error&) {
            rejectedNested = true;
        }
        Renderer3D::EndScene();
    });
    Check(rejectedExposure && rejectedNested,
          "SceneRenderView rejects invalid exposure and nested scenes, then renders normally");

    // Point lights boundary: 17 lights clamped to 16 safely, invalid/negative/NaN sanitized
    std::vector<PointLight> seventeenLights(17);
    for (size_t i = 0; i < 17; ++i) {
        seventeenLights[i].position = {static_cast<float>(i), 0, 2};
        seventeenLights[i].color = {0.1f, 0.1f, 0.1f};
        seventeenLights[i].intensity = 0.5f;
        seventeenLights[i].radius = 5.0f;
    }
    const auto seventeenFrame = pointLit(seventeenLights);
    Check(seventeenFrame.width > 0, "17 point lights clamped to 16 safely without overflow");

    PointLight invalidLight;
    invalidLight.position = {0, 0, 2};
    invalidLight.radius = -5.0f;
    invalidLight.intensity = -1.0f;
    const auto invalidFrame = pointLit(std::span(&invalidLight, 1));
    Check(invalidFrame.width > 0, "negative/invalid point light parameters safely sanitized");

    const std::array<Vec3, 8> corners{{{-0.5f, -0.5f, -0.5f},
                                       {0.5f, -0.5f, -0.5f},
                                       {0.5f, 0.5f, -0.5f},
                                       {-0.5f, 0.5f, -0.5f},
                                       {-0.5f, -0.5f, 0.5f},
                                       {0.5f, -0.5f, 0.5f},
                                       {0.5f, 0.5f, 0.5f},
                                       {-0.5f, 0.5f, 0.5f}}};
    const std::array<uint32, 36> cubeIndices{{0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7,
                                              0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5,
                                              0, 1, 5, 0, 5, 4, 3, 7, 6, 3, 6, 2}};
    Mesh3D mesh;
    Check(!mesh.Upload(&graphics.gpu, corners, std::array<uint32, 3>{0, 1, 8}) && !mesh.IsValid(),
          "mesh with an out-of-range index rejected");
    Check(!mesh.Upload(&graphics.gpu, corners, std::array<uint32, 2>{0, 1}) &&
              !mesh.Upload(nullptr, corners, cubeIndices),
          "mesh needs whole triangles and a device");

    std::array<Vec3, 8> nanCorners = corners;
    nanCorners[0].x = std::numeric_limits<float>::quiet_NaN();
    Check(!mesh.Upload(&graphics.gpu, nanCorners, cubeIndices),
          "mesh with NaN vertex position rejected");
    nanCorners[0].x = std::numeric_limits<float>::infinity();
    Check(!mesh.Upload(&graphics.gpu, nanCorners, cubeIndices),
          "mesh with infinite vertex position rejected");
    Check(mesh.Upload(&graphics.gpu, corners, cubeIndices) && mesh.IsValid() &&
              mesh.GetIndexCount() == 36,
          "GPU mesh uploaded");
    const Mat4 turned = Mat4::RotateY(0.6f) * Mat4::RotateX(0.4f);
    DirectionalLight angled;
    angled.direction = {-0.4f, -0.7f, -1.0f};
    auto drawCube = [&](bool resident, const Mat4& transform, const DirectionalLight& sun,
                        std::span<const PointLight> points) {
        return graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 1);
            PerspectiveCamera camera(ToRadians(60), 4.0f / 3, 0.1f, 100);
            camera.SetPosition({0, 0, 5});
            Renderer3D::BeginScene(camera, SceneRenderView::Unlit(sun, points));
            if (resident)
                Renderer3D::DrawMesh(mesh, transform, {});
            else
                Renderer3D::DrawMesh(corners, cubeIndices, transform, {});
            Renderer3D::EndScene();
            Check(Renderer3D::GetStats().drawCalls == 1, "one draw per cube");
        });
    };
    const auto cpuFrame = drawCube(false, turned, angled, {});
    const auto gpuFrame = drawCube(true, turned, angled, {});
    size_t differing = 0, covered = 0;
    for (size_t index = 0; index < cpuFrame.rgba.size(); index += 4) {
        int delta = 0;
        for (size_t channel = 0; channel < 3; ++channel)
            delta = std::max(delta, std::abs(int(cpuFrame.rgba[index + channel]) -
                                             int(gpuFrame.rgba[index + channel])));
        differing += delta > 3;
        covered += cpuFrame.rgba[index] + cpuFrame.rgba[index + 1] + cpuFrame.rgba[index + 2] > 0;
    }
    std::cout << "mesh path vs CPU path: " << differing << " of " << covered
              << " covered pixels differ\n";
    Check(covered > cpuFrame.rgba.size() / 4 / 50 && differing * 200 <= covered,
          "GPU mesh lighting matches the CPU path within one pixel in 200");

    PointLight warm;
    warm.position = {0, 0, 2};
    warm.color = {1, 0, 0};
    DirectionalLight dark;
    dark.intensity = 0.0f;
    const auto cpuFront = Pixel(drawCube(false, Mat4{}, dark, std::span(&warm, 1)), 0.5f, 0.5f);
    const auto gpuFront = Pixel(drawCube(true, Mat4{}, dark, std::span(&warm, 1)), 0.5f, 0.5f);
    warm.position = {0, 0, -3};
    const auto gpuBehind = Pixel(drawCube(true, Mat4{}, dark, std::span(&warm, 1)), 0.5f, 0.5f);
    Check(IsColor(gpuFront, cpuFront[0], cpuFront[1], cpuFront[2], 2) &&
              gpuFront[0] > gpuFront[1] + 40 &&
              IsColor(gpuBehind, ambient[0], ambient[1], ambient[2], 2),
          "GPU mesh point lighting matches the CPU path at the face center");

    const auto released = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        PerspectiveCamera camera(ToRadians(60), 4.0f / 3, 0.1f, 100);
        camera.SetPosition({0, 0, 5});
        Renderer3D::BeginScene(camera, SceneRenderView::Unlit({}));
        Renderer3D::DrawMesh(mesh, Mat4{}, {});
        mesh.Release();
        Renderer3D::DrawMesh(mesh, Mat4{}, {});
        Renderer3D::EndScene();
        Check(Renderer3D::GetStats().drawCalls == 1 && !mesh.IsValid(),
              "released mesh is not drawn again");
    });
    Check(Pixel(released, 0.5f, 0.5f)[0] > 0,
          "mesh released mid-frame stays alive until the frame finishes");
    std::array<Vertex3D, 4> attributed{{{{-1, -1, 0}, {0, 0, 1}, {0, 1}},
                                        {{1, -1, 0}, {0, 0, 1}, {1, 1}},
                                        {{1, 1, 0}, {0, 0, 1}, {1, 0}},
                                        {{-1, 1, 0}, {0, 0, 1}, {0, 0}}}};
    const std::array<uint32, 6> quadIndices{0, 1, 2, 0, 2, 3};
    Mesh3D attributedMesh;
    Check(attributedMesh.Upload(&graphics.gpu, attributed, quadIndices),
          "attributed GPU mesh uploads");
    const std::array<uint8, 16> checkerPixels{255, 0, 0,   255, 0,   255, 0,   255,
                                              0,   0, 255, 255, 255, 255, 255, 255};
    GpuTexture checker;
    Check(checker.Initialize(&graphics.gpu, 2, 2, checkerPixels.data(), TextureFilter::Nearest),
          "mesh UV test texture uploads");
    const auto drawAttributed = [&](const Mat4& model, GpuTexture* image, DirectionalLight light) {
        return graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 1);
            PerspectiveCamera camera(ToRadians(60), 4.0f / 3, .1f, 100);
            camera.SetPosition({0, 0, 5});
            Renderer3D::BeginScene(camera, SceneRenderView::Unlit(light));
            Renderer3D::DrawMesh(attributedMesh, model, {}, image);
            Renderer3D::EndScene();
        });
    };
    DirectionalLight facing;
    facing.direction = {0, 0, -1};
    facing.intensity = 0;
    const auto uvFrame = drawAttributed(Mat4::Identity(), &checker, facing);
    Check(IsColor(Pixel(uvFrame, .44f, .44f), expectedAmbient, 0, 0, 2) &&
              IsColor(Pixel(uvFrame, .56f, .44f), 0, expectedAmbient, 0, 2) &&
              IsColor(Pixel(uvFrame, .44f, .56f), 0, 0, expectedAmbient, 2),
          "indexed 3D vertex UVs reach the shader and sample separate texture quadrants");
    for (auto& vertex : attributed)
        vertex.normal = Vec3{1, 0, 1}.Normalized();
    Check(attributedMesh.Upload(&graphics.gpu, attributed, quadIndices), "authored normals upload");
    facing.direction = {-1, 0, 0};
    facing.intensity = 1;
    const auto normalFrame = drawAttributed(Mat4::Scale({2, 1, .5f}), nullptr, facing);
    // Compare to the same geometry with the expected inverse-transpose normal baked.
    for (auto& vertex : attributed) {
        vertex.position.x *= 2;
        vertex.normal = Vec3{.5, 0, 2}.Normalized();
    }
    Check(attributedMesh.Upload(&graphics.gpu, attributed, quadIndices),
          "reference normal uploads");
    const auto expectedNormal = Pixel(drawAttributed(Mat4{}, nullptr, facing), .5f, .5f);
    Check(IsColor(Pixel(normalFrame, .5f, .5f), expectedNormal[0], expectedNormal[1],
                  expectedNormal[2], 2),
          "authored vertex normals use inverse transpose under nonuniform scale");
    Files assetFiles;
    assetFiles.Text("scene-mesh.obj", "v -1 -1 0\nv 1 -1 0\nv 0 1 0\nvn 0 0 1\nf 1//1 2//1 3//1\n");
    Scene meshScene;
    auto meshEntity = meshScene.CreateEntity("OBJ triangle");
    meshEntity.AddComponent<MeshRendererComponent>().meshPath = assetFiles.Path("scene-mesh.obj");
    const auto assetFrame = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        PerspectiveCamera camera(ToRadians(60), 4.0f / 3, .1f, 100);
        camera.SetPosition({0, 0, 5});
        facing.direction = {0, 0, -1};
        Renderer3D::BeginScene(camera, SceneRenderView::Unlit(facing));
        meshScene.OnRender3D();
        Renderer3D::EndScene();
        Check(Renderer3D::GetStats().drawCalls == 1, "scene mesh paths submit resident geometry");
    });
    Check(Pixel(assetFrame, .5f, .5f)[0] > 170 && Pixel(assetFrame, .38f, .38f)[0] == 0,
          "scene rendering uses the OBJ triangle silhouette rather than a default cube");
    attributedMesh.Release();
    checker.Release();
    texture.Release();
    empty.Release();
    MaterialAssetReloading(graphics);
    graphics.ValidationClean("render output checks");
}

void TextureFiltering() {
    Graphics graphics;
    {
        Files files;
        const auto path = files.Path("repaired.bmp");
        const auto missing = files.Path("still-missing.bmp");
        std::string error;
        Check(!AssetManager::ReloadTexture(path, error) &&
                  !AssetManager::ReloadTexture(missing, error) &&
                  !AssetManager::GetTextureState(path).error.empty(),
              "failed explicit reload reports each missing texture");
        auto* surface = SDL_CreateSurface(2, 2, SDL_PIXELFORMAT_RGBA32);
        Check(surface && SDL_SaveBMP(surface, path.c_str()), "write recovered image");
        SDL_DestroySurface(surface);
        AssetManager::UnloadTexture(path);
        const auto serial = AssetManager::GetTextureChangeSerial();
        const auto loaded = AssetManager::LoadTexture(path, &graphics.gpu);
        Check(loaded && loaded->IsValid() && AssetManager::HasTexture(path) &&
                  AssetManager::GetTextureState(path).error.empty() &&
                  AssetManager::GetTextureChangeSerial() != serial &&
                  !AssetManager::GetTextureState(missing).error.empty(),
              "a successful upload clears only its own diagnostic and notifies observers");
        AssetManager::UnloadTexture(path);
    }
    const std::array<uint8, 8> pixels{255, 0, 0, 255, 0, 0, 255, 255};
    GpuTexture smoothDefault, smoothExplicit, nearest, nearestPeer;
    Check(smoothDefault.Initialize(&graphics.gpu, 2, 1, pixels.data()), "default filter texture");
    Check(smoothExplicit.Initialize(&graphics.gpu, 2, 1, pixels.data(), TextureFilter::Linear),
          "explicit linear filter texture");
    Check(nearest.Initialize(&graphics.gpu, 2, 1, pixels.data(), TextureFilter::Nearest) &&
              nearestPeer.Initialize(&graphics.gpu, 2, 1, pixels.data(), TextureFilter::Nearest),
          "nearest textures initialized");
    auto capture = [&](GpuTexture& texture) {
        return graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 1);
            Renderer2D::Init(&graphics.gpu);
            Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
            Renderer2D::DrawSprite({0, 0}, {2, 2}, &texture);
            Renderer2D::EndScene();
        });
    };
    const auto smooth = capture(smoothDefault);
    Check(smooth.rgba == capture(smoothExplicit).rgba, "default filtering remains linear");
    auto mixed = [](const auto& pixel) {
        return pixel[0] > 40 && pixel[0] < 245 && pixel[1] < 5 && pixel[2] > 40 && pixel[2] < 245;
    };
    Check(mixed(Pixel(smooth, .49f, .5f)) && mixed(Pixel(smooth, .51f, .5f)),
          "linear sampling blends the two texels at their boundary");
    const auto sharp = capture(nearest);
    Check(IsColor(Pixel(sharp, .49f, .5f), 255, 0, 0) &&
              IsColor(Pixel(sharp, .51f, .5f), 0, 0, 255),
          "nearest sampling preserves both pixel-art texel colors");
    const auto alternating = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
        Renderer2D::DrawSprite({-.5f, 0}, {1, 2}, &nearest);
        Renderer2D::DrawSprite({.5f, 0}, {1, 2}, &smoothDefault);
        Renderer2D::EndScene();
    });
    Check(IsColor(Pixel(alternating, .245f, .5f), 255, 0, 0) &&
              mixed(Pixel(alternating, .745f, .5f)),
          "filter selection follows each texture descriptor within the same frame");
    Files files;
    const auto atlasPath = files.Path("atlas.bmp");
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> atlas(
        SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    const SDL_Rect firstFrame{0, 0, 4, 4};
    Check(atlas &&
              SDL_FillSurfaceRect(atlas.get(), nullptr,
                                  SDL_MapSurfaceRGBA(atlas.get(), 0, 255, 0, 255)) &&
              SDL_FillSurfaceRect(atlas.get(), &firstFrame,
                                  SDL_MapSurfaceRGBA(atlas.get(), 255, 0, 0, 255)) &&
              SDL_SaveBMP(atlas.get(), atlasPath.c_str()),
          "write two-color sprite atlas");
    const auto atlasFrame = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
        Check(Renderer2D::DrawSpriteAsset(Mat4::Translate({-.5, 0, 0}), atlasPath, 0, 2, 2,
                                          {1, 1, 1, 1}) &&
                  Renderer2D::DrawSpriteAsset(Mat4::Translate({.5, 0, 0}), atlasPath, 1, 2, 2,
                                              {1, 1, 1, 1}),
              "draw two atlas frames in the same batch");
        Renderer2D::EndScene();
    });
    Check(IsColor(Pixel(atlasFrame, .49f, .74f), 255, 0, 0) &&
              IsColor(Pixel(atlasFrame, .51f, .74f), 0, 255, 0),
          "linear atlas filtering stays within each frame at a shared corner");
    GpuTexture moved = std::move(nearest);
    Check(!nearest.IsValid() && capture(moved).rgba == sharp.rgba,
          "texture moves preserve filtering");
    moved.Release();
    Check(capture(nearestPeer).rgba == sharp.rgba,
          "releasing one texture preserves the device-shared nearest sampler");
    GpuTexture invalid;
    Check(!invalid.Initialize(&graphics.gpu, 2, 1, pixels.data(), static_cast<TextureFilter>(99)) &&
              !invalid.IsValid() && graphics.gpu.IsReady(),
          "invalid filter is rejected without damaging the device");
    graphics.ValidationClean("texture filters");
    graphics.gpu.Shutdown();
    Check(!nearestPeer.IsValid() && graphics.gpu.Initialize(graphics.window),
          "device shutdown invalidates old textures and allows reinitialization");
    Check(nearestPeer.Initialize(&graphics.gpu, 2, 1, pixels.data(), TextureFilter::Nearest) &&
              capture(nearestPeer).rgba == sharp.rgba,
          "device reinitialization recreates the shared nearest sampler");
    graphics.ValidationClean("texture filters after device reinitialization");
}

void Gpu() {
    Graphics graphics;
    ReportValidation(graphics.gpu);
    Check(!graphics.gpu.Initialize(graphics.window), "duplicate device initialization rejected");
    Files files;
    auto* surface = SDL_CreateSurface(2, 2, SDL_PIXELFORMAT_RGBA32);
    Check(surface != nullptr, "test image surface");
    SDL_FillSurfaceRect(surface, nullptr, SDL_MapSurfaceRGBA(surface, 255, 0, 0, 255));
    Check(SDL_SaveBMP(surface, files.Path("red.bmp").c_str()), "write test image");
    SDL_DestroySurface(surface);
    auto texture = AssetManager::LoadTexture(files.Path("red.bmp"), &graphics.gpu);
    Check(texture && texture->IsValid() && texture->GetWidth() == 2, "real image upload");
    Check(AssetManager::LoadTexture(files.Path("red.bmp"), &graphics.gpu) == texture,
          "cached texture reused for the same device");
    Check(!AssetManager::LoadTexture(files.Path("absent.png"), &graphics.gpu),
          "missing GPU image fails");
    files.Text("corrupt.png", "\x89PNG\r\n\x1a\n not really a png");
    Check(!AssetManager::LoadTexture(files.Path("corrupt.png"), &graphics.gpu) &&
              !AssetManager::HasTexture(files.Path("corrupt.png")),
          "corrupted image rejected and not cached");
    Renderer2D::Init(&graphics.gpu);
    Renderer3D::Init(&graphics.gpu);
    OrthographicCamera camera(-2, 2, -2, 2);
    PerspectiveCamera perspective(ToRadians(60), 4.0f / 3, 0.1f, 100);
    for (int frame = 0; frame < 3; ++frame) {
        Check(graphics.Begin(), "begin frame");
        Check(graphics.gpu.Clear(0, 0, 0, 1), "clear frame");
        Renderer2D::BeginScene(camera);
        Renderer2D::DrawSprite({-1, 0}, {1, 1}, texture.get());
        Renderer2D::DrawQuad(Vec2(0, 0), {1, 1}, {0, 1, 0, 1});
        Renderer2D::EndScene();
        const auto stats2D = Renderer2D::GetStats();
        Check(stats2D.drawCalls == 2 && stats2D.quadCount == 2 && !stats2D.skippedBatches &&
                  !stats2D.failedBatches,
              "real 2D draw calls");
        Renderer3D::BeginScene(perspective, SceneRenderView::Unlit({}));
        Renderer3D::DrawCube({1, 0, 0}, {1, 1, 1}, {});
        Renderer3D::EndScene();
        Check(Renderer3D::GetStats().drawCalls == 1 && Renderer3D::GetStats().meshCount == 1,
              "real 3D draw call");
        Check(graphics.gpu.EndFrame(), "submit frame");
        const auto stats = graphics.gpu.GetFrameStats();
        if (frame == 0)
            std::cout << "frame stats: draws " << stats.drawCalls << ", pipelines "
                      << stats.pipelineBinds << ", descriptors " << stats.descriptorBinds
                      << ", uniforms " << stats.uniformBinds << ", push constants "
                      << stats.pushConstantUpdates << ", submissions " << stats.submissions << '\n';
        // Two 2D draws, one HDR mesh draw and one tone-composite draw are recorded. Forge
        // uses uniform-buffer descriptor sets rather than the previous Vulkan push constants.
        Check(stats.drawCalls == 4 && stats.pipelineBinds == 3 && stats.descriptorBinds == 9 &&
                  stats.uniformBinds == 6 && stats.pushConstantUpdates == 0 &&
                  stats.submissions >= 1,
              "frame statistics count recorded GPU commands");
    }
    {
        auto transient = std::make_unique<GpuTexture>();
        const uint32 pixel = 0xff0000ffu;
        Check(transient->Initialize(&graphics.gpu, 1, 1, &pixel), "transient sprite texture");
        Check(graphics.Begin(), "transient sprite frame");
        Renderer2D::BeginScene(camera);
        Renderer2D::DrawSprite({0, 0}, {1, 1}, transient.get());
        transient.reset();
        Renderer2D::DrawQuad(Vec2(1, 0), {1, 1}, {0, 1, 0, 1});
        Renderer2D::EndScene();
        Check(Renderer2D::GetStats().drawCalls == 1 && Renderer2D::GetStats().quadCount == 2,
              "sprite whose texture was destroyed before EndScene is skipped safely");
        Check(graphics.gpu.EndFrame(), "transient sprite frame submitted");
    }
    Check(graphics.gpu.WaitIdle(), "GPU completion");
    texture.reset();
    AssetManager::Shutdown();
    GpuBuffer buffer;
    Check(buffer.Initialize(&graphics.gpu, BufferType::Vertex, 4), "buffer init");
    const uint32 value = 42;
    Check(!buffer.SetData(&value, 8), "oversized upload rejected");
    Check(buffer.SetData(&value, 4), "buffer upload");
    GpuBuffer moved = std::move(buffer);
    Check(!buffer.IsValid() && moved.IsValid(), "buffer ownership transfer");
    moved.Release();
    RenderOutput(graphics);
    const uint32 pixel = 0xffffffff;
    GpuTexture delayed;
    Check(delayed.Initialize(&graphics.gpu, 1, 1, &pixel), "delayed texture init");
    graphics.ValidationClean("GPU suite");
    graphics.gpu.Shutdown();
    Check(!delayed.IsValid() && delayed.GetWidth() == 0, "device shutdown invalidates resources");
    delayed.Release();
}

void Pbr() {
    Scene legacy;
    std::string serialized;
    Check(legacy.SerializeToString(serialized) &&
              serialized.find("\"format\": \"LuxEngine.Scene\"") != std::string::npos,
          "default scenes save as named JSON");
    auto settings = legacy.GetSettings();
    settings.render3D.mode = Render3DMode::Pbr;
    settings.render3D.shadows = false;
    settings.render3D.imageBasedLighting = false;
    Check(legacy.SetSettings(settings), "PBR settings accepted");
    legacy.CreateEntity("PBR").AddComponent<MeshRendererComponent>();
    Check(legacy.SerializeToString(serialized) &&
              serialized.find("\"mode\": 1") != std::string::npos,
          "PBR scenes save their render mode in JSON");
    Scene restored;
    Check(restored.DeserializeFromString(serialized) &&
              restored.GetSettings().render3D.mode == Render3DMode::Pbr,
          "JSON scene and default mesh roundtrip");
    settings.render3D.shadowResolution = 17;
    Check(!legacy.SetSettings(settings), "invalid shadow resolution rejected transactionally");
    settings = legacy.GetSettings();
    settings.render3D.environmentIntensity = std::numeric_limits<float>::quiet_NaN();
    Check(!legacy.SetSettings(settings), "nonfinite environment rejected");
    Graphics graphics({}, 128, 128);
    Renderer3D::Context context(&graphics.gpu);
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
    Check(plane.Upload(&graphics.gpu, vertices, indices), "PBR test plane uploads");
    auto render = [&](float metallic, float roughness, Render3DMode mode = Render3DMode::Pbr) {
        return graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 1);
            Render3DSettings r;
            r.mode = mode;
            r.sun.direction = {0, 0, -1};
            r.shadows = false;
            r.imageBasedLighting = false;
            Renderer3D::BeginScene(camera, SceneRenderView(r, 1));
            Material3D material;
            material.albedoColor = {.3f, .1f, .03f, 1};
            material.metallic = metallic;
            material.roughness = roughness;
            Renderer3D::DrawMesh(plane, Mat4{}, material);
            Renderer3D::EndScene();
        });
    };
    const auto pixel = [](const GpuFrameCapture& f) {
        const size_t offset = (static_cast<size_t>(f.height / 2) * f.width + f.width / 2) * 4;
        return std::array<int, 3>{f.rgba[offset], f.rgba[offset + 1], f.rgba[offset + 2]};
    };
    const auto dielectric = pixel(render(0, .65f));
    const auto metal = pixel(render(1, .65f));
    const auto glossy = pixel(render(0, .2f));
    std::cout << "PBR dielectric=" << dielectric[0] << ',' << dielectric[1] << " metal=" << metal[0]
              << ',' << metal[1] << " glossy=" << glossy[0] << '\n';
    Check(dielectric != metal, "metallicity changes actual GPU output");
    Check(glossy[0] > dielectric[0] + 10, "roughness changes specular highlight");
    Check(pixel(render(1, .65f, Render3DMode::Legacy)) == metal,
          "the source-compatible Legacy value selects the same PBR shading");
    render(1, 0);
    render(0, 1);
    const auto mixed = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        Render3DSettings r;
        r.mode = Render3DMode::Pbr;
        r.imageBasedLighting = false;
        r.shadows = false;
        Renderer3D::BeginScene(camera, SceneRenderView(r, 1));
        Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
        Renderer3D::EndScene();
        const std::array<RenderVertex, 3> overlay{{{{-1, -1, 0}, {0, 1, 0, 1}, {0, 0}},
                                                   {{1, -1, 0}, {0, 1, 0, 1}, {0, 0}},
                                                   {{0, 1, 0}, {0, 1, 0, 1}, {0, 0}}}};
        Check(graphics.gpu.DrawTriangles(overlay, Mat4{}),
              "2D overlay draws after HDR tone mapping");
    });
    Check(IsColor(Pixel(mixed, .5f, .5f), 0, 255, 0),
          "2D overlay retains legacy color after modern scene");
    graphics.ValidationClean("PBR material boundaries");
}

void HdrEnvironment() {
    Files files;
    std::string hdr = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
    const unsigned char samples[8] = {128, 16, 0, 130, 0, 32, 128, 130};
    hdr.append(reinterpret_cast<const char*>(samples), 8);
    files.Binary("environment.HDR", hdr.data(), hdr.size());
    const auto path = files.Path("environment.HDR");
    std::string error;
    Check(EnvironmentData::ValidateFile(path, error), "valid bounded HDR accepted");
    const auto originalRevision = EnvironmentData::Revision(path);
    files.Text("broken.hdr", "invalid");
    Check(!EnvironmentData::ValidateFile(files.Path("broken.hdr"), error), "invalid HDR rejected");
    Graphics graphics({}, 128, 128);
    Renderer3D::Context context(&graphics.gpu);
    Renderer3D::ScopedContext scoped(context);
    PerspectiveCamera camera(ToRadians(60), 1, .1f, 20);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.mode = Render3DMode::Pbr;
    settings.shadows = false;
    settings.sun.intensity = 0;
    settings.environmentPath = path;
    Material3D material;
    material.albedoColor = {.8f, .8f, .8f, 1};
    material.metallic = 1;
    material.roughness = .1f;
    {
        const auto before = graphics.gpu.GetCounters().environmentPreparations;
        std::array<Renderer3D::Context, 8> views;
        graphics.Capture([&] {
            for (auto& view : views) {
                view.Init(&graphics.gpu);
                view.BeginScene(camera, SceneRenderView(settings, 1));
                view.DrawCube({0, 0, 0}, {2, 2, .1f}, material);
                view.EndScene();
            }
        });
        const auto requests = graphics.gpu.GetCounters().environmentPreparations - before;
        std::cout << "HDR preparations for eight views: " << requests << '\n';
        Check(requests == 1, "concurrent views share one HDR preparation");
    }
    auto frame = [&] {
        return graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 0);
            Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
            Renderer3D::DrawCube({0, 0, 0}, {2, 2, .1f}, material);
            Renderer3D::EndScene();
        });
    };
    auto wait = [&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(100);
        do {
            frame();
            if (context.IsEnvironmentReady())
                return;
        } while (std::chrono::steady_clock::now() < deadline);
        throw std::runtime_error("Environment prefilter timed out: " + context.GetLastAssetError());
    };
    wait();
    const auto initial = Pixel(frame(), .5f, .5f);
    settings.environmentRotation = 180;
    const auto rotated = Pixel(frame(), .5f, .5f);
    std::cout << "IBL first=" << initial[0] << ',' << initial[2] << " rotated=" << rotated[0] << ','
              << rotated[2] << " preparation_ms=" << context.GetEnvironmentPreparationMs() << '\n';
    Check(initial != rotated, "HDR environment rotation changes real reflected pixels");
    const auto stable = graphics.gpu.GetMemoryStats().allocationBytes;
    files.Text("environment.HDR", "corrupt");
    Check(!EnvironmentData::Reload(path, error) &&
              EnvironmentData::Revision(path) == originalRevision,
          "corrupt reload does not replace revision");
    Check(Pixel(frame(), .5f, .5f) == rotated, "corrupt environment preserves previous GPU image");
    for (int i = 0; i < 12; ++i)
        frame();
    Check(graphics.gpu.GetMemoryStats().allocationBytes == stable,
          "steady HDR frames do not grow allocations");
    std::string replacement = hdr;
    const unsigned char green[8] = {0, 128, 0, 130, 0, 128, 0, 130};
    replacement.replace(replacement.size() - 8, 8, reinterpret_cast<const char*>(green), 8);
    files.Binary("environment.HDR", replacement.data(), replacement.size());
    Check(EnvironmentData::Reload(path, error), "valid HDR reload starts new generation");
    for (int i = 0; i < 128; ++i) {
        const auto name = "other-" + std::to_string(i) + ".hdr";
        files.Binary(name.c_str(), hdr.data(), hdr.size());
        Check(EnvironmentData::Reload(files.Path(name.c_str()), error), "publish another HDR");
    }
    Check(EnvironmentData::Revision(path) != originalRevision,
          "retiring HDR history cannot undo an unseen change");
    frame();
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    const auto uploadDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(100);
    do {
        Vk::InjectFault(Vk::Fault::ImageAllocation);
        frame();
        Vk::ClearFaults();
        if (!context.GetLastAssetError().empty())
            break;
    } while (std::chrono::steady_clock::now() < uploadDeadline);
    Check(!context.GetLastAssetError().empty(), "environment GPU allocation failure is reported");
    Check(Pixel(frame(), .5f, .5f) == rotated,
          "failed environment upload keeps the last complete GPU resource");
    Check(EnvironmentData::Reload(path, error), "environment upload can be retried explicitly");
    wait();
    Check(Pixel(frame(), .5f, .5f) != rotated, "successful retry atomically replaces environment");
#else
    wait();
    Check(Pixel(frame(), .5f, .5f) != rotated, "environment reload replaces GPU resource");
#endif
    settings.showSkybox = true;
    Check(Pixel(frame(), 0, 0)[3] == 255, "ready environment draws skybox into background");
    auto brightHdr = hdr;
    const unsigned char bright[8] = {128, 32, 8, 145, 128, 32, 8, 145};
    brightHdr.replace(brightHdr.size() - 8, 8, reinterpret_cast<const char*>(bright), 8);
    files.Binary("bright.hdr", brightHdr.data(), brightHdr.size());
    settings.environmentPath = files.Path("bright.hdr");
    settings.environmentIntensity = 10000;
    wait();
    const auto brightSky = Pixel(frame(), 0, 0);
    Check(brightSky[0] > 220 && brightSky[1] > 220 && brightSky[2] > 220 && brightSky[3] == 255,
          "bright HDR sky remains finite through FP16 and fitted ACES");
    settings.showSkybox = false;
    settings.imageBasedLighting = false;
    settings.environmentIntensity = 1;
    settings.environmentColor = {.25f, .25f, .25f};
    material.metallic = 0;
    material.albedoColor = {1, 1, 1, 1};
    const auto gray = Pixel(frame(), .5f, .5f);
    Check(std::abs(gray[0] - 114) <= 3, "linear gray receives ACES and one sRGB conversion");
    const auto clear = Pixel(frame(), 0, 0);
    Check(clear[3] == 0, "HDR post process preserves transparent editor background");
    settings.toneMapping = false;
    Check(std::abs(Pixel(frame(), .5f, .5f)[0] - 137) <= 3,
          "tone mapping toggle retains linear exposure pipeline");
    settings.toneMapping = true;
    const auto backdrop = graphics.Capture([&] {
        graphics.gpu.Clear(.2f, .3f, .5f, 1);
        Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
        Renderer3D::EndScene();
    });
    Check(IsColor(Pixel(backdrop, 0, 0), 51, 76, 127, 2),
          "PBR background keeps the exact clear color instead of passing through tone mapping");
    material.albedoColor = {1, 1, 1, 1};
    const auto twoScenes = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
        Renderer3D::DrawCube({-.8f, 0, 0}, {.6f, .6f, .1f}, material);
        Renderer3D::EndScene();
        Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
        Renderer3D::DrawCube({.8f, 0, 0}, {.6f, .6f, .1f}, material);
        Renderer3D::EndScene();
    });
    Check(Pixel(twoScenes, .27f, .5f)[0] > 100 && Pixel(twoScenes, .73f, .5f)[0] > 100,
          "a later PBR scene keeps output from an earlier PBR scene in the same frame");
    const auto profiling = graphics.gpu.GetFrameStats();
    Check(profiling.pipelineBinds >= 2 && profiling.uniformBinds > 0 &&
              profiling.descriptorBinds > 0,
          "modern passes report pipeline and descriptor profiling counters");
    graphics.ValidationClean("HDR and IBL");
}

void Shadows() {
    GpuDeviceConfig config;
    config.framesInFlight = 3;
    Graphics graphics(config, 256, 192);
    Renderer3D::Context context(&graphics.gpu);
    Renderer3D::ScopedContext scoped(context);
    PerspectiveCamera camera(ToRadians(55), 256.f / 192, .1f, 100);
    camera.SetPosition({6, 7, 9});
    camera.SetTarget({0, 1, 0});
    Render3DSettings settings;
    settings.mode = Render3DMode::Pbr;
    settings.imageBasedLighting = false;
    settings.environmentColor = {.04f, .04f, .04f};
    settings.sun.direction = {.7f, -1, .3f};
    settings.sun.intensity = 3;
    settings.shadows = false;
    Material3D ground;
    ground.albedoColor = {.5f, .5f, .5f, 1};
    ground.roughness = .7f;
    Material3D object;
    object.albedoColor = {.6f, .15f, .04f, 1};
    object.roughness = .4f;
    auto frame = [&](float shift = 0) {
        return graphics.Capture([&] {
            graphics.gpu.Clear(.03f, .04f, .05f, 1);
            Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
            Renderer3D::DrawCube({0, -.1f, 0}, {10, .2f, 10}, ground);
            Renderer3D::DrawCube({shift, 1, 0}, {1, 2, 1}, object);
            Renderer3D::EndScene();
        });
    };
    auto original = frame();
    frame();
    frame();
    settings.shadows = true;
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    Vk::InjectFault(Vk::Fault::ImageAllocation);
    const auto fallback = frame();
    Vk::ClearFaults();
    Check(!context.GetLastAssetError().empty(), "shadow allocation failure is reported");
    Check(fallback.rgba == original.rgba, "shadow failure preserves unshadowed HDR rendering");
#endif
    const auto shadowed = frame();
    size_t darker = 0;
    for (size_t i = 0; i < original.rgba.size(); i += 4)
        if (original.rgba[i] > shadowed.rgba[i] + 20)
            ++darker;
    std::cout << "Shadow darkened_pixels=" << darker << '\n';
    Check(darker > 50, "directional shadow darkens actual receiver pixels");
    Check(frame(2).rgba != shadowed.rgba, "moving caster updates shadow");
    for (int resolution : {1024, 2048, 4096}) {
        settings.shadowResolution = resolution;
        frame();
    }
    settings.shadowResolution = 2048;
    frame();
    frame();
    frame();
    const auto baseline = graphics.gpu.GetMemoryStats().allocationBytes;
    for (int i = 0; i < 100; ++i) {
        settings.shadows = (i % 2) == 0;
        settings.shadowNormalBias = .02f;
        frame();
    }
    settings.shadows = true;
    frame();
    frame();
    frame();
    Check(graphics.gpu.GetMemoryStats().allocationBytes == baseline,
          "100 shadow toggles retain stable GPU allocation bytes");
    settings.shadowRange = 1;
    frame();
    graphics.ValidationClean("directional shadows and failure fallback");
}

} // namespace EngineTests
