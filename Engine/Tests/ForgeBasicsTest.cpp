#include "ForgeTestSupport.hpp"

namespace ForgeTests {

void Diagnostics() {
#if defined(_WIN32)
    const auto path = std::filesystem::path("LuxForge.log");
    const std::unique_ptr<FILE, decltype(&std::fclose)> busyLog(
        _wfsopen(path.c_str(), L"ab", _SH_DENYWR), &std::fclose);
#endif
    Session first;
    Check(first.ok, "diagnostic device starts");
    if (!first.ok)
        return;
    const auto baseline = first.gpu.GetMemoryStats();
    GpuBuffer buffer;
    Check(buffer.Initialize(&first.gpu, BufferType::Vertex, 4096), "diagnostic buffer created");
    const auto allocated = first.gpu.GetMemoryStats();
    Check(allocated.liveBuffers == baseline.liveBuffers + 1 &&
              allocated.allocationBytes >= baseline.allocationBytes + 4096,
          "GPU buffer payload and live count are reported");
    const std::array<uint8, 64> payload{};
    Check(buffer.SetData(payload.data(), 64), "diagnostic upload outside a frame");
    GpuTexture texture;
    Check(Begin(first.window, first.gpu) && first.gpu.Clear(0, 0, 0, 1) &&
              buffer.SetData(payload.data(), 64) && buffer.SetData(payload.data(), 16, 64) &&
              !buffer.SetData(payload.data(), 64, 4095) &&
              texture.Initialize(&first.gpu, 4, 4, payload.data(), TextureFilter::Linear,
                                 TextureColorSpace::Linear, {.mipmaps = true}),
          "upload diagnostic frame records buffer updates and a mipmapped texture");
    const auto activeUploads = first.gpu.GetFrameStats();
    Check(activeUploads.uploadBytes == 64 + 16 + 64 + 16 + 4 && activeUploads.submissions == 0 &&
              activeUploads.drawCalls == 0,
          "active frame reports uploads without waiting for a draw or submission");
    Check(first.gpu.EndFrame(), "upload diagnostic frame submits successfully");
    const auto uploads = first.gpu.GetFrameStats();
    Check(uploads.uploadBytes == 64 + 16 + 64 + 16 + 4,
          "upload bytes count successful buffer ranges and all texture mips in the current frame");
    Check(uploads.uploadCpuMs > 0 && uploads.uploadWaitMs >= 0 &&
              uploads.uploadWaitMs <= uploads.uploadCpuMs &&
              uploads.uploadWaitMs <= uploads.cpuWaitMs,
          "upload waits belong to both CPU upload time and total GPU wait time");
    Check(buffer.SetData(payload.data(), 64) && Begin(first.window, first.gpu) &&
              first.gpu.Clear(0, 0, 0, 1) && first.gpu.EndFrame(),
          "upload metrics test submits a frame without uploads");
    const auto idleUploads = first.gpu.GetFrameStats();
    Check(idleUploads.uploadBytes == 0 && idleUploads.uploadCpuMs == 0 &&
              idleUploads.uploadWaitMs == 0 && idleUploads.cpuWaitMs >= 0,
          "upload metrics are reset per frame and exclude out-of-frame transfers");
    GpuBuffer stream;
    Check(stream.Initialize(&first.gpu, BufferType::StreamVertex, 64) &&
              Begin(first.window, first.gpu) && first.gpu.Clear(0, 0, 0, 1) &&
              stream.SetData(payload.data(), 16, 8) && stream.SetData(payload.data(), 16, 32) &&
              !stream.SetData(payload.data(), 16, 60),
          "streamed vertices accept multiple valid writes and reject out-of-range writes");
    const auto streamedUploads = first.gpu.GetFrameStats();
    Check(streamedUploads.uploadBytes == 32 && streamedUploads.uploadWaitMs == 0 &&
              streamedUploads.submissions == 0 && first.gpu.EndFrame(),
          "mapped writes report their size without waiting for a copy submission");
    stream.Release();
    texture.Release();
    buffer.Release();
    Check(first.gpu.GetMemoryStats().pendingDestructions > 0,
          "deferred buffer release remains visible");
    Check(first.gpu.WaitIdle(), "diagnostic buffers drained");
    const auto released = first.gpu.GetMemoryStats();
    Check(released.liveBuffers == baseline.liveBuffers &&
              released.allocationBytes == baseline.allocationBytes &&
              released.pendingDestructions == 0,
          "buffer memory returns to its baseline after GPU completion");
#if defined(_WIN32)
    const auto library = std::string(SDL_GetBasePath()) + "LuxForge.dll";
#elif defined(__APPLE__)
    const auto library = std::string(SDL_GetBasePath()) + "libLuxForge.dylib";
#else
    const auto library = std::string(SDL_GetBasePath()) + "libLuxForge.so";
#endif
    auto* module = SDL_LoadObject(library.c_str());
    auto emit =
        module
            ? reinterpret_cast<void (*)(int)>(SDL_LoadFunction(module, "LuxForgeTestValidationLog"))
            : nullptr;
    Check(emit != nullptr, "test build exposes the Forge diagnostic log probe");
#if defined(_WIN32) || defined(__linux__)
    const auto pack = module ? reinterpret_cast<uint32 (*)()>(
                                   SDL_LoadFunction(module, "LuxForgeTestRayTrianglePacking"))
                             : nullptr;
    const uint32 packed = pack ? pack() : 0;
    std::printf("  Packed ray vertices %u\n", packed);
    Check(packed == 8, "two indexed updates pack each vertex once and match expanded attributes");
#endif
    if (emit) {
        const auto before = first.gpu.GetCounters();
        emit(-1);
        Check(first.gpu.GetCounters().validationErrors == before.validationErrors,
              "unrelated application errors do not count as validation errors");
        emit(0);
        emit(1);
        const auto after = first.gpu.GetCounters();
        Check(after.validationErrors == before.validationErrors + 1 &&
                  after.validationWarnings == before.validationWarnings + 1,
              "Forge error and warning callbacks reach the engine counters");
        Session second;
        Check(second.ok && second.gpu.GetCounters().validationErrors == 0 &&
                  second.gpu.GetCounters().validationWarnings == 0,
              "a new device does not inherit earlier validation history");
    }
    if (module)
        SDL_UnloadObject(module);
}

void Basics() {
    std::printf("[basics]\n");
    Session s;
    Check(s.ok, "Forge backend starts");
    if (!s.ok)
        return;
    const auto& info = s.gpu.GetInfo();
    std::printf("  device: %s (%s)\n", info.deviceName.c_str(), info.deviceType.c_str());
    Check(info.deviceType.find("Forge") != std::string::npos, "device reports The Forge");
    Check(!info.deviceName.empty(), "device has a name");
    for (int frame = 0; frame < 5; ++frame)
        Check(Begin(s.window, s.gpu) && s.gpu.Clear(0, 0, 0, 1) && s.gpu.EndFrame(),
              "warm-up frame");
    GpuFrameCapture capture;
    Check(CaptureClear(s.window, s.gpu, .2f, .4f, .6f, capture), "clear frame captured");
    Check(capture.width == 320 && capture.height == 240, "capture has window size");
    Check(CentreIs(capture, 51, 102, 153), "clear colour reaches the screen");
    Check(CaptureClear(s.window, s.gpu, 1, .5f, 0, capture), "second colour captured");
    Check(CentreIs(capture, 255, 128, 0), "second clear colour");
    // Every pixel, not just the centre.
    bool uniform = true;
    for (size_t i = 0; i < capture.rgba.size(); i += 4)
        uniform &= Near(capture.rgba[i], 255) && Near(capture.rgba[i + 1], 128) &&
                   Near(capture.rgba[i + 2], 0) && capture.rgba[i + 3] == 255;
    Check(uniform, "whole frame has the clear colour");
}

void Misuse() {
    std::printf("[misuse]\n");
    GpuDevice none;
    Check(!none.Clear(0, 0, 0, 1), "uninitialized clear rejected");
    Check(none.BeginFrame() == GpuDevice::FrameStart::Error, "uninitialized begin rejected");

    Session s;
    if (!s.ok)
        return Check(false, "session for misuse");
    Check(!s.gpu.Clear(0, 0, 0, 1), "clear outside a frame rejected");
    Check(!s.gpu.EndFrame(), "end without begin rejected");
    Check(!s.gpu.SetVSyncInterval(s.gpu.GetInfo().maxVSyncInterval + 1),
          "unsupported VSync interval rejected");
    GpuFrameCapture capture;
    Check(!s.gpu.ReadFrameCapture(capture), "read without capture rejected");
    Check(Begin(s.window, s.gpu), "frame begins");
    Check(s.gpu.BeginFrame() == GpuDevice::FrameStart::Error, "second begin rejected");
    Check(!s.gpu.SetVSync(false), "vsync change inside a frame rejected");
    Check(s.gpu.Clear(0, 0, 1, 1) && s.gpu.EndFrame(), "frame still completes");
    Check(s.gpu.IsReady() && s.gpu.GetStatus() == GpuStatus::Ready,
          "misuse keeps the device usable");
    Check(CaptureClear(s.window, s.gpu, 0, 1, 0, capture) && CentreIs(capture, 0, 255, 0),
          "rendering after misuse");
    GpuBuffer buffer, invalidBuffer;
    GpuTexture texture;
    Mesh3D mesh;
    const std::array<Vec3, 3> positions{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}};
    const std::array<uint32, 3> indices{0, 1, 2}, invalidIndices{0, 1, 5};
    Check(buffer.Initialize(&s.gpu, BufferType::Vertex, 64) && texture.Initialize(&s.gpu, 4, 4) &&
              mesh.Upload(&s.gpu, positions, indices),
          "resource replacements start from valid GPU objects");
    const auto validResources = s.gpu.GetMemoryStats();
    Check(!invalidBuffer.Initialize(&s.gpu, static_cast<BufferType>(99), 64) &&
              !invalidBuffer.IsValid(),
          "invalid buffer types do not create a vertex buffer by default");
    Check(!buffer.Initialize(&s.gpu, BufferType::Vertex, 0) &&
              !buffer.Initialize(&s.gpu, static_cast<BufferType>(99), 64) && buffer.IsValid() &&
              buffer.GetSize() == 64 && buffer.GetType() == BufferType::Vertex,
          "failed buffer replacement keeps its previous handle and type");
    Check(!texture.Initialize(&s.gpu, 0, 4) && !texture.Initialize(nullptr, 4, 4) &&
              texture.IsValid() && texture.GetWidth() == 4 && texture.GetHeight() == 4,
          "failed texture replacement keeps its image and dimensions");
    Check(!mesh.Upload(&s.gpu, positions, invalidIndices) &&
              !mesh.Upload(nullptr, positions, indices) && mesh.IsValid(),
          "failed mesh replacement keeps its previous geometry");
    const auto afterFailedReplacements = s.gpu.GetMemoryStats();
    Check(afterFailedReplacements.liveBuffers == validResources.liveBuffers &&
              afterFailedReplacements.liveTextures == validResources.liveTextures &&
              afterFailedReplacements.allocationBytes == validResources.allocationBytes,
          "failed replacements preserve live allocations without allocating extras");
    Check(buffer.Initialize(&s.gpu, BufferType::Index, 12) && buffer.GetSize() == 12 &&
              buffer.GetType() == BufferType::Index && texture.Initialize(&s.gpu, 8, 4) &&
              texture.GetWidth() == 8 && mesh.Upload(&s.gpu, positions, indices),
          "valid replacements still update their resource handles");
    Window secondWindow;
    Check(secondWindow.Initialize({.title = "Second Forge viewport", .width = 96, .height = 64}),
          "second window initialized");
    GpuDevice second;
    Check(second.Initialize(secondWindow), "second Forge viewport initialized");
    Check(CaptureClear(secondWindow, second, 0, 0, 1, capture) && CentreIs(capture, 0, 0, 255),
          "second viewport renders independently");
    Check(CaptureClear(s.window, s.gpu, 1, 0, 0, capture) && CentreIs(capture, 255, 0, 0),
          "first device remains usable alongside second viewport");
    second.Shutdown();
    Check(second.Initialize(secondWindow) && Begin(secondWindow, second),
          "frame can be abandoned during viewport shutdown");
    second.Shutdown();
    Check(CaptureClear(s.window, s.gpu, 0, 1, 0, capture) && CentreIs(capture, 0, 255, 0),
          "destroying another viewport preserves the shared renderer");
}

void Ownership() {
    std::printf("[ownership]\n");
    Session first(128, 128, {}, true), second(128, 128, {}, true);
    if (!first.ok || !second.ok)
        return Check(false, "sessions for mesh ownership");
    const Vec3 outside[] = {{100, 100, 0}, {101, 100, 0}, {100, 101, 0}};
    const Vec3 centered[] = {{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}};
    const uint32 indices[] = {0, 1, 2};
    Mesh3D foreign, local;
    if (!foreign.Upload(&first.gpu, outside, indices) ||
        !local.Upload(&second.gpu, centered, indices))
        return Check(false, "meshes uploaded to independent devices");
    Renderer3D::Context context(&second.gpu);
    PerspectiveCamera camera(ToRadians(60), 1, .1f, 100);
    camera.SetPosition({0, 0, 4});
    camera.SetTarget({0, 0, 0});
    for (const auto mode : {Render3DMode::Legacy, Render3DMode::Pbr}) {
        Render3DSettings settings;
        settings.mode = mode;
        settings.shadows = false;
        settings.showSkybox = false;
        settings.imageBasedLighting = false;
        if (!Begin(second.window, second.gpu))
            return Check(false, "foreign mesh frame begins");
        Check(second.gpu.RequestFrameCapture() && second.gpu.Clear(0, 0, 1, 1),
              "foreign mesh frame prepared");
        context.BeginScene(camera, SceneRenderView(settings, 1));
        context.DrawMesh(foreign, Mat4{}, Material3D{});
        Check(context.GetStats().meshCount == 0 && context.GetStats().drawCalls == 0,
              "foreign mesh is rejected before recording");
        context.EndScene();
        GpuFrameCapture capture;
        Check(second.gpu.EndFrame() && second.gpu.ReadFrameCapture(capture) &&
                  CentreIs(capture, 0, 0, 255),
              "foreign mesh cannot alias the current device's buffers");
        if (!Begin(second.window, second.gpu))
            return Check(false, "local mesh frame begins");
        Check(second.gpu.RequestFrameCapture() && second.gpu.Clear(0, 0, 1, 1),
              "local mesh frame prepared");
        context.BeginScene(camera, SceneRenderView(settings, 1));
        context.DrawMesh(local, Mat4{}, Material3D{});
        Check(context.GetStats().meshCount == 1, "local mesh remains accepted");
        context.EndScene();
        const bool captured = second.gpu.EndFrame() && second.gpu.ReadFrameCapture(capture);
        Check(captured, "local mesh frame captured");
        if (captured) {
            const auto pixel =
                (static_cast<size_t>(capture.height / 2) * capture.width + capture.width / 2) * 4;
            Check(capture.rgba[pixel] > 16 && capture.rgba[pixel + 1] > 16,
                  "local mesh still reaches the screen");
        }
    }
}

void Resizing() {
    std::printf("[resize]\n");
    Session s;
    if (!s.ok)
        return Check(false, "session for resize");
    const uint32 sizes[][2] = {{400, 300}, {64, 48}, {1, 1}, {800, 600}, {333, 177}, {320, 240}};
    for (const auto& size : sizes) {
        Check(s.window.SetSize(size[0], size[1]), "window resized");
        s.window.PollEvents();
        uint32 fw = 0, fh = 0;
        s.window.GetFramebufferSize(fw, fh);
        GpuFrameCapture capture;
        // No NotifyResize on purpose: the backend must follow the window by itself.
        Check(CaptureClear(s.window, s.gpu, .1f, .9f, .3f, capture), "frame after resize");
        std::printf("  window %ux%u framebuffer %ux%u capture %ux%u\n", size[0], size[1], fw, fh,
                    capture.width, capture.height);
        Check(capture.width == fw && capture.height == fh, "swap chain follows the framebuffer");
        Check(CentreIs(capture, 26, 230, 77), "clear after resize");
    }
    if (std::string(SDL_GetCurrentVideoDriver()) == "wayland") {
        std::printf("  minimize/restore subcase not run: Wayland requires compositor/user "
                    "activation to restore a minimized window\n");
        return;
    }
    SDL_MinimizeWindow(s.window.GetNativeHandle());
    for (int i = 0; i < 50 && !s.window.IsMinimized(); ++i) {
        s.window.PollEvents();
        SDL_Delay(10);
    }
    if (s.window.IsMinimized()) {
        Check(s.gpu.BeginFrame() == GpuDevice::FrameStart::Skipped, "minimized frame skipped");
        Check(RestoreForCapture(s.window), "minimized window restore completes");
        GpuFrameCapture capture;
        Check(CaptureClear(s.window, s.gpu, .5f, .5f, .5f, capture) &&
                  CentreIs(capture, 128, 128, 128),
              "rendering after restore");
    } else {
        std::printf("  (window manager did not minimize; skipped)\n");
    }
}

void Lifecycle() {
    std::printf("[lifecycle]\n");
    Window window;
    WindowProps props;
    props.width = 200;
    props.height = 150;
    props.vulkan = false;
    if (!window.Initialize(props))
        return Check(false, "window for lifecycle");
    constexpr uint32 frameCounts[] = {1, 2, 3, 4, 8};
    const std::array<RenderVertex, 3> triangle{{{{-1, -1, 0}, {1, 0, 0, 1}, {0, 0}},
                                                {{3, -1, 0}, {1, 0, 0, 1}, {0, 0}},
                                                {{-1, 3, 0}, {1, 0, 0, 1}, {0, 0}}}};
    for (int round = 0; round < 5; ++round) {
        GpuDevice gpu;
        GpuDeviceConfig config;
        config.framesInFlight = frameCounts[round];
        Check(gpu.Initialize(window, config), "re-initialize on the same window");
        Check(gpu.GetInfo().framesInFlight == config.framesInFlight,
              "requested frame count retained");
        Check(RestoreForCapture(window), "lifecycle window restored for capture");
        GpuFrameCapture capture;
        const float shade = round / 4.f;
        Check(CaptureClear(window, gpu, shade, shade, shade, capture), "capture after re-init");
        const int expected = static_cast<int>(shade * 255.f + .5f);
        Check(CentreIs(capture, expected, expected, expected), "colour after re-init");
        for (uint32 slot = 0; slot < config.framesInFlight; ++slot)
            Check(gpu.RequestFrameCapture() && Begin(window, gpu) && gpu.Clear(0, 0, 0, 1) &&
                      gpu.DrawTriangles(triangle, Mat4{}) && gpu.EndFrame() &&
                      gpu.ReadFrameCapture(capture) && CentreIs(capture, 255, 0, 0),
                  "draw constants work on every frame slot");
        if (round % 2)
            gpu.Shutdown(); // explicit; even rounds rely on the destructor
    }
    GpuDevice same;
    Check(same.Initialize(window), "start again");
    same.Shutdown();
    Check(same.Initialize(window), "same GpuDevice starts after Shutdown");
    Check(RestoreForCapture(window), "restarted window restored for capture");
    GpuFrameCapture capture;
    Check(CaptureClear(window, same, 0, 0, 1, capture) && CentreIs(capture, 0, 0, 255),
          "renders after restart");
    GpuBuffer survivingBuffer;
    Check(survivingBuffer.Initialize(&same, BufferType::Vertex, 64),
          "buffer alive before closing rendering surface");
    Check(Begin(window, same) && same.Clear(0, 0, 0, 1), "window closes with a frame open");
    const auto skipped = same.GetCounters().framesSkipped;
    window.Shutdown();
    Check(!same.IsReady() && same.GetStatus() == GpuStatus::SurfaceLost &&
              same.GetLastFailure() == GpuStatus::SurfaceLost && !same.GetLastError().empty(),
          "window shutdown releases the native rendering surface and reports surface loss");
    Check(same.BeginFrame() == GpuDevice::FrameStart::Error && !same.EndFrame() &&
              same.GetCounters().framesSkipped == skipped && !survivingBuffer.IsValid(),
          "closed surfaces reject frames and invalidate resources");
    Check(window.Initialize(props), "window can be reopened after losing its old surface");
    Check(same.BeginFrame() == GpuDevice::FrameStart::Error,
          "reopening a window never reconnects its old swap chain");
    same.Shutdown();
    Check(same.Initialize(window) && CaptureClear(window, same, 0, 1, 0, capture) &&
              CentreIs(capture, 0, 255, 0),
          "an explicitly restarted device renders on the new window surface");
    same.Shutdown();
    window.Shutdown();

    GpuDevice outlivesWindow;
    {
        Window temporary;
        Check(temporary.Initialize(props) && outlivesWindow.Initialize(temporary),
              "temporary rendering window initializes");
    }
    Check(!outlivesWindow.IsReady() && outlivesWindow.GetStatus() == GpuStatus::SurfaceLost &&
              outlivesWindow.BeginFrame() == GpuDevice::FrameStart::Error,
          "device reports surface loss after the window object is destroyed");
}

void ManyFrames() {
    std::printf("[frames]\n");
    GpuDeviceConfig config;
    config.vsync = false;
    config.framesInFlight = 3;
    Session s(256, 256, config);
    if (!s.ok)
        return Check(false, "session for frames");
    int mismatches = 0;
    for (int frame = 0; frame < 120; ++frame) {
        const int r = (frame * 37) % 256, g = (frame * 91) % 256, b = (frame * 13) % 256;
        GpuFrameCapture capture;
        if (!CaptureClear(s.window, s.gpu, r / 255.f, g / 255.f, b / 255.f, capture)) {
            ++mismatches;
            continue;
        }
        const uint8* p = &capture.rgba[(128 * 256 + 128) * 4];
        if (!Near(p[0], r) || !Near(p[1], g) || !Near(p[2], b))
            ++mismatches;
    }
    std::printf("  120 captured frames, %d mismatches\n", mismatches);
    Check(mismatches == 0, "every captured frame has its own colour");
    // Uncaptured frames at full speed.
    const uint64 before = s.gpu.GetCounters().framesSubmitted;
    const uint64 start = SDL_GetTicks();
    for (int frame = 0; frame < 500; ++frame)
        if (!(Begin(s.window, s.gpu) && s.gpu.Clear(frame % 2, 0, 0, 1) && s.gpu.EndFrame()))
            break;
    const uint64 elapsed = SDL_GetTicks() - start;
    const uint64 frames = s.gpu.GetCounters().framesSubmitted - before;
    std::printf("  %llu frames in %llu ms\n", static_cast<unsigned long long>(frames),
                static_cast<unsigned long long>(elapsed));
    Check(frames == 500, "500 frames without vsync");
    if (s.gpu.GetInfo().maxVSyncInterval >= 2) {
        GpuFrameCapture capture;
        Check(s.gpu.SetVSyncInterval(2) && CaptureClear(s.window, s.gpu, 0, 0, 1, capture) &&
                  CentreIs(capture, 0, 0, 255),
              "the swapchain presents with a two-refresh VSync interval");
    }
    Check(s.gpu.SetVSync(true) && s.gpu.WaitIdle(), "vsync back on, idle");
    Check(s.gpu.GetStatus() == GpuStatus::Ready, "still ready");
}

void Drawing() {
    std::printf("[drawing]\n");
    // A decorated Wayland window may be resized to the compositor's minimum title-bar
    // width after creation. Pixel-exact texture tests use an unmapped readback window.
    GpuDeviceConfig config;
    config.maxFrameVertexBytes = 64ull << 10;
    Session s(64, 64, config, true);
    if (!s.ok)
        return Check(false, "session for drawing");
    const Mat4 pixels = Mat4::Orthographic(0, 64, 64, 0, -1, 1);
    GpuFrameCapture c;

    Check(CaptureFrame(s, c,
                       [&] {
                           auto left = Quad(0, 0, 32, 64, 0, Vec4(1, 0, 0, 1));
                           auto top = Quad(32, 0, 64, 32, 0, Vec4(0, 1, 0, 1));
                           return s.gpu.Clear(0, 0, 0, 1) && s.gpu.DrawTriangles(left, pixels) &&
                                  s.gpu.DrawTriangles(top, pixels);
                       }),
          "solid quads drawn");
    Check(PixelIs(c, 16, 32, 255, 0, 0, "left half red"), "left half red");
    Check(PixelIs(c, 48, 16, 0, 255, 0, "top-right green (y points down)"), "top-right green");
    Check(PixelIs(c, 48, 48, 0, 0, 0, "bottom-right untouched"), "bottom-right black");
    Check(PixelIs(c, 31, 10, 255, 0, 0, "edge pixel 31 inside") &&
              PixelIs(c, 32, 50, 0, 0, 0, "edge pixel 32 outside"),
          "quad edges are pixel exact");
    const auto stats = s.gpu.GetFrameStats();
    Check(stats.drawCalls == 2 && stats.vertexBytes == 12 * sizeof(RenderVertex),
          "frame stats count draws");

    const auto budgetQuad = Quad(0, 0, 1, 1, 0, {1, 1, 1, 1});
    std::vector<RenderVertex> batch;
    for (int i = 0; i < 150; ++i)
        batch.insert(batch.end(), budgetQuad.begin(), budgetQuad.end());
    Check(Begin(s.window, s.gpu), "frame for the cumulative vertex limit");
    Check(s.gpu.DrawTriangles(batch, pixels), "first batch fits the vertex budget");
    Check(!s.gpu.DrawTriangles(batch, pixels) &&
              s.gpu.GetLastError().find("maxFrameVertexBytes") != std::string::npos,
          "a second batch cannot exceed the cumulative vertex budget");
    Check(s.gpu.DrawTriangles(budgetQuad, pixels) && s.gpu.EndFrame() &&
              s.gpu.GetFrameStats().vertexBytes ==
                  (batch.size() + budgetQuad.size()) * sizeof(RenderVertex),
          "a rejected batch preserves the remaining budget and frame submission");
    Check(Begin(s.window, s.gpu) && s.gpu.DrawTriangles(batch, pixels) && s.gpu.EndFrame(),
          "a new frame receives a fresh vertex budget");

    Check(CaptureFrame(s, c,
                       [&] {
                           auto half = Quad(0, 0, 64, 64, 0, Vec4(1, 0, 0, .5f));
                           return s.gpu.Clear(0, 0, 1, 1) && s.gpu.DrawTriangles(half, pixels);
                       }),
          "blended quad drawn");
    Check(PixelIs(c, 32, 32, 128, 0, 128, "50% red over blue", 2), "straight alpha blending");

    const uint8 checker[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    GpuTexture nearest;
    Check(nearest.Initialize(&s.gpu, 2, 2, checker, TextureFilter::Nearest),
          "nearest texture created");
    Check(CaptureFrame(s, c,
                       [&] {
                           auto quad = Quad(0, 0, 64, 64, 0, Vec4(1, 1, 1, 1));
                           return s.gpu.Clear(0, 0, 0, 1) &&
                                  s.gpu.DrawTriangles(quad, pixels, &nearest);
                       }),
          "textured quad drawn");
    Check(PixelIs(c, 8, 8, 255, 0, 0, "texel (0,0) top-left") &&
              PixelIs(c, 56, 8, 0, 255, 0, "texel (1,0)") &&
              PixelIs(c, 8, 56, 0, 0, 255, "texel (0,1)") &&
              PixelIs(c, 56, 56, 255, 255, 255, "texel (1,1)"),
          "nearest texture lands in the right quadrants");
    Check(PixelIs(c, 31, 31, 255, 0, 0, "no filtering at the border"),
          "nearest filter is not blended");

    GpuTexture linear;
    Check(linear.Initialize(&s.gpu, 2, 2, checker, TextureFilter::Linear),
          "linear texture created");
    Check(CaptureFrame(s, c,
                       [&] {
                           auto quad = Quad(0, 0, 64, 64, 0, Vec4(1, 1, 1, 1));
                           return s.gpu.Clear(0, 0, 0, 1) &&
                                  s.gpu.DrawTriangles(quad, pixels, &linear);
                       }),
          "linear textured quad drawn");
    const uint8* mid = Pixel(c, 32, 32);
    std::printf("  linear centre=(%u,%u,%u)\n", mid[0], mid[1], mid[2]);
    Check(mid[0] > 60 && mid[1] > 60 && mid[2] > 60 && mid[0] < 200, "linear filter blends texels");

    const uint8 grey[4] = {128, 128, 128, 255};
    GpuTexture srgb;
    Check(srgb.Initialize(&s.gpu, 1, 1, grey, TextureFilter::Nearest, TextureColorSpace::Srgb),
          "sRGB texture");
    Check(CaptureFrame(s, c,
                       [&] {
                           auto quad = Quad(0, 0, 64, 64, 0, Vec4(1, 1, 1, 1));
                           return s.gpu.Clear(0, 0, 0, 1) &&
                                  s.gpu.DrawTriangles(quad, pixels, &srgb);
                       }),
          "sRGB quad drawn");
    Check(PixelIs(c, 32, 32, 55, 55, 55, "sRGB 128 decodes to linear 0.216", 1), "sRGB decoding");

    // Thin textures (1xN, Nx1): left/right and top/bottom halves.
    const uint8 column[8] = {255, 0, 0, 255, 0, 0, 255, 255}; // 1x2: red over blue
    const uint8 row[8] = {0, 255, 0, 255, 255, 255, 0, 255};  // 2x1: green | yellow
    GpuTexture tall, wide;
    Check(tall.Initialize(&s.gpu, 1, 2, column, TextureFilter::Nearest) &&
              wide.Initialize(&s.gpu, 2, 1, row, TextureFilter::Nearest),
          "1x2 and 2x1 textures");
    Check(CaptureFrame(s, c,
                       [&] {
                           auto left = Quad(0, 0, 32, 64, 0, Vec4(1, 1, 1, 1));
                           auto right = Quad(32, 0, 64, 64, 0, Vec4(1, 1, 1, 1));
                           return s.gpu.Clear(0, 0, 0, 1) &&
                                  s.gpu.DrawTriangles(left, pixels, &tall) &&
                                  s.gpu.DrawTriangles(right, pixels, &wide);
                       }),
          "thin textures drawn");
    Check(c.width == 64 && c.height == 64, "pixel test retains its authored framebuffer size");
    Check(PixelIs(c, 16, 8, 255, 0, 0, "1x2 top") && PixelIs(c, 16, 56, 0, 0, 255, "1x2 bottom") &&
              PixelIs(c, 36, 32, 0, 255, 0, "2x1 left") &&
              PixelIs(c, 60, 32, 255, 255, 0, "2x1 right"),
          "thin textures sample correctly");

    Check(CaptureFrame(s, c,
                       [&] {
                           const auto quad = Quad(0, 0, 64, 64, 0, Vec4(1, 1, 1, 1));
                           return s.gpu.Clear(0, 0, 0, 1) &&
                                  s.gpu.DrawTriangles(quad, pixels, &wide);
                       }),
          "thin texture is reusable in a subsequent frame");
    Check(PixelIs(c, 8, 32, 0, 255, 0, "reused 2x1 left") &&
              PixelIs(c, 56, 32, 255, 255, 0, "reused 2x1 right"),
          "thin texture retains its own texels across frame slots");

    // Depth: z=+0.5 -> depth 0.25 (near), z=-0.5 -> 0.75 (far); LEQUAL keeps the nearest.
    Check(CaptureFrame(s, c,
                       [&] {
                           auto nearQuad = Quad(0, 0, 64, 64, .5f, Vec4(1, 0, 0, 1));
                           auto farQuad = Quad(0, 0, 64, 64, -.5f, Vec4(0, 0, 1, 1));
                           auto nearest2 = Quad(16, 16, 48, 48, .9f, Vec4(0, 1, 0, 1));
                           return s.gpu.Clear(0, 0, 0, 1) &&
                                  s.gpu.DrawTriangles(nearQuad, pixels, nullptr, true) &&
                                  s.gpu.DrawTriangles(farQuad, pixels, nullptr, true) &&
                                  s.gpu.DrawTriangles(nearest2, pixels, nullptr, true);
                       }),
          "depth-tested quads drawn");
    Check(PixelIs(c, 4, 4, 255, 0, 0, "near quad hides far quad"), "depth test rejects farther");
    Check(PixelIs(c, 32, 32, 0, 255, 0, "nearer quad wins"), "depth test accepts nearer");
    Check(CaptureFrame(s, c,
                       [&] {
                           auto farQuad = Quad(0, 0, 64, 64, -.5f, Vec4(0, 0, 1, 1));
                           return s.gpu.Clear(0, 0, 0, 1) &&
                                  s.gpu.DrawTriangles(farQuad, pixels, nullptr, true);
                       }),
          "depth cleared by Clear");
    Check(PixelIs(c, 32, 32, 0, 0, 255, "depth buffer cleared each frame"), "clear resets depth");

    // Misuse around drawing.
    auto quad = Quad(0, 0, 8, 8, 0, Vec4(1, 1, 1, 1));
    Check(!s.gpu.DrawTriangles(quad, pixels), "draw outside a frame rejected");
    Check(Begin(s.window, s.gpu), "frame for misuse");
    std::vector<RenderVertex> two(quad.begin(), quad.begin() + 2);
    Check(!s.gpu.DrawTriangles(two, pixels), "non-triangle vertex count rejected");
    Check(!s.gpu.DrawTriangles({}, pixels), "empty draw rejected");
    GpuTexture doomed;
    Check(doomed.Initialize(&s.gpu, 1, 1, grey), "texture to destroy");
    GpuTexture* doomedPtr = &doomed;
    doomed.Release();
    Check(!s.gpu.DrawTriangles(quad, pixels, doomedPtr), "draw with released texture rejected");
    Check(s.gpu.Clear(0, 0, 0, 1) && s.gpu.DrawTriangles(quad, pixels) && s.gpu.EndFrame(),
          "frame completes after rejected draws");
    Check(s.gpu.GetStatus() == GpuStatus::Ready, "device still ready");
}

void Volume() {
    std::printf("[volume]\n");
    GpuDeviceConfig config;
    config.vsync = false;
    Session s(128, 128, config);
    if (!s.ok)
        return Check(false, "session for volume");
    const Mat4 pixels = Mat4::Orthographic(0, 128, 128, 0, -1, 1);

    // 5000 draws in one frame, each a 1x1 pixel quad.
    GpuFrameCapture c;
    Check(CaptureFrame(s, c,
                       [&] {
                           bool ok = s.gpu.Clear(0, 0, 0, 1);
                           for (int i = 0; i < 5000 && ok; ++i) {
                               const float x = static_cast<float>(i % 100),
                                           y = static_cast<float>(i / 100);
                               auto q = Quad(x, y, x + 1, y + 1, 0, Vec4(1, 1, 0, 1));
                               ok = s.gpu.DrawTriangles(q, pixels);
                           }
                           return ok;
                       }),
          "5000 draws in one frame");
    Check(s.gpu.GetFrameStats().drawCalls == 5000, "draw count");
    Check(PixelIs(c, 99, 49, 255, 255, 0, "last of 5000 draws") &&
              PixelIs(c, 100, 10, 0, 0, 0, "outside"),
          "every small draw landed");

    // One draw of 300k vertices (~14 MB): the vertex ring must grow.
    std::vector<RenderVertex> big;
    big.reserve(300000);
    while (big.size() + 6 <= 300000) {
        auto q = Quad(0, 0, 128, 128, 0, Vec4(0, 1, 1, 1));
        big.insert(big.end(), q.begin(), q.end());
    }
    Check(CaptureFrame(s, c,
                       [&] { return s.gpu.Clear(0, 0, 0, 1) && s.gpu.DrawTriangles(big, pixels); }),
          "300k-vertex draw");
    Check(PixelIs(c, 64, 64, 0, 255, 255, "big draw"), "big draw visible");
    // Mixed: grow the ring in the middle of a frame; earlier draws must survive.
    Check(CaptureFrame(s, c,
                       [&] {
                           auto a = Quad(0, 0, 64, 128, 0, Vec4(1, 0, 0, 1));
                           bool ok = s.gpu.Clear(0, 0, 0, 1) && s.gpu.DrawTriangles(a, pixels);
                           ok = ok && s.gpu.DrawTriangles(big, pixels);
                           ok = ok && s.gpu.DrawTriangles(big, pixels);
                           auto b = Quad(0, 0, 64, 128, 0, Vec4(1, 0, 1, 1));
                           return ok && s.gpu.DrawTriangles(b, pixels);
                       }),
          "ring growth inside a frame");
    Check(PixelIs(c, 32, 64, 255, 0, 255, "draw after growth") &&
              PixelIs(c, 96, 64, 0, 255, 255, "big draws"),
          "draws before and after growth");

    // Texture churn: 300 textures created, drawn and destroyed across frames.
    int failures = 0;
    for (int round = 0; round < 30; ++round) {
        std::vector<GpuTexture> batch(10);
        for (int i = 0; i < 10; ++i) {
            const uint8 px[4] = {static_cast<uint8>(round * 8), static_cast<uint8>(i * 25), 0, 255};
            if (!batch[i].Initialize(&s.gpu, 1, 1, px, TextureFilter::Nearest))
                ++failures;
        }
        if (!Begin(s.window, s.gpu)) {
            ++failures;
            continue;
        }
        bool ok = s.gpu.Clear(0, 0, 0, 1);
        for (int i = 0; i < 10 && ok; ++i) {
            auto q = Quad(i * 12.f, 0, i * 12.f + 12, 12, 0, Vec4(1, 1, 1, 1));
            ok = s.gpu.DrawTriangles(q, pixels, &batch[i]);
        }
        if (!ok || !s.gpu.EndFrame())
            ++failures;
        // batch destroyed here while the frame may still be in flight
    }
    Check(failures == 0, "texture churn without failures");
    for (int i = 0; i < 4; ++i)
        Check(Begin(s.window, s.gpu) && s.gpu.Clear(0, 0, 0, 1) && s.gpu.EndFrame(),
              "drain frames");
    Check(s.gpu.WaitIdle(), "idle");
    const auto memory = s.gpu.GetMemoryStats();
    std::printf("  live textures %u, pending %u\n", memory.liveTextures,
                memory.pendingDestructions);
    Check(memory.liveTextures == 0 && memory.pendingDestructions == 0, "all textures released");

    // Texture outliving its device.
    GpuTexture orphan;
    Check(orphan.Initialize(&s.gpu, 4, 4, nullptr), "orphan texture");
    s.gpu.Shutdown();
    Check(!orphan.IsValid(), "texture invalid after device shutdown");
    orphan.Release();
    Check(true, "orphan release is safe");
}

// Small -> large -> fullscreen, several rounds. Each size draws a pattern (four coloured
// corner quads + a centre quad) and checks it is placed correctly at that resolution.
void Resolutions() {
    std::printf("[resolutions]\n");
    Session s(64, 64);
    if (!s.ok)
        return Check(false, "session for resolutions");
    const uint32 sizes[][2] = {{8, 8},     {64, 48},    {160, 120},  {320, 240},  {640, 480},
                               {800, 600}, {1024, 768}, {1280, 720}, {1600, 900}, {1920, 1080}};
    for (int round = 1; round <= 3; ++round) {
        std::printf("  round %d\n", round);
        for (const auto& size : sizes) {
            s.window.SetSize(size[0], size[1]);
            for (int i = 0; i < 5; ++i) {
                s.window.PollEvents();
                SDL_Delay(5);
            }
            uint32 fw = 0, fh = 0;
            s.window.GetFramebufferSize(fw, fh);
            if (fw != size[0] || fh != size[1])
                std::printf("  (window manager gave %ux%u for %ux%u)\n", fw, fh, size[0], size[1]);
            Check(PatternOk(s, fw, fh, "windowed"), "pattern at window size");
        }
        s.window.SetFullscreen(true);
        bool full = false;
        for (int i = 0; i < 200 && !full; ++i) {
            s.window.PollEvents();
            SDL_Delay(10);
            full = s.window.IsFullscreen();
        }
        for (int i = 0; i < 20; ++i) {
            s.window.PollEvents();
            SDL_Delay(10);
        }
        uint32 fw = 0, fh = 0;
        s.window.GetFramebufferSize(fw, fh);
        Check(full, "fullscreen entered");
        Check(PatternOk(s, fw, fh, "fullscreen"), "pattern in fullscreen");
        // A few frames in fullscreen without capture, then back to a window.
        for (int i = 0; i < 30; ++i)
            Check(Begin(s.window, s.gpu) && s.gpu.Clear(0, 0, 0, 1) && s.gpu.EndFrame(),
                  "fullscreen frame");
        s.window.SetFullscreen(false);
        for (int i = 0; i < 50; ++i) {
            s.window.PollEvents();
            SDL_Delay(10);
        }
        s.window.SetSize(320, 240);
        for (int i = 0; i < 10; ++i) {
            s.window.PollEvents();
            SDL_Delay(5);
        }
        s.window.GetFramebufferSize(fw, fh);
        Check(!s.window.IsFullscreen() && PatternOk(s, fw, fh, "windowed"),
              "pattern after leaving fullscreen");
    }
    Check(s.gpu.GetStatus() == GpuStatus::Ready, "device ready after resolution changes");
}

// The window "breathes": its size follows two sine waves every frame while the clear colour
// cycles through the hue wheel. Every 10th frame is captured and must have the current window
// size and the current colour; a quad pattern is drawn on top and checked at its corners.
void Wobble() {
    std::printf("[wobble] %lld frames\n", g_WobbleFrames);
    GpuDeviceConfig config;
    config.vsync = false;
    Session s(400, 300, config);
    if (!s.ok)
        return Check(false, "session for wobble");
    long long captured = 0, wrongSize = 0, wrongColour = 0, wrongPattern = 0, failedFrames = 0;
    uint32 minW = 1u << 30, maxW = 0, minH = 1u << 30, maxH = 0;
    const uint64 start = SDL_GetTicks();
    for (long long frame = 0; frame < g_WobbleFrames; ++frame) {
        if (frame > 0 && frame % 10000 == 0)
            std::printf("  progress %lld/%lld frames, %llu s: failed %lld, size %lld, colour %lld, "
                        "quad %lld\n",
                        frame, g_WobbleFrames,
                        static_cast<unsigned long long>((SDL_GetTicks() - start) / 1000),
                        failedFrames, wrongSize, wrongColour, wrongPattern);
        const float t = static_cast<float>(std::fmod(frame * 0.05, 2 * 3.14159265358979 * 100.0));
        const uint32 w = static_cast<uint32>(700 + 500 * std::sin(t));
        const uint32 h = static_cast<uint32>(500 + 350 * std::sin(t * 1.37f + 1.0f));
        s.window.SetSize(w, h);
        s.window.PollEvents();
        uint32 fw = 0, fh = 0;
        s.window.GetFramebufferSize(fw, fh);
        minW = std::min(minW, fw), maxW = std::max(maxW, fw), minH = std::min(minH, fh),
        maxH = std::max(maxH, fh);
        float r, g, b;
        HueToRgb(static_cast<float>(std::fmod(frame * 0.013, 1.0)), r, g, b);
        const bool capture = frame % 10 == 0;
        if (capture && !s.gpu.RequestFrameCapture()) {
            ++failedFrames;
            continue;
        }
        if (!Begin(s.window, s.gpu)) {
            ++failedFrames;
            continue;
        }
        const Mat4 pixels =
            Mat4::Orthographic(0, static_cast<float>(fw), static_cast<float>(fh), 0, -1, 1);
        auto corner = Quad(0, 0, 16, 16, 0, Vec4(1 - r, 1 - g, 1 - b, 1));
        bool ok =
            s.gpu.Clear(r, g, b, 1) && s.gpu.DrawTriangles(corner, pixels) && s.gpu.EndFrame();
        if (!ok) {
            ++failedFrames;
            continue;
        }
        if (!capture)
            continue;
        GpuFrameCapture c;
        if (!s.gpu.ReadFrameCapture(c)) {
            ++failedFrames;
            continue;
        }
        ++captured;
        if (c.width != fw || c.height != fh) {
            if (wrongSize++ < 5)
                std::printf("  frame %lld: capture %ux%u, window %ux%u\n", frame, c.width, c.height,
                            fw, fh);
            continue;
        }
        const int er = static_cast<int>(r * 255 + .5f), eg = static_cast<int>(g * 255 + .5f),
                  eb = static_cast<int>(b * 255 + .5f);
        const uint8* centre = Pixel(c, fw / 2, fh / 2);
        if (std::abs(centre[0] - er) > 1 || std::abs(centre[1] - eg) > 1 ||
            std::abs(centre[2] - eb) > 1) {
            if (wrongColour++ < 5)
                std::printf("  frame %lld: centre (%u,%u,%u) expected (%d,%d,%d)\n", frame,
                            centre[0], centre[1], centre[2], er, eg, eb);
        }
        const uint8* tl = Pixel(c, 4, 4);
        if (std::abs(tl[0] - (255 - er)) > 1 || std::abs(tl[1] - (255 - eg)) > 1 ||
            std::abs(tl[2] - (255 - eb)) > 1) {
            if (wrongPattern++ < 5)
                std::printf("  frame %lld: corner quad (%u,%u,%u) expected (%d,%d,%d)\n", frame,
                            tl[0], tl[1], tl[2], 255 - er, 255 - eg, 255 - eb);
        }
    }
    const uint64 elapsed = SDL_GetTicks() - start;
    std::printf("  sizes %u..%u x %u..%u, %lld captures, %llu ms\n", minW, maxW, minH, maxH,
                captured, static_cast<unsigned long long>(elapsed));
    std::printf(
        "  failed frames %lld, wrong size %lld, wrong colour %lld, wrong corner quad %lld\n",
        failedFrames, wrongSize, wrongColour, wrongPattern);
    Check(failedFrames == 0, "wobble: every frame succeeds");
    Check(wrongSize == 0, "wobble: swap chain always matches the window");
    Check(wrongColour == 0, "wobble: clear colour follows every frame");
    Check(wrongPattern == 0, "wobble: drawn quad follows every frame");
    Check(s.gpu.GetStatus() == GpuStatus::Ready, "wobble: device ready");
}

// Lit meshes through the backend's buffers + DrawIndexed, checked against the shading formulas
// of the Vulkan backend's Basic shaders (Lambert + 0.15 ambient, point-light falloff, PBR path).
struct BackendSession {
    Window window;
    Ref<Rhi::RenderBackend> backend;
    bool ok = false;

    BackendSession(uint32 width, uint32 height) {
        WindowProps props;
        props.width = width;
        props.height = height;
        props.title = "LuxEngine Forge mesh verification";
        props.vulkan = false;
        if (!window.Initialize(props))
            return;
        GpuDeviceConfig config;
        backend = Rhi::CreateRenderBackend(config);
        ok = backend && backend->Initialize(window, config);
        if (!ok && backend)
            std::printf("  init failed: %s\n", backend->GetLastError().c_str());
    }

    ~BackendSession() {
        if (backend)
            backend->Shutdown();
        window.Shutdown();
    }

    bool Begin() {
        for (int i = 0; i < 200; ++i) {
            window.PollEvents();
            const auto start = backend->BeginFrame();
            if (start == GpuDevice::FrameStart::Ready)
                return true;
            if (start == GpuDevice::FrameStart::Error)
                return false;
            SDL_Delay(5);
        }
        return false;
    }

    template <class F> bool Capture(GpuFrameCapture& out, F&& draw) {
        if (!backend->RequestFrameCapture() || !Begin())
            return false;
        const bool drawn = draw();
        return backend->EndFrame() && drawn && backend->ReadFrameCapture(out);
    }
};

int Unorm(float v) {
    return static_cast<int>(std::clamp(v, 0.f, 1.f) * 255.f + .5f);
}

void Meshes() {
    std::printf("[meshes]\n");
    BackendSession s(128, 128);
    if (!s.ok)
        return Check(false, "backend session for meshes");
    Rhi::RenderBackend& b = *s.backend;
    CubeMesh cube;
    Check(cube.Create(b), "cube buffers created and filled");
    const Mat4 vp = Mat4::Orthographic(-2, 2, -2, 2, -10, 10);
    const Mat4 identity;
    const Vec4 albedo(.5f, .25f, .125f, 1);
    GpuFrameCapture c;
    auto draw = [&](const GpuLighting* lighting, const Mat4& model, const Vec4& colour,
                    bool pbr = false, CubeMesh* mesh = nullptr) {
        CubeMesh& m = mesh ? *mesh : cube;
        return s.Capture(c, [&] {
            return b.Clear(0, 0, 0, 1) && (!lighting || b.SetLighting(*lighting)) &&
                   b.DrawIndexed(m.vertices, m.indices, 36, vp, model, colour, 0, 0.f, .5f, pbr);
        });
    };
    Check(draw(nullptr, identity, albedo), "mesh without lighting");
    Check(PixelIs(c, 64, 64, Unorm(.5f * .15f), Unorm(.25f * .15f), Unorm(.125f * .15f),
                  "ambient only"),
          "ambient term");
    Check(PixelIs(c, 2, 2, 0, 0, 0, "outside the cube"), "background outside the mesh");
    GpuLighting sun;
    sun.direction = Vec3(0, 0, -1);
    sun.color = Vec3(1, 1, 1);
    sun.intensity = 1;
    Check(draw(&sun, identity, albedo), "mesh with directional light");
    Check(PixelIs(c, 64, 64, Unorm(.5f * 1.15f), Unorm(.25f * 1.15f), Unorm(.125f * 1.15f),
                  "lambert front face"),
          "directional light (Lambert + ambient)");
    GpuLighting side = sun;
    side.direction = Vec3(-1, 0, 0);
    Check(draw(&side, identity, albedo) && PixelIs(c, 64, 64, Unorm(.5f * .15f), Unorm(.25f * .15f),
                                                   Unorm(.125f * .15f), "light parallel to face"),
          "light direction matters");
    GpuPointLight point;
    point.position = Vec3(0, 0, 3);
    point.radius = 10;
    point.color = Vec3(1, 1, 1);
    point.intensity = 1;
    GpuLighting lamp;
    lamp.direction = Vec3(0, 0, -1);
    lamp.intensity = 0;
    lamp.points = std::span<const GpuPointLight>(&point, 1);
    Check(draw(&lamp, identity, albedo) && PixelIs(c, 64, 64, Unorm(.5f * .79f), Unorm(.25f * .79f),
                                                   Unorm(.125f * .79f), "point light", 2),
          "point light falloff");
    Check(draw(&sun, Mat4::Translate(Vec3(1.5f, 0, 0)), albedo), "translated mesh");
    Check(PixelIs(c, 64, 64, 0, 0, 0, "old centre empty") &&
              PixelIs(c, 112, 64, Unorm(.5f * 1.15f), Unorm(.25f * 1.15f), Unorm(.125f * 1.15f),
                      "moved cube"),
          "model matrix applied");
    Check(draw(&sun, Mat4::Scale(Vec3(.5f, .5f, 3.f)), albedo) &&
              PixelIs(c, 64, 64, Unorm(.5f * 1.15f), Unorm(.25f * 1.15f), Unorm(.125f * 1.15f),
                      "scaled cube"),
          "non-uniform scale keeps lighting");
    GpuLighting pbrSun = sun;
    pbrSun.pbr = true;
    pbrSun.camera = Vec3(0, 0, 5);
    Check(draw(&pbrSun, identity, albedo, true), "PBR mesh");
    const uint8* p = Pixel(c, 64, 64);
    std::printf("  PBR centre=(%u,%u,%u)\n", p[0], p[1], p[2]);
    Check(p[0] > p[1] && p[1] > p[2] && p[0] > 60 && p[0] < 255, "PBR shading plausible");
    CubeMesh tinted;
    Check(tinted.Create(b, Vec4(.5f, 1, 1, 1)), "second mesh");
    Check(draw(&sun, identity, albedo, false, &tinted) &&
              PixelIs(c, 64, 64, Unorm(.25f * 1.15f), Unorm(.25f * 1.15f), Unorm(.125f * 1.15f),
                      "vertex colour"),
          "vertex colours multiply albedo");
    Check(s.Begin() && b.Clear(0, 0, 0, 1), "frame for misuse");
    Check(!b.DrawIndexed(cube.vertices, cube.indices, 37, vp, identity, albedo, 0, 0, .5f, false),
          "index count not /3 rejected");
    Check(!b.DrawIndexed(cube.vertices, cube.indices, 39, vp, identity, albedo, 0, 0, .5f, false),
          "index count beyond buffer rejected");
    Check(!b.DrawIndexed(cube.indices, cube.vertices, 36, vp, identity, albedo, 0, 0, .5f, false),
          "swapped buffers rejected");
    Check(!b.DrawIndexed(cube.vertices, 999999, 36, vp, identity, albedo, 0, 0, .5f, false),
          "unknown buffer rejected");
    int lightCalls = 0;
    while (lightCalls < 400 && b.SetLighting(sun))
        ++lightCalls;
    std::printf("  SetLighting calls accepted in one frame: %d\n", lightCalls);
    Check(lightCalls == 255, "SetLighting limit per frame");
    Check(b.EndFrame() && b.GetStatus() == GpuStatus::Ready, "device ready after mesh misuse");
    // Re-upload the same vertex buffer every frame while earlier frames may still read it.
    for (int round = 0; round < 20; ++round) {
        std::vector<RenderVertex> v;
        std::vector<uint32> idx;
        CubeMesh::Build(Vec4(round % 2 ? 1.f : .5f, 1, 1, 1), v, idx);
        Check(b.UpdateBuffer(tinted.vertices, v.data(), uint32(v.size() * sizeof(RenderVertex)), 0),
              "vertex buffer re-uploaded");
        Check(draw(&sun, identity, albedo, false, &tinted) &&
                  PixelIs(c, 64, 64, Unorm((round % 2 ? .5f : .25f) * 1.15f), Unorm(.25f * 1.15f),
                          Unorm(.125f * 1.15f), "re-uploaded mesh"),
              "updated buffer is drawn with the new data");
    }
    // Partial update at an offset (only the front face's 4 vertices get green).
    {
        std::vector<RenderVertex> v;
        std::vector<uint32> idx;
        CubeMesh::Build(Vec4(0, 1, 0, 1), v, idx);
        Check(b.UpdateBuffer(tinted.vertices, v.data(), 4 * sizeof(RenderVertex), 0),
              "partial update");
        Check(!b.UpdateBuffer(tinted.vertices, v.data(), 24 * sizeof(RenderVertex),
                              sizeof(RenderVertex)),
              "update past the end rejected");
        Check(draw(&sun, identity, albedo, false, &tinted) &&
                  PixelIs(c, 64, 64, 0, Unorm(.25f * 1.15f), 0, "front face green"),
              "partial buffer update");
    }
    std::vector<CubeMesh> many(50);
    int created = 0;
    for (auto& m : many)
        created += m.Create(b) ? 1 : 0;
    Check(created == 50, "50 meshes");
    for (int frame = 0; frame < 10; ++frame) {
        bool ok = s.Begin() && b.Clear(0, 0, 0, 1) && b.SetLighting(sun);
        for (int i = 0; i < 2000 && ok; ++i) {
            const auto& m = many[i % 50];
            ok = b.DrawIndexed(m.vertices, m.indices, 36, vp,
                               Mat4::Translate(Vec3((i % 40) * .1f - 2, (i / 40) * .08f - 2, 0)) *
                                   Mat4::Scale(Vec3(.05f, .05f, .05f)),
                               albedo, 0, 0, .5f, false);
        }
        Check(ok && b.EndFrame(), "2000 mesh draws per frame");
    }
    many.clear(); // destroyed while frames are in flight
    for (int i = 0; i < 4; ++i)
        s.Begin() && b.Clear(0, 0, 0, 1) && b.EndFrame();
    Check(b.WaitIdle() && b.GetStatus() == GpuStatus::Ready, "buffers released while in flight");
}

// Endurance: g_FramesPerSize frames at each window size (and fullscreen). Every frame clears
// to a cycling colour and draws a moving solid quad, a textured quad and a depth-tested quad;
// every g_CaptureEvery-th frame is read back and checked pixel by pixel at known points.

} // namespace ForgeTests
