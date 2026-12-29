#include "EngineTestSupport.hpp"

namespace EngineTests {

void PresentCompletion() {
    GpuDeviceConfig config;
    config.validation = GpuValidation::Synchronization;
    config.framesInFlight = 3;
    Graphics graphics(config, 160, 120);
    auto& gpu = graphics.gpu;
    const bool supported = gpu.GetInfo().presentFences;
    const auto capture = [&] {
        graphics.Capture([&] { Check(gpu.Clear(.2f, .4f, .6f, 1), "clear"); });
        graphics.ValidationClean("present-completion capture");
    };
    for (int frame = 0; frame < 8; ++frame)
        capture();
    Check(gpu.WaitIdle(), "explicit idle waits for pending presentation resources");
    if (supported) {
        Check(gpu.GetCounters().presentFencesSubmitted == 8 &&
                  gpu.GetCounters().presentFencesWaited == 8,
              "every queued present is independently observed complete across frame-slot reuse");
        for (int index = 0; index < 4; ++index) {
            Check(graphics.window.SetSize(180 + index * 20, 140 + index * 10), "resize");
            gpu.NotifyResize();
            capture();
        }
        Check(gpu.WaitIdle() &&
                  gpu.GetCounters().presentFencesSubmitted == gpu.GetCounters().presentFencesWaited,
              "swapchain recreation drains all old presentation payloads");
    } else {
        Check(gpu.GetCounters().presentFencesSubmitted == 0 &&
                  gpu.GetCounters().presentFencesWaited == 0,
              "unsupported devices retain the legacy path without unsubmitted fences");
    }
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    if (supported) {
        const auto before = gpu.GetCounters();
        Check(graphics.Begin() && gpu.Clear(.3f, .2f, .1f, 1), "queued out-of-date frame begins");
        Vk::InjectFault(Vk::Fault::PresentOutOfDate);
        Check(gpu.EndFrame(), "queued out-of-date present completes the graphics submission");
        Vk::ClearFaults();
        Check(gpu.GetCounters().presentFencesSubmitted == before.presentFencesSubmitted + 1,
              "a real enqueue retains its fence even when the WSI result is out-of-date");
        graphics.ValidationClean("queued out-of-date present");
        capture();
        Check(gpu.GetCounters().presentFencesWaited >= before.presentFencesSubmitted + 1,
              "out-of-date recreation observes the old fence before destroying its swapchain");

        const auto queuedBeforeFailure = gpu.GetCounters().presentFencesSubmitted;
        Check(graphics.Begin() && gpu.Clear(0, 0, 0, 1), "unqueued present failure begins");
        Vk::InjectFault(Vk::Fault::PresentOutOfHostMemory);
        Check(!gpu.EndFrame() && !gpu.IsReady() && gpu.GetLastFailure() == GpuStatus::OutOfMemory &&
                  gpu.GetCounters().presentFencesSubmitted == queuedBeforeFailure,
              "a skipped OOM present never owns an unsignaled fence and retires the device");
        Vk::ClearFaults();
        graphics.ValidationClean("unqueued present allocation failure before shutdown");
        gpu.Shutdown();
        Check(gpu.Initialize(graphics.window, config),
              "shutdown after an unqueued OOM never waits on its unsubmitted fence");
        capture();
        Check(graphics.Begin() && gpu.Clear(0, 0, 0, 1), "lost-device frame begins");
        Vk::InjectFault(Vk::Fault::DeviceLost);
        Check(!gpu.EndFrame() && gpu.GetStatus() == GpuStatus::DeviceLost,
              "device loss before present does not create a pending presentation fence");
        Vk::ClearFaults();
        graphics.ValidationClean("lost device before shutdown");
        gpu.Shutdown();
        Check(gpu.Initialize(graphics.window, config), "lost-device present cleanup permits reuse");
        capture();

        graphics.ValidationClean("supported present path before partial initialization");
        gpu.Shutdown();
        Vk::InjectFault(Vk::Fault::PresentFenceAllocation, 1, 1);
        Check(!gpu.Initialize(graphics.window, config),
              "partial present-fence allocation failure is reported");
        graphics.ValidationClean("partial present-fence initialization cleanup");
        Vk::ClearFaults();
        Check(gpu.Initialize(graphics.window, config),
              "partial initialization releases already-created unsignaled fences safely");
        capture();
    }
    graphics.ValidationClean("present-completion phases before unsupported reinitialization");
    gpu.Shutdown();
    Vk::InjectFault(Vk::Fault::PresentFencesUnsupported);
    Check(gpu.Initialize(graphics.window, config) && !gpu.GetInfo().presentFences,
          "unsupported-feature fallback omits the feature chain and all present fences");
    Vk::ClearFaults();
    capture();
    Check(gpu.WaitIdle() && gpu.GetCounters().presentFencesSubmitted == 0 &&
              gpu.GetCounters().presentFencesWaited == 0,
          "the legacy fallback presents and shuts down without waiting on nonexistent fences");
#endif
    graphics.ValidationClean("present-completion lifetime and failure boundaries");
}

// A renderer/window may be closed while another continues presenting. Exercise both matching
// and mixed validation configurations, failed initialization, and reuse after a peer shuts down.
void MultiDeviceLifetime() {
    GpuDeviceConfig config;
    config.validation = GpuValidation::Off;
    Graphics first(config, 160, 120);
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    Check(Vk::GetInstanceLifetimeCounters().instances == 1 &&
              Vk::GetInstanceLifetimeCounters().devices == 1,
          "first device owns one live instance");
#endif
    Window secondWindow, thirdWindow;
    WindowProps props;
    props.width = 160;
    props.height = 120;
    props.vulkan = true;
    props.hidden = true;
    Check(secondWindow.Initialize(props) && thirdWindow.Initialize(props), "peer windows created");
    GpuDevice second, third;
    config.validation = GpuValidation::On;
    Check(second.Initialize(secondWindow, config), "validation peer initialized");
    config.validation = GpuValidation::Synchronization;
    Check(third.Initialize(thirdWindow, config), "synchronization peer initialized");
    {
        Files files;
        const auto path = files.Path("peer-cache.bmp");
        auto* surface = SDL_CreateSurface(2, 2, SDL_PIXELFORMAT_RGBA32);
        Check(surface != nullptr, "peer cache fixture surface created");
        const bool saved = SDL_SaveBMP(surface, path.c_str());
        SDL_DestroySurface(surface);
        Check(saved, "peer cache fixture saved");
        const auto initialCount = AssetManager::GetCachedTextureCount();
        const auto initialBytes = AssetManager::GetTextureCacheMemoryBytes();
        const auto local = AssetManager::LoadTexture(path, &first.gpu);
        const auto peer = AssetManager::LoadTexture(path, &second);
        Check(local && peer && local != peer, "textures belong to their own device");
        Check(AssetManager::LoadTexture(path, &first.gpu) == local &&
                  AssetManager::LoadTexture(path, &second) == peer &&
                  AssetManager::GetCachedTextureCount() == initialCount + 2 &&
                  AssetManager::GetTextureCacheMemoryBytes() == initialBytes + 32,
              "peer requests preserve both cached textures and count both allocations");
        namespace fs = std::filesystem;
        const auto original = files.root / "original.bmp";
        const auto stamp = fs::last_write_time(path);
        const auto revision = AssetManager::GetTextureRevision(path);
        fs::rename(path, original);
        const std::vector<uint8> invalid(static_cast<size_t>(fs::file_size(original)), 0);
        files.Binary("peer-cache.bmp", invalid.data(), invalid.size());
        fs::last_write_time(path, stamp);
        Check(fs::file_size(path) == fs::file_size(original) && fs::last_write_time(path) == stamp,
              "the corrupt replacement preserves size and modification time");
        Check(!AssetManager::LoadTexture(path, &first.gpu) &&
                  !AssetManager::LoadTexture(path, &second) && local->IsValid() &&
                  peer->IsValid() && AssetManager::GetTextureRevision(path) == revision,
              "a corrupt replacement rejects stale hits but preserves both live textures");
        fs::rename(path, files.root / "rejected.bmp");
        fs::copy_file(original, path);
        fs::last_write_time(path, stamp);
        const auto repaired = AssetManager::LoadTexture(path, &first.gpu);
        const auto repairedPeer = AssetManager::LoadTexture(path, &second);
        Check(repaired && repairedPeer && repaired != local && repairedPeer != peer &&
                  repaired != repairedPeer && AssetManager::GetTextureRevision(path) != revision &&
                  AssetManager::LoadTexture(path, &first.gpu) == repaired &&
                  AssetManager::LoadTexture(path, &second) == repairedPeer &&
                  AssetManager::GetCachedTextureCount() == initialCount + 2 &&
                  AssetManager::GetTextureCacheMemoryBytes() == initialBytes + 32,
              "a repaired image bypasses the failure cache and replaces both device entries once");
        AssetManager::UnloadTexture(path);
        Check(!AssetManager::HasTexture(path) && local->IsValid() && peer->IsValid() &&
                  AssetManager::GetCachedTextureCount() == initialCount &&
                  AssetManager::GetTextureCacheMemoryBytes() == initialBytes,
              "unloading a path releases both cache entries while clients keep their textures");

        const auto previousBudget = AssetManager::GetCacheMemoryBudget();
        const auto initialTotal = AssetManager::GetTotalCacheMemoryBytes();
        const auto storageBytes = local->GetStorageBytes();
        AssetManager::SetCacheMemoryBudget(1);
        const auto oversized = AssetManager::LoadTexture(path, &first.gpu);
        Check(oversized && oversized->IsValid() && !AssetManager::HasTexture(path),
              "a texture larger than the cache budget is returned without retention");
        AssetManager::SetCacheMemoryBudget(initialTotal + storageBytes);
        auto retained = AssetManager::LoadTexture(path, &first.gpu);
        const auto excess = AssetManager::LoadTexture(path, &second);
        Check(retained && excess && excess->IsValid() &&
                  AssetManager::LoadTexture(path, &first.gpu) == retained &&
                  AssetManager::GetTotalCacheMemoryBytes() == initialTotal + storageBytes,
              "a texture that cannot displace a live entry is returned without retention");
        retained.reset();
        const auto replacement = AssetManager::LoadTexture(path, &second);
        Check(replacement && replacement != excess &&
                  AssetManager::LoadTexture(path, &second) == replacement &&
                  AssetManager::GetTotalCacheMemoryBytes() == initialTotal + storageBytes,
              "an unused entry can be evicted to admit a texture from another device");
        AssetManager::UnloadTexture(path);
        AssetManager::SetCacheMemoryBudget(previousBudget);
    }
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    const auto cohortInstances = Vk::GetInstanceLifetimeCounters().instances;
    Check(cohortInstances <= 3 && Vk::GetInstanceLifetimeCounters().devices == 3,
          "configuration variants share a bounded instance cohort");
    if (second.GetInfo().validation && third.GetInfo().synchronizationValidation)
        Check(cohortInstances == 3,
              "off, on and synchronization validation use distinct instances");
#endif
    auto render = [](GpuDevice& gpu) {
        Check(gpu.RequestFrameCapture(), "peer capture requested");
        bool begun = false;
        for (int attempt = 0; attempt < 12 && !begun; ++attempt) {
            const auto result = gpu.BeginFrame();
            Check(result != GpuDevice::FrameStart::Error, "peer remains usable");
            begun = result == GpuDevice::FrameStart::Ready;
            if (!begun)
                SDL_Delay(5);
        }
        Check(begun && gpu.Clear(.25f, .5f, .75f, 1) && gpu.EndFrame(), "peer frame presented");
        GpuFrameCapture capture;
        Check(gpu.ReadFrameCapture(capture) && !capture.rgba.empty(), "peer frame read back");
        Check(gpu.GetCounters().validationErrors == 0, "peer validation stays clean");
    };
    render(first.gpu);
    render(second);
    render(third);
    {
        Files files;
        const auto path = files.Path("retired.bmp");
        const auto next = files.Path("admitted.bmp");
        auto* surface = SDL_CreateSurface(2, 2, SDL_PIXELFORMAT_RGBA32);
        Check(surface && SDL_SaveBMP(surface, path.c_str()) && SDL_SaveBMP(surface, next.c_str()),
              "prepare textures for the device retirement check");
        SDL_DestroySurface(surface);
        const auto initial = AssetManager::GetCachedTextureCount();
        const auto bytes = AssetManager::GetTextureCacheMemoryBytes();
        const auto budget = AssetManager::GetCacheMemoryBudget();
        const auto local = AssetManager::LoadTexture(path, &first.gpu);
        const auto peer = AssetManager::LoadTexture(path, &second);
        Check(local && peer, "both devices cache the same image");
        const auto size = local->GetStorageBytes();
        AssetManager::SetCacheMemoryBudget(AssetManager::GetTotalCacheMemoryBytes());
        second.Shutdown();
        Check(!peer->IsValid() && local->IsValid() &&
                  AssetManager::GetCachedTextureCount() == initial + 1 &&
                  AssetManager::GetTextureCacheMemoryBytes() == bytes + size,
              "a retained wrapper cannot keep a retired device in the texture budget");
        const auto added = AssetManager::LoadTexture(next, &first.gpu);
        Check(added && AssetManager::LoadTexture(next, &first.gpu) == added &&
                  AssetManager::LoadTexture(path, &first.gpu) == local,
              "the live device reuses the freed budget without evicting a pinned image");
        AssetManager::SetCacheMemoryBudget(budget);
        AssetManager::UnloadTexture(path);
        AssetManager::UnloadTexture(next);
    }
    render(first.gpu);
    render(third);
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    Vk::InjectFault(Vk::Fault::DeviceSelection);
    config.validation = GpuValidation::On;
    Check(!second.Initialize(secondWindow, config), "failed peer initialization is reported");
    Vk::ClearFaults();
    render(first.gpu);
    render(third);
#endif
    config.validation = GpuValidation::On;
    Check(second.Initialize(secondWindow, config), "peer can be recreated");
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    Check(Vk::GetInstanceLifetimeCounters().instances == cohortInstances,
          "peer reinitialization reuses the configuration instance");
#endif
    render(second);
    third.Shutdown();
    render(first.gpu);
    render(second);
    first.gpu.Shutdown();
    render(second);
    second.Shutdown();
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    Check(Vk::GetInstanceLifetimeCounters().instances == 0 &&
              Vk::GetInstanceLifetimeCounters().devices == 0,
          "last device releases every retained instance");
#endif
    // No device now owns an instance: the next initialization starts a fresh lifetime cohort.
    Check(first.gpu.Initialize(first.window, config),
          "last release permits a fresh instance lifetime");
    render(first.gpu);
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
    Vk::InjectInstanceValidationCounters(2, 3);
    Check(first.gpu.GetCounters().validationErrors == 2 &&
              first.gpu.GetCounters().validationWarnings == 3,
          "existing device records validation messages");
    config.validation = GpuValidation::On;
    for (int retry = 0; retry < 2; ++retry) {
        Check(second.Initialize(secondWindow, config),
              "new peer after earlier validation messages");
        Check(second.GetCounters().validationErrors == 0 &&
                  second.GetCounters().validationWarnings == 0,
              "new and reinitialized devices do not inherit past instance messages");
        Check(Vk::GetInstanceLifetimeCounters().instances == 1,
              "matching validation peers share the same instance");
        render(second);
        if (retry == 0) {
            Vk::InjectInstanceValidationCounters(1, 1);
            Check(first.gpu.GetCounters().validationErrors == 3 &&
                      second.GetCounters().validationErrors == 1 &&
                      second.GetCounters().validationWarnings == 1,
                  "concurrent peers observe new messages relative to their own baselines");
        }
        second.Shutdown();
    }
#endif
    first.gpu.Shutdown();
}

void Lifecycle() {
    {
        Graphics probe({}, 64, 64, false);
    }

    struct Probe : Application {
        int shutdowns = 0;
        bool failInit = false, failRender = false, closeOnUpdate = true;

        void OnInit() override {
            if (failInit)
                throw std::runtime_error("init failure");
        }

        void OnUpdate(double) override {
            if (closeOnUpdate && !failRender)
                Close();
        }

        void OnRender(float) override {
            if (failRender)
                throw std::runtime_error("render failure");
        }

        void OnShutdown() override {
            ++shutdowns;
        }
    };

    Throws([] { Application::Get(); }, "application singleton absent before construction");
    {
        Probe app;
        app.closeOnUpdate = false;
        Check(&Application::Get() == &app, "application singleton available");
        Throws([] { Probe duplicate; }, "duplicate application rejected");
        Check(app.RunFrame() == Application::FrameResult::Error,
              "frame before initialization rejected");
        Throws([&] { app.GetWindow(); }, "window unavailable before initialization");
        Throws([&] { app.GetGpuDevice(); }, "GPU unavailable before initialization");
        Check(app.Initialize(), "single-frame lifecycle init");
        const auto frame = app.RunFrame();
        Check(frame == Application::FrameResult::Continue ||
                  frame == Application::FrameResult::Skipped,
              "single-frame API advances");
        app.Close();
        Check(app.RunFrame() == Application::FrameResult::Stopped && app.shutdowns == 1,
              "single-frame API stops cleanly");
        Throws([&] { app.GetWindow(); }, "window unavailable after shutdown");
    }
    Throws([] { Application::Get(); }, "application singleton cleared after destruction");
    {
        Probe app;
        Check(app.Initialize(), "lifecycle init");
        Check(app.Run() == 0 && app.shutdowns == 1, "Run dispatches derived shutdown");
        app.Shutdown();
        Check(app.shutdowns == 1, "shutdown idempotent");
    }
    {
        Probe app;
        app.failInit = true;
        Throws([&] { app.Initialize(); }, "init failure propagated");
        Check(app.shutdowns == 1, "partial initialization cleaned up");
        app.failInit = false;
        Check(app.Initialize(), "initialization succeeds after failure");
        app.Shutdown();
        Check(app.shutdowns == 2, "retry owns one shutdown");
    }
    {
        Probe app;
        app.failRender = true;
        Check(app.Initialize(), "render failure init");
        Throws([&] { app.Run(); }, "render failure propagated");
        Check(app.shutdowns == 1, "render exception cleanup");
    }
    Check(SDL_Init(SDL_INIT_VIDEO), "host SDL initialization");
    {
        Probe app;
        Check(app.Initialize(), "engine initializes with host SDL");
        app.Shutdown();
        Check(app.shutdowns == 1, "hosted shutdown hook");
        Check((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) != 0,
              "host SDL video stays initialized");
    }
    SDL_Quit();
}

void VulkanSystems() {
    Graphics graphics;
    ReportValidation(graphics.gpu);
    auto& gpu = graphics.gpu;
    const auto& info = gpu.GetInfo();
    const bool vulkan = info.deviceType.find("Vulkan") != std::string::npos;
    Check(!info.deviceName.empty() && (!vulkan || info.apiVersion >= ((1u << 22) | (1u << 12))) &&
              info.maxTextureSize >= 4096 && info.framesInFlight == 2,
          "device capabilities reported");
    Check(gpu.GetStatus() == GpuStatus::Ready && gpu.IsReady(), "device ready");

    Check(!gpu.Clear(0, 0, 0, 1) && !gpu.EndFrame(), "frame commands outside a frame rejected");
    const auto triangle = Rect(-1, -1, 1, 1, 0.5f, {1, 1, 1, 1});
    Check(!gpu.DrawTriangles(triangle, Mat4{}), "draw outside a frame rejected");
    Check(graphics.Begin(), "frame begins");
    Check(gpu.BeginFrame() == GpuDevice::FrameStart::Error, "nested frame rejected");
    Check(!gpu.SetVSync(false) && !gpu.WaitIdle(), "swapchain changes rejected mid-frame");
    Check(!gpu.DrawTriangles(std::span(triangle).first(4), Mat4{}) &&
              !gpu.DrawTriangles({}, Mat4{}),
          "non-triangle vertex counts rejected");
    Check(gpu.EndFrame() && !gpu.EndFrame(), "frame ends once");

    GpuBuffer buffers[4];
    const BufferType types[4] = {BufferType::Vertex, BufferType::Index, BufferType::Uniform,
                                 BufferType::Storage};
    for (int index = 0; index < 4; ++index)
        Check(buffers[index].Initialize(&gpu, types[index], 256) &&
                  buffers[index].GetSize() == 256 && buffers[index].GetType() == types[index],
              "every buffer type allocates");
    std::array<uint8, 256> bytes{};
    Check(buffers[0].SetData(bytes.data(), 128, 128) && !buffers[0].SetData(bytes.data(), 128, 129),
          "buffer offsets are bounds checked");
    Check(!buffers[0].SetData(bytes.data(), 1, std::numeric_limits<uint32>::max()) &&
              !buffers[0].SetData(nullptr, 4) && !buffers[0].SetData(bytes.data(), 0),
          "overflowing, null and empty uploads rejected");
    GpuBuffer zero;
    Check(!zero.Initialize(&gpu, BufferType::Vertex, 0) &&
              !zero.Initialize(nullptr, BufferType::Vertex, 4),
          "invalid buffer creation rejected");
    buffers[1].Release();
    buffers[1].Release();
    Check(!buffers[1].IsValid() && buffers[1].GetSize() == 0, "double release is harmless");

    GpuTexture texture;
    Check(!texture.Initialize(&gpu, 0, 4) && !texture.Initialize(&gpu, info.maxTextureSize + 1, 1),
          "texture dimensions validated against device limits");
    const auto before = gpu.GetMemoryStats();
    Check(texture.Initialize(&gpu, 64, 64) &&
              gpu.GetMemoryStats().liveTextures == before.liveTextures + 1,
          "texture tracked");
    Check(graphics.Begin(), "frame with released texture begins");
    Renderer2D::Init(&gpu);
    Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
    Renderer2D::DrawSprite({0, 0}, {1, 1}, &texture);
    Renderer2D::EndScene();
    texture.Release();
    Check(gpu.GetMemoryStats().pendingDestructions > 0, "in-use texture destruction is deferred");
    Check(gpu.EndFrame(), "frame using a released texture submits");
    Check(gpu.WaitIdle() && gpu.GetMemoryStats().pendingDestructions == 0 &&
              gpu.GetMemoryStats().liveTextures == before.liveTextures,
          "deferred destruction completes after the GPU finishes");

    {
        Window other;
        WindowProps props;
        props.vulkan = true;
        props.width = 64;
        props.height = 64;
        Check(other.Initialize(props), "second window");
        GpuDevice otherGpu;
        Check(otherGpu.Initialize(other), "second device");
        GpuTexture foreign;
        Check(foreign.Initialize(&otherGpu, 1, 1), "foreign texture");
        Check(graphics.Begin(), "foreign texture frame");
        Check(!gpu.DrawTriangles(triangle, Mat4{}, &foreign),
              "textures from another device rejected");
        Check(gpu.EndFrame(), "frame after foreign draw");
        Check(!foreign.BelongsTo(gpu) && foreign.BelongsTo(otherGpu), "texture ownership");

        // Multi-context isolation & different destruction orders
        Renderer2D::Context ctx2DA(&gpu);
        Renderer2D::Context ctx2DB(&otherGpu);
        Renderer3D::Context ctx3DA(&gpu);
        Renderer3D::Context ctx3DB(&otherGpu);
        Check(ctx2DA.IsDeviceValid() && ctx2DB.IsDeviceValid() && ctx3DA.IsDeviceValid() &&
                  ctx3DB.IsDeviceValid(),
              "per-viewport renderer contexts track valid GpuDevice ownership");

        // Exception safety inside ScopedContext
        {
            bool caught = false;
            try {
                Renderer2D::ScopedContext scope2D(ctx2DA);
                Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
                Renderer2D::DrawQuad(Vec2{0, 0}, {1, 1}, {1, 0, 0, 1});
                throw std::runtime_error("simulated scene exception");
            } catch (const std::exception&) {
                caught = true;
            }
            Check(caught, "simulated scene exception caught");
            // Next BeginScene on ctx2DA must succeed because ScopedContext aborted the active scene
            Renderer2D::ScopedContext scope2D(ctx2DA);
            Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
            Renderer2D::EndScene();
        }

        // Bind global Renderer2D/3D and ctx2DB/ctx3DB to otherGpu, then shut down otherGpu FIRST
        Renderer2D::Init(&otherGpu);
        Renderer3D::Init(&otherGpu);
        otherGpu.Shutdown();
        Check(!foreign.IsValid(), "foreign texture invalid after its device shuts down");
        Check(!ctx2DB.IsDeviceValid() && !ctx3DB.IsDeviceValid(),
              "renderer contexts immediately detect GpuDevice shutdown without UAF");
        Check(ctx2DA.IsDeviceValid() && ctx3DA.IsDeviceValid(),
              "surviving viewport contexts remain valid when another GpuDevice shuts down");

        // Calling Renderer2D/3D after bound GpuDevice was shut down must be a safe no-op (zero UAF)
        Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
        Renderer2D::DrawQuad(Vec2{0, 0}, {1, 1}, {1, 1, 1, 1});
        Renderer2D::EndScene();
        Check(Renderer2D::GetStats().drawCalls == 0,
              "detached global Renderer2D safely skips draw calls after device shutdown");

        Renderer3D::BeginScene(PerspectiveCamera(1.0f, 1.0f, 0.1f, 10.0f),
                               SceneRenderView::Unlit({}));
        Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
        Renderer3D::EndScene();
        Check(Renderer3D::GetStats().drawCalls == 0,
              "detached global Renderer3D safely skips draw calls after device shutdown");

        // Surviving device (gpu) still renders cleanly via its own contexts
        Check(graphics.Begin(), "surviving device begins frame after other device shutdown");
        {
            Renderer2D::ScopedContext scope2D(ctx2DA);
            Renderer2D::BeginScene(OrthographicCamera(-1, 1, -1, 1));
            Renderer2D::DrawQuad(Vec2{0, 0}, {1, 1}, {0, 1, 0, 1});
            Renderer2D::EndScene();
            Check(Renderer2D::GetStats().drawCalls == 1, "surviving 2D context submits draw");
        }
        {
            Renderer3D::ScopedContext scope3D(ctx3DA);
            Renderer3D::BeginScene(PerspectiveCamera(1.0f, 1.0f, 0.1f, 10.0f),
                                   SceneRenderView::Unlit({}));
            Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
            Renderer3D::EndScene();
            Check(Renderer3D::GetStats().drawCalls == 1, "surviving 3D context submits draw");
        }
        Check(gpu.EndFrame(), "surviving device finishes frame");

        // 100x Init/Shutdown cycles on Renderer2D and Renderer3D
        for (int iter = 0; iter < 100; ++iter) {
            Renderer2D::Init(&gpu);
            Renderer3D::Init(&gpu);
            Renderer2D::Shutdown();
            Renderer3D::Shutdown();
        }
        Renderer2D::Init(&gpu);
        Renderer3D::Init(&gpu);
    }

    const auto recreations = gpu.GetCounters().swapchainRecreations;
    SDL_SetWindowSize(graphics.window.GetNativeHandle(), 400, 300);
    SDL_SyncWindow(graphics.window.GetNativeHandle());
    gpu.NotifyResize();
    auto capture = graphics.Capture([&] { gpu.Clear(0, 1, 0, 1); });
    uint32 width = 0, height = 0;
    graphics.window.GetFramebufferSize(width, height);
    Check(gpu.GetCounters().swapchainRecreations > recreations && capture.width == width &&
              capture.height == height && IsColor(Pixel(capture, 0.9f, 0.9f), 0, 255, 0),
          "swapchain follows window resize");
    if (gpu.SetVSync(false)) {
        Check(graphics.Begin() && gpu.EndFrame(), "frame after disabling vsync");
        Check(gpu.SetVSync(true) && graphics.Begin() && gpu.EndFrame(),
              "frame after enabling vsync");
    } else {
        std::cout << "note: surface offers no non-vsync present mode\n";
    }
    const bool waylandSurface =
        SDL_GetPointerProperty(SDL_GetWindowProperties(graphics.window.GetNativeHandle()),
                               SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr) != nullptr;
    if (waylandSurface) {
        // xdg-shell defines set_minimized but has no matching unminimize request. SDL's
        // success return only acknowledges the request; it cannot promise automatic restore.
        std::cout << "note: Wayland has no programmatic unminimize; native minimize/restore "
                     "check not run (zero-extent frame skipping is tested separately)\n";
    } else {
        auto* native = graphics.window.GetNativeHandle();
        Check(SDL_MinimizeWindow(native), "native minimize request accepted");
        const bool minimizeSynchronized = SDL_SyncWindow(native);
        const auto minimizedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        do {
            graphics.window.PollEvents();
            if (graphics.window.IsMinimized())
                break;
            SDL_Delay(5);
        } while (std::chrono::steady_clock::now() < minimizedDeadline);
        if (graphics.window.IsMinimized()) {
            Check(gpu.BeginFrame() == GpuDevice::FrameStart::Skipped,
                  "minimized window skips frames");
        } else {
            std::cout << "note: display server ignored minimize; minimized-frame check not run\n";
        }
        // Native window state changes can include compositor animations. Restore even if the
        // initial minimize acknowledgement was late, then observe state rather than assuming
        // SDL's request or a 20x5ms frame retry budget proves that restoration has completed.
        Check(SDL_RestoreWindow(native), "native restore request accepted");
        Check(SDL_ShowWindow(native), "restored verification window is shown");
        Check(SDL_RaiseWindow(native), "restored verification window activation requested");
        const bool restoreSynchronized = SDL_SyncWindow(native);
        const auto restoredDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        bool restored = false;
        do {
            graphics.window.PollEvents();
            uint32 restoredWidth = 0, restoredHeight = 0;
            restored = !graphics.window.IsMinimized() &&
                       graphics.window.GetFramebufferSize(restoredWidth, restoredHeight) &&
                       restoredWidth > 0 && restoredHeight > 0;
            if (!restored)
                SDL_Delay(5);
        } while (!restored && std::chrono::steady_clock::now() < restoredDeadline);
        if (!restored) {
            std::cerr << "native restore timeout: minimizeSync=" << minimizeSynchronized
                      << " restoreSync=" << restoreSynchronized
                      << " flags=" << SDL_GetWindowFlags(native)
                      << " gpuStatus=" << ToString(gpu.GetStatus())
                      << " gpuError=" << gpu.GetLastError() << '\n';
        }
        Check(restored, "native restore completes with a drawable framebuffer");
    }
    const bool frameBegan = graphics.Begin(20);
    const bool renderedAfterRestore = frameBegan && gpu.EndFrame();
    if (!renderedAfterRestore) {
        uint32 restoredWidth = 0, restoredHeight = 0;
        graphics.window.GetFramebufferSize(restoredWidth, restoredHeight);
        std::cerr << "post-restore render failure: began=" << frameBegan
                  << " minimized=" << graphics.window.IsMinimized()
                  << " framebuffer=" << restoredWidth << 'x' << restoredHeight
                  << " flags=" << SDL_GetWindowFlags(graphics.window.GetNativeHandle())
                  << " skipped=" << gpu.GetCounters().framesSkipped
                  << " gpuStatus=" << ToString(gpu.GetStatus())
                  << " gpuError=" << gpu.GetLastError() << '\n';
    }
    Check(renderedAfterRestore, "rendering remains available after window-state checks");

    for (int frame = 0; frame < 6; ++frame)
        Check(graphics.Begin() && gpu.EndFrame(), "timestamp frames");
    if (info.gpuTimestamps)
        Check(gpu.GetFrameStats().gpuTimeMs >= 0.0, "GPU timestamps measured");

    gpu.Shutdown();
    for (uint32 frames : {0u, 1u, 3u, 8u, 9u}) {
        GpuDeviceConfig config;
        config.framesInFlight = frames;
        Check(gpu.Initialize(graphics.window, config), "device reinitializes");
        Check(gpu.GetInfo().framesInFlight == std::clamp(frames, 1u, 8u),
              "frames in flight clamped");
        for (int frame = 0; frame < 5; ++frame)
            Check(graphics.Begin() && gpu.EndFrame(), "frames with configured depth");
        graphics.ValidationClean("frames-in-flight configuration");
        gpu.Shutdown();
        Check(!gpu.IsReady() && gpu.BeginFrame() == GpuDevice::FrameStart::Error,
              "API calls after shutdown rejected");
    }
    Check(gpu.Initialize(graphics.window), "device available for teardown");
    for (auto& buffer : buffers)
        Check(!buffer.IsValid(), "buffers from a previous device stay invalid");
}
#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
struct FaultScope {
    FaultScope() {
        Vk::ClearFaults();
    }

    ~FaultScope() {
        Vk::ClearFaults();
    }
};

void Failures() {
    Graphics graphics;
    ReportValidation(graphics.gpu);
    auto& gpu = graphics.gpu;
    auto& window = graphics.window;
    gpu.Shutdown();
    const Vk::Fault initFaults[] = {
        Vk::Fault::InstanceCreation, Vk::Fault::SurfaceCreation, Vk::Fault::DeviceSelection,
        Vk::Fault::DeviceCreation,   Vk::Fault::SyncObject,      Vk::Fault::ShaderModule,
        Vk::Fault::PipelineCreation, Vk::Fault::CommandBuffer,   Vk::Fault::SwapchainCreation,
        Vk::Fault::ImageAllocation,  Vk::Fault::Submit,          Vk::Fault::BufferAllocation};
    for (Vk::Fault fault : initFaults) {
        FaultScope scope;
        Vk::InjectFault(fault);
        Check(!gpu.Initialize(window) && !gpu.IsReady() && !gpu.GetLastError().empty(),
              "initialization failure detected and reported");
        Check(Vk::TriggeredFaults(fault) == 1, "injected initialization fault reached");
        Vk::ClearFaults();
        Check(gpu.Initialize(window) && graphics.Begin() && gpu.EndFrame(),
              "device initializes after a failed attempt");
        gpu.Shutdown();
    }
    Files files;
    GpuDeviceConfig config;
    config.shaderDirectory = files.Path("");
    Check(!gpu.Initialize(window, config) &&
              gpu.GetLastError().find("Shader file missing") != std::string::npos,
          "missing shaders reported");
    files.Text("Basic.vert.spv", "not spir-v");
    files.Text("Basic.frag.spv", "12345678");
    Check(!gpu.Initialize(window, config) && !gpu.IsReady(), "corrupted shaders rejected");

    Check(gpu.Initialize(window), "device for runtime failures");
    {
        FaultScope scope;
        Vk::InjectFault(Vk::Fault::BufferAllocation);
        GpuBuffer buffer;
        Check(!buffer.Initialize(&gpu, BufferType::Vertex, 64) && gpu.IsReady() &&
                  gpu.GetLastFailure() == GpuStatus::OutOfMemory,
              "buffer allocation failure is recoverable");
        Check(buffer.Initialize(&gpu, BufferType::Vertex, 64), "buffer allocation retried");
        Vk::InjectFault(Vk::Fault::ImageAllocation);
        GpuTexture texture;
        Check(!texture.Initialize(&gpu, 8, 8) && gpu.IsReady(), "image allocation failure");
        Vk::InjectFault(Vk::Fault::BufferAllocation);
        const uint32 pixels[4]{};
        Check(!texture.Initialize(&gpu, 2, 2, pixels) && gpu.GetMemoryStats().liveTextures == 1,
              "staging failure releases the partial texture");
        Vk::InjectFault(Vk::Fault::ImageAllocation);
        auto* image = SDL_CreateSurface(2, 2, SDL_PIXELFORMAT_RGBA32);
        Check(image && SDL_SaveBMP(image, files.Path("image.bmp").c_str()), "asset image");
        SDL_DestroySurface(image);
        Check(!AssetManager::LoadTexture(files.Path("image.bmp"), &gpu) &&
                  !AssetManager::HasTexture(files.Path("image.bmp")),
              "GPU upload failure is not cached");
        Check(AssetManager::LoadTexture(files.Path("image.bmp"), &gpu) != nullptr,
              "asset load succeeds once memory is available");
        AssetManager::Shutdown();

        Vk::InjectFault(Vk::Fault::Submit);
        Check(graphics.Begin() && !gpu.EndFrame() && gpu.IsReady(),
              "single submission failure keeps the device usable");
        Check(graphics.Begin() && gpu.EndFrame(), "rendering recovers after a failed submission");

        Vk::InjectFault(Vk::Fault::AcquireOutOfDate);
        window.PollEvents();
        const auto recreations = gpu.GetCounters().swapchainRecreations;
        Check(gpu.BeginFrame() == GpuDevice::FrameStart::Skipped, "out-of-date swapchain skips");
        Check(graphics.Begin() && gpu.EndFrame() &&
                  gpu.GetCounters().swapchainRecreations == recreations + 1,
              "out-of-date swapchain recreated once");

        Vk::InjectFault(Vk::Fault::SwapchainCreation);
        gpu.NotifyResize();
        window.PollEvents();
        Check(gpu.BeginFrame() == GpuDevice::FrameStart::Skipped && gpu.IsReady(),
              "swapchain recreation failure skips the frame");
        Check(graphics.Begin() && gpu.EndFrame(), "swapchain recreation retried");

        Vk::InjectFault(Vk::Fault::SurfaceZeroExtent);
        gpu.NotifyResize();
        window.PollEvents();
        Check(gpu.BeginFrame() == GpuDevice::FrameStart::Skipped && gpu.IsReady(),
              "zero surface extent skips instead of acquiring from the stale swapchain");
        Check(graphics.Begin() && gpu.EndFrame(), "swapchain recreated once the surface has size");

        GpuDeviceConfig small;
        small.maxFrameVertexBytes = 1 << 16;
        gpu.Shutdown();
        Check(gpu.Initialize(window, small), "device with a small vertex budget");
        std::vector<RenderVertex> many(3 * 1000, RenderVertex{{0, 0, 0}, {1, 1, 1, 1}, {0, 0}});
        Check(graphics.Begin(), "budget frame");
        Check(!gpu.DrawTriangles(many, Mat4{}) && gpu.GetLastFailure() == GpuStatus::OutOfMemory,
              "per-frame vertex budget enforced");
        Check(gpu.EndFrame() && gpu.IsReady(), "frame survives an over-budget draw");

        GpuDeviceConfig medium;
        medium.maxFrameVertexBytes = 4ull << 20;
        gpu.Shutdown();
        Check(gpu.Initialize(window, medium), "device with a 4 MiB vertex budget");
        Renderer3D::Init(&gpu);
        PerspectiveCamera camera(ToRadians(60), 4.0f / 3, 0.1f, 100);
        Check(graphics.Begin(), "over-budget 3D frame");
        Renderer3D::BeginScene(camera, SceneRenderView::Unlit({}));
        for (int cube = 0; cube < 3300; ++cube)
            Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
        Renderer3D::EndScene();
        Check(Renderer3D::GetStats().drawCalls > 0 && gpu.IsReady() &&
                  gpu.GetFrameStats().vertexBytes <= medium.maxFrameVertexBytes &&
                  gpu.GetLastFailure() == GpuStatus::OutOfMemory,
              "3D scene over the vertex budget keeps the chunks that fit");
        Check(gpu.EndFrame(), "over-budget 3D frame submitted");

        Mesh3D triangle;
        const std::array<Vec3, 3> corners{{{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}}};
        const std::array<uint32, 3> order{{0, 1, 2}};
        Check(triangle.Upload(&gpu, corners, order), "mesh for the uniform budget");
        Check(graphics.Begin(), "uniform budget frame");
        Renderer3D::BeginScene(camera, SceneRenderView::Unlit({}));
        for (int draw = 0; draw < 30000; ++draw)
            Renderer3D::DrawMesh(triangle, Mat4{}, {});
        Renderer3D::EndScene();
        const auto meshStats = Renderer3D::GetStats();
        std::cout << "uniform budget: " << meshStats.drawCalls << " of " << meshStats.meshCount
                  << " mesh draws accepted\n";
        Check(meshStats.meshCount == 30000 && meshStats.drawCalls > 1000 &&
                  meshStats.drawCalls < 30000 && gpu.IsReady() &&
                  gpu.GetLastFailure() == GpuStatus::OutOfMemory,
              "per-frame uniform budget bounds GPU mesh draws without stopping the device");
        Check(gpu.EndFrame() && graphics.Begin() && gpu.EndFrame(),
              "frames continue after the uniform budget is exhausted");
        triangle.Release();
        Renderer3D::Shutdown();
        graphics.ValidationClean("recoverable failures");

        Vk::InjectFault(Vk::Fault::CommandBuffer, 3);
        for (int frame = 0; frame < 2; ++frame) {
            window.PollEvents();
            Check(gpu.BeginFrame() == GpuDevice::FrameStart::Skipped && gpu.IsReady(),
                  "command recording failure skips the frame");
        }
        window.PollEvents();
        Check(gpu.BeginFrame() == GpuDevice::FrameStart::Error && !gpu.IsReady() &&
                  gpu.GetStatus() == GpuStatus::Error,
              "repeated frame failures stop the device");
        graphics.ValidationClean("repeated frame failures");
        gpu.Shutdown();

        Check(gpu.Initialize(window), "device for unrecoverable submission");
        Vk::InjectFault(Vk::Fault::Submit, 2);
        Check(graphics.Begin() && !gpu.EndFrame() && !gpu.IsReady() &&
                  gpu.GetStatus() == GpuStatus::Error,
              "failed recovery submission is unrecoverable");
        gpu.Shutdown();

        Check(gpu.Initialize(window), "device for timeout");
        Check(graphics.Begin() && gpu.EndFrame(), "timeout setup frame");
        Vk::InjectFault(Vk::Fault::GpuTimeout);
        Check(graphics.Begin() && gpu.EndFrame() &&
                  gpu.BeginFrame() == GpuDevice::FrameStart::Error &&
                  gpu.GetLastFailure() == GpuStatus::Timeout,
              "GPU timeout reported");
        gpu.Shutdown();

        Check(gpu.Initialize(window), "device for device-lost");
        GpuTexture survivor;
        Check(survivor.Initialize(&gpu, 4, 4), "resource before device loss");
        Vk::InjectFault(Vk::Fault::DeviceLost);
        Check(graphics.Begin() && !gpu.EndFrame(), "device loss reported at submission");
        Check(gpu.GetStatus() == GpuStatus::DeviceLost && !gpu.IsReady() &&
                  gpu.BeginFrame() == GpuDevice::FrameStart::Error &&
                  !texture.Initialize(&gpu, 1, 1),
              "lost device rejects further work");
        gpu.Shutdown();
        Check(!survivor.IsValid(), "resources invalid after a lost device is destroyed");
        Check(gpu.Initialize(window) && graphics.Begin() && gpu.EndFrame(),
              "a new device can be created after device loss");
    }
    graphics.ValidationClean("failure injection");
    gpu.Shutdown();
    window.Shutdown();

    struct Probe : Application {
        int shutdowns = 0;

        void OnShutdown() override {
            ++shutdowns;
        }
    };

    {
        FaultScope scope;
        Probe app;
        Vk::InjectFault(Vk::Fault::DeviceCreation);
        Check(!app.Initialize(), "application reports GPU initialization failure");
        Check(app.shutdowns == 0, "application hooks skipped when GPU is unavailable");
    }
    {
        FaultScope scope;
        Probe app;
        Check(app.Initialize(), "application for device loss");
        Vk::InjectFault(Vk::Fault::DeviceLost);
        Application::FrameResult result = Application::FrameResult::Skipped;
        for (int frame = 0; frame < 20 && result != Application::FrameResult::Error; ++frame) {
            result = app.RunFrame();
            SDL_Delay(2);
        }
        Check(result == Application::FrameResult::Error && app.shutdowns == 1,
              "application stops cleanly on device loss");
    }
}
#else
void Failures() {
    throw SkipTest("built without LUX_GPU_FAULT_INJECTION");
}
#endif
template <class F> std::vector<double> TimedFrames(Graphics& graphics, int frames, F&& draw) {
    std::vector<double> times;
    for (int frame = 0; frame < frames; ++frame) {
        const auto start = std::chrono::steady_clock::now();
        Check(graphics.Begin(), "stress frame begins");
        draw(frame);
        Check(graphics.gpu.EndFrame(), "stress frame submitted");
        times.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count());
    }
    return times;
}

void PrintTimes(const char* name, std::vector<double> times) {
    std::sort(times.begin(), times.end());
    double sum = 0;
    for (double time : times)
        sum += time;
    auto at = [&](double p) { return times[std::min(times.size() - 1, size_t(p * times.size()))]; };
    std::cout << name << ": avg " << sum / times.size() << " ms, p95 " << at(0.95) << " ms, p99 "
              << at(0.99) << " ms over " << times.size() << " frames\n";
}

void Stress() {
    Graphics graphics({}, 640, 360, false);
    ReportValidation(graphics.gpu);
    auto& gpu = graphics.gpu;
    Renderer2D::Init(&gpu);
    Renderer3D::Init(&gpu);
    std::vector<GpuTexture> textures(8);
    for (size_t index = 0; index < textures.size(); ++index) {
        const uint32 pixel = 0xff000000u | static_cast<uint32>(index * 0x202020u);
        Check(textures[index].Initialize(&gpu, 1, 1, &pixel), "stress texture");
    }
    OrthographicCamera camera(-16, 16, -9, 9);
    auto times = TimedFrames(graphics, 60, [&](int frame) {
        Renderer2D::BeginScene(camera);
        for (int index = 0; index < 20000; ++index)
            Renderer2D::DrawSprite(
                {float(index % 200) * 0.16f - 16, float(index / 200) * 0.18f - 9}, {0.15f, 0.15f},
                &textures[(index / 7 + frame) % textures.size()]);
        Renderer2D::EndScene();
    });
    PrintTimes("20k textured quads", times);
    const auto settled = gpu.GetMemoryStats();
    TimedFrames(graphics, 60, [&](int) {
        Renderer2D::BeginScene(camera);
        for (int index = 0; index < 20000; ++index)
            Renderer2D::DrawQuad(
                Vec2{float(index % 200) * 0.16f - 16, float(index / 200) * 0.18f - 9},
                {0.15f, 0.15f}, {1, 1, 1, 1});
        Renderer2D::EndScene();
    });
    Check(gpu.GetMemoryStats().allocationBytes == settled.allocationBytes,
          "steady-state frames allocate no GPU memory");

    const auto baseline = gpu.GetMemoryStats();
    uint32 peakPools = 0;
    for (int round = 0; round < 10; ++round) {
        std::vector<GpuTexture> churn(300);
        for (auto& texture : churn)
            Check(texture.Initialize(&gpu, 32, 32), "churn texture");
        TimedFrames(graphics, 2, [&](int) {
            Renderer2D::BeginScene(camera);
            for (size_t index = 0; index < churn.size(); ++index)
                Renderer2D::DrawSprite({float(index % 30) - 15, float(index / 30) - 5}, {1, 1},
                                       &churn[index]);
            Renderer2D::EndScene();
        });
        peakPools = std::max(peakPools, gpu.GetMemoryStats().descriptorPools);
    }
    Check(gpu.WaitIdle(), "churn drained");
    TimedFrames(graphics, 3, [](int) {});
    const auto churned = gpu.GetMemoryStats();
    Check(churned.liveTextures == baseline.liveTextures && churned.pendingDestructions == 0 &&
              churned.allocationCount == baseline.allocationCount,
          "texture churn returns every allocation");
    Check(peakPools <= 4, "descriptor pools are reused instead of growing");

    std::vector<uint8> big(512 * 512 * 4, 0x7f);
    std::vector<GpuTexture> uploads(200);
    uint64 peakStaging = 0;
    for (auto& texture : uploads) {
        Check(texture.Initialize(&gpu, 512, 512, big.data()), "bulk upload texture");
        peakStaging = std::max(peakStaging, gpu.GetMemoryStats().pendingStagingBytes);
    }
    Check(peakStaging <= GpuDeviceConfig{}.stagingFlushBytes * 4 + big.size(),
          "staging memory bounded during bulk uploads");
    uploads.clear();
    std::vector<uint8> payload(64 * 1024, 1);
    GpuBuffer buffer;
    Check(buffer.Initialize(&gpu, BufferType::Storage, static_cast<uint32>(payload.size())),
          "upload buffer");
    for (int upload = 0; upload < 3000; ++upload)
        Check(buffer.SetData(payload.data(), static_cast<uint32>(payload.size())),
              "repeated upload");
    Check(gpu.GetMemoryStats().pendingStagingBytes <=
              GpuDeviceConfig{}.stagingFlushBytes * 4 + payload.size(),
          "repeated buffer uploads keep staging bounded");
    buffer.Release();

    PerspectiveCamera perspective(ToRadians(60), 16.0f / 9, 0.1f, 100);
    perspective.SetPosition({0, 4, 14});
    times = TimedFrames(graphics, 30, [&](int) {
        Renderer3D::BeginScene(perspective, SceneRenderView::Unlit({}));
        for (int index = 0; index < 1000; ++index)
            Renderer3D::DrawCube(
                {float(index % 25) - 12, float(index / 25) * 0.5f - 4, -float(index % 7)},
                {0.4f, 0.4f, 0.4f}, {});
        Renderer3D::EndScene();
    });
    PrintTimes("1000 cubes", times);

    constexpr uint32 cells = 128;
    std::vector<Vec3> gridPositions;
    std::vector<uint32> gridIndices;
    for (uint32 y = 0; y <= cells; ++y)
        for (uint32 x = 0; x <= cells; ++x)
            gridPositions.push_back({float(x) / cells - 0.5f, float(y) / cells - 0.5f,
                                     0.05f * std::sin(float(x + y) * 0.3f)});
    for (uint32 y = 0; y < cells; ++y)
        for (uint32 x = 0; x < cells; ++x) {
            const uint32 corner = y * (cells + 1) + x;
            for (uint32 index : {corner, corner + 1, corner + cells + 2, corner, corner + cells + 2,
                                 corner + cells + 1})
                gridIndices.push_back(index);
        }
    Mesh3D grid;
    Check(grid.Upload(&gpu, gridPositions, gridIndices), "grid mesh uploaded");
    for (bool resident : {false, true}) {
        times = TimedFrames(graphics, 30, [&](int) {
            Renderer3D::BeginScene(perspective, SceneRenderView::Unlit({}));
            for (int copy = 0; copy < 8; ++copy) {
                const Mat4 transform =
                    Mat4::Translate({float(copy % 4) * 3 - 4.5f, float(copy / 4) * 3 - 1.5f, 0}) *
                    Mat4::Scale({2.5f, 2.5f, 2.5f});
                if (resident)
                    Renderer3D::DrawMesh(grid, transform, {});
                else
                    Renderer3D::DrawMesh(gridPositions, gridIndices, transform, {});
            }
            Renderer3D::EndScene();
        });
        const auto stats = gpu.GetFrameStats();
        PrintTimes(resident ? "8 grid meshes (262k triangles), GPU mesh path"
                            : "8 grid meshes (262k triangles), CPU path",
                   times);
        std::cout << "  per frame: " << stats.drawCalls << " draws, " << stats.vertexBytes
                  << " vertex bytes streamed, " << stats.cpuWaitMs << " ms waiting for the GPU\n";
    }
    grid.Release();

    Random random(7);
    const auto recreations = gpu.GetCounters().swapchainRecreations;
    for (int step = 0; step < 40; ++step) {
        SDL_SetWindowSize(graphics.window.GetNativeHandle(),
                          static_cast<int>(random.Range(64, 900)),
                          static_cast<int>(random.Range(64, 700)));
        graphics.window.PollEvents();
        gpu.NotifyResize();
        Check(graphics.Begin(20), "frame during resize storm");
        Renderer2D::BeginScene(camera);
        Renderer2D::DrawQuad(Vec2{0, 0}, {4, 4}, {1, 0, 0, 1});
        Renderer2D::EndScene();
        Check(gpu.EndFrame(), "resize storm frame submitted");
    }
    Check(gpu.GetCounters().swapchainRecreations >= recreations + 20,
          "swapchain recreated during resize storm");
    for (auto& texture : textures)
        texture.Release();
    Check(gpu.WaitIdle(), "stress drained");
    graphics.ValidationClean("stress");
}

long ResidentKilobytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return static_cast<long>(counters.WorkingSetSize / 1024);
#elif defined(__linux__)
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line))
        if (line.rfind("VmRSS:", 0) == 0)
            return std::stol(line.substr(6));
#endif
    return -1;
}

void LongRun() {
#if defined(_WIN32) || defined(__linux__)
    Check(ResidentKilobytes() > 0, "resident memory measurement is available");
#endif
    double seconds = 20.0;
    if (const char* env = std::getenv("LUX_LONGRUN_SECONDS"))
        seconds = std::clamp(std::atof(env), 1.0, 3600.0);
    Graphics graphics({}, 640, 360, false);
    auto& gpu = graphics.gpu;
    Renderer2D::Init(&gpu);
    Renderer3D::Init(&gpu);
    OrthographicCamera camera(-16, 16, -9, 9);
    PerspectiveCamera perspective(ToRadians(60), 16.0f / 9, 0.1f, 100);
    perspective.SetPosition({0, 3, 10});
    std::vector<double> times;
    long startRss = -1;
    uint64 startAllocations = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    int frame = 0;
    GpuTexture rotating;
    while (std::chrono::steady_clock::now() < deadline) {
        if (frame % 50 == 0) {
            const uint32 pixel = 0xff00ff00u + static_cast<uint32>(frame);
            Check(rotating.Initialize(&gpu, 1, 1, &pixel), "rotating texture upload");
        }
        if (frame % 200 == 100) {
            SDL_SetWindowSize(graphics.window.GetNativeHandle(), 600 + frame % 80,
                              340 + frame % 40);
            gpu.NotifyResize();
        }
        const auto start = std::chrono::steady_clock::now();
        Check(graphics.Begin(20), "long-run frame begins");
        Renderer2D::BeginScene(camera);
        for (int index = 0; index < 2000; ++index)
            Renderer2D::DrawRotatedQuad(
                {float(index % 50) * 0.6f - 15, float(index / 50) * 0.4f - 8}, {0.4f, 0.2f},
                frame * 0.02f + index, {0.3f, 0.6f, 0.9f, 1});
        Renderer2D::DrawSprite({0, 0}, {2, 2}, &rotating);
        Renderer2D::EndScene();
        Renderer3D::BeginScene(perspective, SceneRenderView::Unlit({}));
        for (int index = 0; index < 100; ++index)
            Renderer3D::DrawCube({float(index % 10) - 5, float(index / 10) * 0.5f - 2, 0},
                                 {0.3f, 0.3f, 0.3f}, {});
        Renderer3D::EndScene();
        Check(gpu.EndFrame(), "long-run frame submitted");
        times.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count());
        if (frame == 120) {
            startRss = ResidentKilobytes();
            startAllocations = gpu.GetMemoryStats().allocationBytes;
        }
        ++frame;
    }
    Check(frame > 150, "long run rendered enough frames");
    Check(gpu.WaitIdle(), "long run drained");
    const long endRss = ResidentKilobytes();
    const auto memory = gpu.GetMemoryStats();
    PrintTimes("long run", times);
    std::cout << "long run: " << frame << " frames, RSS " << startRss << " -> " << endRss
              << " KB, GPU allocations " << startAllocations << " -> " << memory.allocationBytes
              << " bytes, swapchain recreations " << gpu.GetCounters().swapchainRecreations << '\n';
    Check(startRss < 0 || endRss - startRss < 32 * 1024, "resident memory stays bounded");
    Check(memory.allocationBytes <= startAllocations + (8ull << 20), "GPU memory stays bounded");
    rotating.Release();
    graphics.ValidationClean("long run");
}

#if defined(LUX_GPU_FAULT_INJECTION) && LUX_GPU_FAULT_INJECTION
void ModernFailures() {
    Graphics graphics({}, 128, 96);
    PerspectiveCamera camera(ToRadians(60), 128.f / 96, .1f, 20);
    camera.SetPosition({0, 0, 3});
    camera.SetTarget({0, 0, 0});
    Render3DSettings settings;
    settings.mode = Render3DMode::Pbr;
    settings.imageBasedLighting = false;
    settings.shadows = false;
    for (auto fault :
         {Vk::Fault::ShaderModule, Vk::Fault::PipelineCreation, Vk::Fault::ImageAllocation}) {
        Renderer3D::Context context(&graphics.gpu);
        Renderer3D::ScopedContext scoped(context);
        const auto capture = graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 1);
            Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
            Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
            Vk::InjectFault(fault);
            Renderer3D::EndScene();
            Vk::ClearFaults();
        });
        Check(!context.GetLastAssetError().empty(),
              "HDR initialization failure reports fallback reason");
        const auto center = Pixel(capture, .5f, .5f);
        Check(center[0] > 10 && center[1] > 10, "HDR failure still draws legacy mesh pixels");
    }
    graphics.ValidationClean("HDR resource failure fallback");
}

#else
void ModernFailures() {
    throw SkipTest("Native Vulkan fault injection was retired with the native backend");
}
#endif

void ModernLifetimes() {
    GpuDeviceConfig config;
    config.framesInFlight = 3;
    Render3DSettings settings;
    settings.mode = Render3DMode::Pbr;
    settings.imageBasedLighting = false;
    settings.shadows = true;
    settings.shadowResolution = 1024;
    PerspectiveCamera camera(ToRadians(60), 128.f / 96, .1f, 20);
    camera.SetPosition({2, 2, 4});
    camera.SetTarget({0, 0, 0});
    const std::array<Vec3, 3> positions{{{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}}};
    const std::array<uint32, 3> indices{0, 1, 2};
    Renderer3D::Context survivingContext;
    survivingContext.BeginScene(camera, SceneRenderView(settings, 1));
    survivingContext.DrawMesh(positions, indices, Mat4{}, {});
    survivingContext.EndScene();
    Check(survivingContext.GetStats().drawCalls == 0, "raw mesh draw needs a device");
    {
        auto previous = std::make_unique<Graphics>(config, 128, 96);
        survivingContext.Init(&previous->gpu);
        Check(previous->Begin(), "frame begins on the original device");
        survivingContext.BeginScene(camera, SceneRenderView(settings, 1));
        previous.reset();
        Check(!survivingContext.IsDeviceValid(), "standalone context sees device destruction");
        survivingContext.DrawMesh(positions, indices, Mat4{}, {});
        survivingContext.EndScene();
        Check(survivingContext.GetStats().drawCalls == 0, "raw mesh draw after device destruction");
    }
    Graphics graphics(config, 128, 96);
    survivingContext.Init(&graphics.gpu);
    const auto recovered = graphics.Capture([&] {
        graphics.gpu.Clear(0, 0, 0, 1);
        survivingContext.BeginScene(camera, SceneRenderView(settings, 1));
        survivingContext.DrawMesh(positions, indices, Mat4{}, {});
        survivingContext.EndScene();
    });
    Check(survivingContext.GetStats().drawCalls == 1 && Pixel(recovered, .5f, .5f)[0] > 10,
          "standalone context draws raw geometry after reconnecting to a new device");
    survivingContext.Shutdown();
    auto empty = [&] { graphics.Capture([&] { graphics.gpu.Clear(0, 0, 0, 1); }); };
    // The device retains its scene constant buffers across CPU contexts. Include that
    // one-time allocation in the baseline, then require exact reclamation of each context.
    graphics.Capture([&] {
        Renderer3D::Context local(&graphics.gpu);
        Renderer3D::ScopedContext scoped(local);
        graphics.gpu.Clear(0, 0, 0, 1);
        Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
        Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
        Renderer3D::EndScene();
    });
    empty();
    empty();
    empty();
    empty();
    const auto baseline = graphics.gpu.GetMemoryStats().allocationBytes;
    for (int i = 0; i < 100; ++i) {
        Check(graphics.Begin(), "lifetime frame begins");
        graphics.gpu.Clear(0, 0, 0, 1);
        {
            Renderer3D::Context local(&graphics.gpu);
            Renderer3D::ScopedContext scoped(local);
            Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
            Renderer3D::DrawCube({0, 0, 0}, {1, 1, 1}, {});
            Renderer3D::EndScene();
            local.Shutdown();
        }
        Check(graphics.gpu.EndFrame(),
              "destroyed CPU context still submits retained GPU resources");
    }
    empty();
    empty();
    empty();
    empty();
    graphics.gpu.WaitIdle();
    const auto after = graphics.gpu.GetMemoryStats().allocationBytes;
    std::cout << "Modern lifetime baseline=" << baseline << " after=" << after << '\n';
    Check(after == baseline, "100 mid-frame context shutdowns return GPU allocations to baseline");
    settings.temporalAntialiasing = true;
    settings.showSkybox = false;
    settings.dynamicAtmosphere = false;
    settings.shadows = false;
    const auto retained = [&](bool abort) {
        Renderer3D::Context context(&graphics.gpu);
        const auto before = graphics.gpu.GetMemoryStats();
        graphics.Capture([&] {
            graphics.gpu.Clear(0, 0, 0, 1);
            context.BeginScene(camera, SceneRenderView(settings, 1));
            for (unsigned i = 1; i <= 64; ++i) {
                Mesh3D mesh;
                Check(mesh.Upload(&graphics.gpu, positions, indices), "upload temporal mesh");
                Material3D material;
                material.motionInstance = i;
                context.DrawMesh(mesh, Mat4{}, material);
            }
            Check(context.GetStats().drawCalls == 64, "submit temporal meshes");
            if (abort)
                context.AbortScene();
            else
                context.EndScene();
        });
        if (!abort) {
            graphics.Capture([&] {
                graphics.gpu.Clear(0, 0, 0, 1);
                context.BeginScene(camera, SceneRenderView(settings, 1));
                context.EndScene();
            });
        }
        Check(graphics.gpu.WaitIdle(), "drain temporal buffers");
        const auto released = graphics.gpu.GetMemoryStats();
        std::cout << (abort ? "aborted" : "empty") << " scene buffers " << before.liveBuffers
                  << " -> " << released.liveBuffers << ", bytes " << before.allocationBytes
                  << " -> " << released.allocationBytes << '\n';
        return released.liveBuffers == before.liveBuffers;
    };
    const bool aborted = retained(true);
    const bool emptied = retained(false);
    Check(aborted && emptied, "aborted and empty scenes release unused temporal buffers");
    graphics.ValidationClean("mid-frame PBR context destruction");
}

void RenderingBenchmark() {
    GpuDeviceConfig config;
    config.validation = GpuValidation::Off;
    config.vsync = false;
    Graphics graphics(config, 1920, 1080);
    Renderer3D::Context context(&graphics.gpu);
    Renderer3D::ScopedContext scoped(context);
    PerspectiveCamera camera(ToRadians(55), 1920.f / 1080, .1f, 150);
    camera.SetPosition({22, 24, 32});
    camera.SetTarget({0, 1, 0});
    const auto file = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
                      "Engine/Tests/Fixtures/SmoothSphere.obj";
    const auto bytes = file.u8string();
    const std::string mesh(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    Render3DSettings settings;
    settings.mode = Render3DMode::Pbr;
    settings.showSkybox = true;
    settings.shadows = false;
    Material3D ground;
    ground.albedoColor = {.25f, .25f, .25f, 1};
    ground.roughness = .7f;
    auto frame = [&] {
        Check(graphics.Begin(), "benchmark frame begins");
        graphics.gpu.Clear(.04f, .05f, .07f, 1);
        Renderer3D::BeginScene(camera, SceneRenderView(settings, 1));
        for (int i = 0; i < 100; ++i) {
            Material3D material;
            material.albedoColor = {.7f, .35f, .12f, 1};
            material.metallic = i < 50 ? 0.f : 1.f;
            material.roughness = .1f + .8f * (i % 10) / 9;
            Renderer3D::DrawMeshAsset(
                mesh, Mat4::Translate({(i % 10 - 4.5f) * 2, 1, (i / 10 - 4.5f) * 2}), material);
        }
        Renderer3D::DrawCube({0, -.2f, 0}, {24, .4f, 24}, ground);
        Renderer3D::EndScene();
        Check(context.GetLastAssetError().empty(), "benchmark has no renderer errors");
        Check(graphics.gpu.EndFrame(), "benchmark frame submits");
    };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(100);
    do {
        frame();
    } while (!context.IsEnvironmentReady() && std::chrono::steady_clock::now() < deadline);
    Check(context.IsEnvironmentReady(), "benchmark environment ready");
    uint32 actualWidth = 0, actualHeight = 0;
    Check(graphics.window.GetFramebufferSize(actualWidth, actualHeight) && actualWidth == 1920 &&
              actualHeight == 1080,
          "benchmark uses actual 1920x1080 framebuffer");
    std::ofstream output("build/rendering-benchmark.json");
    output << "{\"width\":1920,\"height\":1080,\"spheres\":100,\"frames_per_case\":600,"
              "\"environment_preparation_ms\":"
           << context.GetEnvironmentPreparationMs() << ",\"cases\":[";
    bool first = true;
    for (int resolution : {0, 1024, 2048, 4096}) {
        settings.shadows = resolution != 0;
        if (resolution)
            settings.shadowResolution = resolution;
        for (int i = 0; i < 60; ++i)
            frame();
        std::vector<double> cpu, gpu;
        for (int i = 0; i < 600; ++i) {
            const auto start = std::chrono::steady_clock::now();
            frame();
            cpu.push_back(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count());
            const auto stats = graphics.gpu.GetFrameStats();
            if (stats.gpuTimeMs >= 0)
                gpu.push_back(stats.gpuTimeMs);
        }
        std::sort(cpu.begin(), cpu.end());
        std::sort(gpu.begin(), gpu.end());
        Check(!gpu.empty(), "benchmark GPU timestamps available");
        const auto memory = graphics.gpu.GetMemoryStats();
        const double mean = std::accumulate(gpu.begin(), gpu.end(), 0.0) / gpu.size();
        if (!first)
            output << ',';
        first = false;
        output << "{\"shadow_resolution\":" << resolution << ",\"cpu_median_ms\":" << cpu[300]
               << ",\"cpu_p95_ms\":" << cpu[570] << ",\"gpu_mean_ms\":" << mean
               << ",\"gpu_p95_ms\":" << gpu[gpu.size() * 95 / 100]
               << ",\"allocation_bytes\":" << memory.allocationBytes << '}';
        output.flush();
        std::cout << "BENCH shadow=" << resolution << " cpu_median_ms=" << cpu[300]
                  << " gpu_mean_ms=" << mean << " allocation_bytes=" << memory.allocationBytes
                  << std::endl;
    }
    output << "]}\n";
}

} // namespace EngineTests
