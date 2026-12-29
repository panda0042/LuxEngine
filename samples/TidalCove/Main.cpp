#include "Cove.hpp"
#include <Common/SampleApplication.hpp>
#include <LuxEngine/EntryPoint.hpp>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <locale>
#include <numeric>
#include <sstream>

namespace {
using namespace Cove;
namespace fs = std::filesystem;

struct Config {
    uint32 width = 1920, height = 1080;
    uint32 frames = 1164;
    bool demo = true, smoke = false, mute = false, dlss = false, foam = false;
    bool benchmark = false;
    bool sand = false;
    bool fracture = false;
    bool field = false;
    bool ocean = false;
    bool bubbles = false;
    bool reef = false, sunset = false, enhanced = true;
    bool fullscreen = false, testWindow = false;
    bool allGrains = false;
    double at = 0;
    fs::path capture, sequence;

    bool scripted() const {
        return !capture.empty() || !sequence.empty() || smoke || benchmark || testWindow;
    }

    int simulationRate() const {
        return fracture ? 2400 : sand ? 240 : 60;
    }
};

struct Metrics {
    using Clock = std::chrono::steady_clock;
    Clock::time_point start, simulated, prepared, previousPresent;
    uint64 lastGpuFrame = 0;
    std::vector<double> cpu, gpu, post, simulation, geometry, wait, upload, shadow, scene, bytes;
    std::vector<double> intervals, fence, drawing;

    void Record(const GpuFrameStats& stats) {
        cpu.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        simulation.push_back(std::chrono::duration<double, std::milli>(simulated - start).count());
        geometry.push_back(std::chrono::duration<double, std::milli>(prepared - simulated).count());
        drawing.push_back(cpu.back() - simulation.back() - geometry.back());
        fence.push_back(stats.cpuWaitMs);
        wait.push_back(stats.uploadWaitMs);
        upload.push_back(stats.uploadCpuMs);
        bytes.push_back(double(stats.uploadBytes));
        if (stats.gpuTimingFrame > lastGpuFrame && stats.gpuTimeMs > 0) {
            lastGpuFrame = stats.gpuTimingFrame;
            gpu.push_back(stats.gpuTimeMs);
            post.push_back(stats.gpuPostTimeMs);
            shadow.push_back(stats.gpuShadowTimeMs);
            scene.push_back(stats.gpuSceneColorTimeMs);
        }
    }

    void Presented(bool measured) {
        const auto now = Clock::now();
        if (measured)
            intervals.push_back(
                std::chrono::duration<double, std::milli>(now - previousPresent).count());
        previousPresent = now;
    }

    void Print() {
        const auto mean = [](const auto& values) {
            return values.empty()
                       ? -1.
                       : std::accumulate(values.begin(), values.end(), 0.) / double(values.size());
        };
        const auto p95 = [](auto& values) {
            std::sort(values.begin(), values.end());
            return values.empty() ? -1. : values[values.size() * 95 / 100];
        };
        std::sort(intervals.begin(), intervals.end());
        const auto percentile = [&](size_t p) {
            return intervals.at((intervals.size() * p + 99) / 100 - 1);
        };
        std::cout << "benchmark frames=" << cpu.size() << " timed=" << gpu.size()
                  << " cpu_submit_ms=" << mean(cpu) << " cpu_submit_p95_ms=" << p95(cpu)
                  << " gpu_mean_ms=" << mean(gpu) << " gpu_p95_ms=" << p95(gpu)
                  << " gpu_post_ms=" << mean(post) << " sim_ms=" << mean(simulation)
                  << " geometry_ms=" << mean(geometry) << " upload_wait_ms=" << mean(wait)
                  << " upload_ms=" << mean(upload) << " upload_bytes=" << mean(bytes)
                  << " gpu_shadow_ms=" << mean(shadow) << " gpu_scene_ms=" << mean(scene)
                  << " draw_ms=" << mean(drawing) << " cpu_wait_ms=" << mean(fence)
                  << " interval_ms=" << mean(intervals) << " interval_p50_ms=" << percentile(50)
                  << " interval_p95_ms=" << percentile(95) << " interval_p99_ms=" << percentile(99)
                  << " interval_max_ms=" << intervals.back() << " over_16ms="
                  << std::count_if(intervals.begin(), intervals.end(),
                                   [](double t) { return t > 16.67; })
                  << " over_33ms="
                  << std::count_if(intervals.begin(), intervals.end(),
                                   [](double t) { return t > 33.33; })
                  << ' ';
    }
};

class Beach final : public Application {
    Config cfg;
    Metrics metrics;
    World world;
    Renderer3D::Context renderer;
    Render3DSettings settings;
    View view = Tour(0);
    uint32 warm = 0, frame = 0, tick = 0, wait = 0;
    uint64 cut = 1;
    bool ready = false, paused = false, grab = false, drag = false, looking = false,
         pending = false, audio = false;
    double yaw = 0, pitch = 0;
    double playedImpact = -20;

    void UpdateTitle() {
        if (cfg.scripted())
            return;
        std::string title = "Tidal Cove  |  ";
        if (cfg.ocean) {
            title += cfg.reef ? "암초" : cfg.bubbles ? "거품 근접" : "바다";
            title += cfg.sunset ? " · 노을" : " · 낮";
            title += cfg.enhanced ? " · 새 후처리" : " · 기존 후처리";
            title += "  |  T 조명  ·  H 후처리 비교  ·  P 일시 정지";
        } else {
            title +=
                "F 직접 조작  ·  왼쪽 끌기  ·  Space 던지기  ·  E 회수  ·  4 거품  ·  5~7 모래";
        }
        title += "  |  8 바다  ·  9 거품 근접  ·  0 암초  ·  F11 전체 화면";
        SDL_SetWindowTitle(GetWindow().GetNativeHandle(), title.c_str());
    }

    static View FoamView() {
        return {{-.87, .56, .84}, {-.37, 0, -.08}, 51};
    }

    View DemoView(double seconds) const {
        if (cfg.reef)
            return ReefView(seconds);
        if (cfg.bubbles)
            return {{-.98, .48, .79}, {-.92, .035, -.43}, 54};
        if (cfg.ocean)
            return OceanView(seconds);
        if (cfg.field)
            return FieldView(seconds);
        if (cfg.fracture)
            return world.FractureView(seconds);
        if (cfg.sand)
            return {{-.592, .183, .694}, {-.405, .112, .53}, 38};
        return cfg.foam ? FoamView() : Tour(seconds);
    }

    void Seek(double seconds) {
        const int rate = cfg.simulationRate();
        for (int i = 0; i < int(std::round(seconds * rate)); ++i)
            world.Direct(double(i) / rate, 1. / rate);
        view = DemoView(seconds);
    }

    void SandReplay(bool enabled, bool fracture = false) {
        if (cfg.ocean)
            SetOcean(false);
        cfg.demo = true;
        cfg.foam = false;
        cfg.sand = enabled;
        cfg.fracture = fracture;
        cfg.field = false;
        paused = grab = drag = false;
        if (looking) {
            GetWindow().SetRelativeMouseMode(false);
            looking = false;
        }
        if (fracture)
            world.BeginFracture();
        else
            world.Reset();
        Seek(enabled ? 1.85 : 0.);
        ++cut;
    }

    void SetOcean(bool active, bool bubbles = false, bool reef = false) {
        cfg.ocean = active;
        cfg.bubbles = bubbles;
        cfg.reef = reef;
        cfg.demo = true;
        cfg.foam = cfg.sand = cfg.field = cfg.fracture = false;
        if (!active || !world.IsOcean())
            world.SetOcean(active);
        settings = active ? OceanLighting(cfg.sunset, cfg.enhanced) : Lighting();
        settings.dlss = settings.dlssQuality = cfg.dlss;
        view = DemoView(world.time);
        UpdateTitle();
        grab = drag = paused = false;
        if (looking) {
            GetWindow().SetRelativeMouseMode(false);
            looking = false;
        }
        ++cut;
    }

    void OnInit() override {
        if (cfg.scripted() &&
            !(SDL_GetWindowFlags(GetWindow().GetNativeHandle()) & SDL_WINDOW_HIDDEN))
            throw std::runtime_error("자동 실행 창이 표시되었습니다.");
        if (!cfg.scripted()) {
            SDL_SetWindowMinimumSize(GetWindow().GetNativeHandle(), 320, 240);
            if (cfg.fullscreen)
                GetWindow().SetFullscreen(true);
        }
        auto& gpu = GetGpuDevice();
        renderer.Init(&gpu);
        world.Init(gpu);
        settings = Lighting();
        settings.dlss = cfg.dlss;
        settings.dlssQuality = cfg.dlss;
        Input::BindAction("pick", LuxMouseButton::Left);
        Input::BindAction("retrieve", LuxKey::E);
        Input::BindAction("throw", LuxKey::Space);
        Input::BindAction("tour", LuxKey::F);
        Input::BindAction("pause", LuxKey::P);
        Input::BindAction("reset", LuxKey::R);
        Input::BindAction("dive", LuxKey::Num2);
        Input::BindAction("shore", LuxKey::Num1);
        Input::BindAction("glint", LuxKey::Num3);
        Input::BindAction("foam", LuxKey::Num4);
        Input::BindAction("sand", LuxKey::Num5);
        Input::BindAction("fracture", LuxKey::Num6);
        Input::BindAction("field", LuxKey::Num7);
        Input::BindAction("ocean", LuxKey::Num8);
        Input::BindAction("bubbles", LuxKey::Num9);
        Input::BindAction("reef", LuxKey::Num0);
        Input::BindAction("sunset", LuxKey::T);
        Input::BindAction("grading", LuxKey::H);
        Input::BindAction("all-grains", LuxKey::G);
        Input::BindAction("escape", LuxKey::Escape);
        Input::BindAction("fullscreen", LuxKey::F11);
        Input::BindAction("mute", LuxKey::M);
        if (cfg.smoke)
            cfg.at = 17.98;
        if (cfg.ocean || cfg.bubbles || cfg.reef)
            SetOcean(true, cfg.bubbles, cfg.reef);
        else
            UpdateTitle();
        if (cfg.fracture)
            world.BeginFracture();
        if (cfg.scripted() || cfg.sand || cfg.fracture)
            Seek(cfg.at);
        if (!cfg.scripted() || cfg.smoke) {
            audio = AudioEngine::Init();
            if (audio) {
                AudioEngine::SetMasterVolume(cfg.mute ? 0.f : 1.f);
                audio = AudioEngine::PlayMusic(Path(AssetRoot() / "LakesideOcean/surf.wav"), true,
                                               .34f);
            }
        }
        if (!cfg.scripted() && !cfg.sand && !cfg.fracture) {
            view = DemoView(0);
            if (!cfg.demo)
                manual(view);
        }
    }

    void manual(View v) {
        if (cfg.fracture)
            world.Reset();
        cfg.fracture = false;
        cfg.field = false;
        cfg.demo = false;
        cfg.sand = false;
        view = v;
        const auto d = (v.aim - v.eye).Normalized();
        pitch = std::asin(d.y);
        yaw = std::atan2(d.x, -d.z);
        grab = world.held;
        drag = false;
        ++cut;
    }

    void OnUpdate(double dt) override {
        if (Input::WasActionPressed("escape")) {
            Close();
            return;
        }
        if (!cfg.scripted() && Input::WasActionPressed("fullscreen")) {
            auto& window = GetWindow();
            window.SetFullscreen(!window.IsFullscreen());
            ++cut;
        }
        if (!ready || cfg.scripted())
            return;
        if (Input::WasActionPressed("all-grains")) {
            cfg.allGrains = !cfg.allGrains;
            ++cut;
        }
        if (Input::WasActionPressed("ocean"))
            SetOcean(!cfg.ocean || cfg.bubbles || cfg.reef);
        if (Input::WasActionPressed("bubbles"))
            SetOcean(true, !cfg.bubbles);
        if (Input::WasActionPressed("reef"))
            SetOcean(true, false, !cfg.reef);
        if (cfg.ocean &&
            (Input::WasActionPressed("sunset") || Input::WasActionPressed("grading"))) {
            cfg.sunset ^= Input::WasActionPressed("sunset");
            cfg.enhanced ^= Input::WasActionPressed("grading");
            settings = OceanLighting(cfg.sunset, cfg.enhanced);
            settings.dlss = settings.dlssQuality = cfg.dlss;
            UpdateTitle();
            ++cut;
        }
        if (cfg.ocean && (Input::WasActionPressed("reset") || Input::WasActionPressed("foam") ||
                          Input::WasActionPressed("shore") || Input::WasActionPressed("dive") ||
                          Input::WasActionPressed("glint")))
            SetOcean(false);
        if (Input::WasActionPressed("pause"))
            paused = !paused;
        if (Input::WasActionPressed("mute") && audio) {
            cfg.mute = !cfg.mute;
            AudioEngine::SetMasterVolume(cfg.mute ? 0.f : 1.f);
        }
        if (Input::WasActionPressed("reset")) {
            world.Reset();
            manual(Tour(0));
            paused = false;
        }
        if (Input::WasActionPressed("tour")) {
            if (cfg.demo)
                manual(view);
            else if (cfg.ocean)
                SetOcean(true, cfg.bubbles, cfg.reef);
            else {
                world.Reset();
                cfg.demo = true;
                cfg.foam = false;
                paused = false;
                ++cut;
            }
        }
        if (Input::WasActionPressed("shore"))
            manual(Tour(2.5));
        if (Input::WasActionPressed("dive"))
            manual(Tour(29.2));
        if (Input::WasActionPressed("glint"))
            manual(Tour(37.4));
        if (Input::WasActionPressed("foam")) {
            cfg.field = false;
            if (cfg.fracture)
                SandReplay(false);
            cfg.sand = false;
            if (cfg.demo) {
                cfg.foam = !cfg.foam;
                view = DemoView(world.time);
                ++cut;
            } else {
                manual(FoamView());
            }
        }
        if (Input::WasActionPressed("sand"))
            SandReplay(!cfg.sand);
        if (Input::WasActionPressed("fracture"))
            SandReplay(false, !cfg.fracture);
        if (Input::WasActionPressed("field")) {
            const bool entering = !cfg.field;
            SandReplay(false);
            cfg.field = entering;
            view = DemoView(world.time);
        }
        if (cfg.demo &&
            (Input::WasActionPressed("pick") || Input::WasActionPressed("throw") ||
             Input::WasActionPressed("retrieve") || Input::IsKeyPressed(LuxKey::W) ||
             Input::IsKeyPressed(LuxKey::A) || Input::IsKeyPressed(LuxKey::S) ||
             Input::IsKeyPressed(LuxKey::D) || Input::IsMouseButtonPressed(LuxMouseButton::Right)))
            manual(view);
        if (paused)
            return;
        if (cfg.demo) {
            if (cfg.fracture && world.time >= .175) {
                SandReplay(false, true);
            } else if (cfg.sand && world.time >= 3.4) {
                SandReplay(true);
            } else if (!cfg.ocean && world.time >= Duration) {
                world.Reset();
                ++cut;
            }
            world.Direct(world.time, 1. / cfg.simulationRate());
            view = DemoView(world.time);
            return;
        }
        const bool look = Input::IsMouseButtonPressed(LuxMouseButton::Right);
        if (look != looking) {
            looking = look;
            GetWindow().SetRelativeMouseMode(look);
            Input::ConsumeMouseDelta();
        }
        auto [dx, dy] = Input::ConsumeMouseDelta();
        if (look) {
            yaw += dx * .0025;
            pitch = std::clamp(pitch - dy * .0025, -1.54, 1.45);
        }
        const Vec3 f{std::sin(yaw), 0, -std::cos(yaw)}, right{std::cos(yaw), 0, std::sin(yaw)};
        const Vec3 dir = f * std::cos(pitch) + Up * std::sin(pitch);
        const auto axis = [](LuxKey a, LuxKey b) {
            return int(Input::IsKeyPressed(a)) - int(Input::IsKeyPressed(b));
        };
        view.eye += (right * axis(LuxKey::D, LuxKey::A) + dir * axis(LuxKey::W, LuxKey::S) +
                     Up * axis(LuxKey::Z, LuxKey::Q)) *
                    (2.15 * dt);
        view.eye.x = std::clamp(view.eye.x, -7., 7.);
        view.eye.z = std::clamp(view.eye.z, -16., 5.);
        view.eye.y = std::clamp(view.eye.y, world.Bed(view.eye.x, view.eye.z) + .16, 5.);
        view.aim = view.eye + dir;
        if (cfg.ocean) {
            world.Step(dt);
            return;
        }
        if (Input::WasActionPressed("retrieve")) {
            grab = true;
            drag = false;
        }
        const auto [mx, my] = Input::GetMousePosition();
        const double width = std::max(1u, GetWindow().GetWidth());
        const double height = std::max(1u, GetWindow().GetHeight());
        const auto scale = std::tan(ToRadians(view.fov) * .5);
        const auto ray = look ? dir
                              : (dir + right * ((2. * mx - width) / height * scale) +
                                 right.Cross(dir) * ((1. - 2. * my / height) * scale))
                                    .Normalized();
        if (Input::WasActionPressed("pick")) {
            auto v = world.rock - view.eye;
            auto delta = v - ray * v.Dot(ray);
            if (grab || (v.Dot(ray) > 0 && delta.Dot(delta) < .12)) {
                grab = true;
                drag = true;
            }
        }
        if (grab) {
            const bool press = Input::IsMouseButtonPressed(LuxMouseButton::Left);
            if (drag && !press) {
                world.Throw(ray * 2. + world.velocity * .25);
                grab = drag = false;
            } else if (Input::WasActionPressed("throw")) {
                world.Throw(dir * 6.7 + Up * 1.08);
                grab = drag = false;
            } else {
                auto target = view.eye + dir * 1.48 - Up * .12;
                if (press) {
                    double distance = 1.;
                    for (; distance < 4.; distance += .023) {
                        auto p = view.eye + ray * distance;
                        if (p.y < world.Bed(p.x, p.z) + .02)
                            break;
                    }
                    target = view.eye + ray * distance;
                }
                world.Hold(world.rock + (target - world.rock) * (1. - std::exp(-23 * dt)), dt,
                           press);
            }
        }
        world.Step(dt);
    }

    void OnRender(float) override {
        if (cfg.benchmark)
            metrics.start = Metrics::Clock::now();
        if (!cfg.sequence.empty() || cfg.benchmark) {
            const auto rate = cfg.simulationRate();
            while (tick < frame * 2) {
                world.Direct(cfg.at + double(tick) / rate, 1. / rate);
                ++tick;
            }
            view = DemoView(cfg.at + double(tick) / rate);
        }
        auto& gpu = GetGpuDevice();
        if (audio && playedImpact != world.entry.time) {
            playedImpact = world.entry.time;
            if (playedImpact >= 0)
                AudioEngine::PlaySound(Path(AssetRoot() / "TidalCove/impact.wav"), .56f);
        }
        if (cfg.benchmark)
            metrics.simulated = Metrics::Clock::now();
        world.field = cfg.field;
        world.allGrains = cfg.allGrains;
        uint32 width = 0, height = 0;
        if (!GetWindow().GetFramebufferSize(width, height) || !width || !height)
            return;
        world.viewportHeight = height;
        const auto sea = world.Prepare(gpu, settings, view.eye);
        if (cfg.benchmark)
            metrics.prepared = Metrics::Clock::now();
        settings.shadowRange = cfg.fracture ? 1.f : cfg.sand ? 1.5f : 16.f;
        settings.shadowResolution = cfg.fracture ? 4096 : 2048;
        settings.shadowNormalBias = cfg.fracture ? .00004f : cfg.sand ? .00018f : .001f;
        settings.gtaoRadius = cfg.fracture ? .0016f : cfg.sand ? .018f : .4f;
        settings.contactShadowDistance = cfg.fracture ? .004f : cfg.sand ? .022f : .22f;
        settings.focusDistance =
            cfg.fracture ? float(std::sqrt((view.eye - view.aim).Dot(view.eye - view.aim))) : .31f;
        settings.depthOfFieldRadius = cfg.fracture ? 13.f : cfg.sand ? 4.5f : 0.f;
        PerspectiveCamera camera(ToRadians(view.fov), double(width) / height,
                                 cfg.fracture ? .002
                                 : cfg.sand   ? .005
                                              : .023,
                                 cfg.fracture ? 2. : 900.);
        camera.SetPosition(view.eye);
        camera.SetTarget(view.aim);
        camera.SetHistoryId(cut);
        renderer.BeginScene(camera, LuxEngine::SceneRenderView(settings, 1.05f, {}, sea));
        world.Draw(renderer, camera);
        renderer.EndScene();
        if (cfg.benchmark && warm >= 30) {
            metrics.Record(gpu.GetFrameStats());
            ++frame;
        }
        pending = cfg.testWindow ? ready && warm % 4 == 3
                                 : warm >= 14 && (!cfg.sequence.empty() || !cfg.capture.empty());
        if (pending && !gpu.RequestFrameCapture())
            throw std::runtime_error("캡처 요청 실패");
    }

    void OnFramePresented() override {
        if (cfg.benchmark)
            metrics.Presented(warm >= 30);
        auto& gpu = GetGpuDevice();
        if (!renderer.GetLastAssetError().empty())
            throw std::runtime_error(renderer.GetLastAssetError());
        if (!ready && (!renderer.IsEnvironmentReady() || !renderer.IsWaterReflectionReady() ||
                       renderer.HasPendingMaterialTextures())) {
            if (++wait > 2400)
                throw std::runtime_error("에셋 시간 초과");
            return;
        }
        if (!ready && (!cfg.capture.empty() || !cfg.sequence.empty())) {
            const auto stats = gpu.GetFrameStats();
            // 그림자와 TAA는 8프레임, DLSS 품질 모드는 18프레임 주기로 반복된다.
            const uint32 period = stats.dlssPasses ? 72u : 8u;
            if (stats.frameIndex % period != 0)
                return;
            ++cut;
        }
        ready = true;
        ++warm;
        if (pending && cfg.testWindow) {
            auto& window = GetWindow();
            uint32 width = 0, height = 0;
            GpuFrameCapture result;
            const bool resizable =
                SDL_GetWindowFlags(window.GetNativeHandle()) & SDL_WINDOW_RESIZABLE;
            if (!resizable || window.IsFullscreen() || !window.GetFramebufferSize(width, height) ||
                !gpu.ReadFrameCapture(result) || !width || !height || result.width != width ||
                result.height != height || world.viewportHeight != height ||
                window.GetWidth() != (frame == 1 ? 1024u : 1280u) ||
                window.GetHeight() != (frame == 1 ? 768u : 720u))
                throw std::runtime_error("창과 출력 해상도가 일치하지 않습니다");
            std::cout << "window=" << width << "x" << height << std::endl;
            ++frame;
            if (frame < 3 && !window.SetSize(frame == 1 ? 1024 : 1280, frame == 1 ? 768 : 720))
                throw std::runtime_error("창 크기 변경 실패");
            if (frame == 3)
                std::cout << "window_sizes=3" << std::endl;
        } else if (pending) {
            auto file = cfg.capture;
            if (!cfg.sequence.empty()) {
                std::ostringstream name;
                name << std::setw(4) << std::setfill('0') << frame << ".ppm";
                file = cfg.sequence / name.str();
            }
            LuxSamples::WritePpmCapture(gpu, file);
            ++frame;
        }
        if (cfg.scripted() && Complete()) {
            const auto stats = gpu.GetFrameStats();
            if (cfg.benchmark)
                metrics.Print();
            std::cout << "TidalCove frames=" << frame << " impacts=" << world.impacts
                      << " bed_grains=" << world.layerStats.grains
                      << " foam_mm=" << world.peakFoamThickness * 1000.
                      << " reef_drops=" << world.ImpactDrops()
                      << " patches=" << world.layerStats.patches
                      << " instanced=" << stats.instancedObjects
                      << " batches=" << stats.instancedDrawCalls << " draws=" << stats.drawCalls
                      << " particles=" << world.particles.Grains().size()
                      << " fractures=" << world.particles.Fractures()
                      << " raised_m3=" << world.suspendedVolume << " depth=" << world.dug
                      << " dlss=" << stats.dlssPasses << " taa=" << stats.temporalResolvePasses
                      << " internal=" << stats.dlssRenderWidth << "x" << stats.dlssRenderHeight
                      << " gpu_ms=" << stats.gpuTimeMs
                      << " errors=" << gpu.GetCounters().validationErrors << std::endl;
            if (gpu.GetCounters().validationErrors ||
                (cfg.smoke && (!world.impacts || world.dug < .1)))
                throw std::runtime_error("해안 검사 실패");
            Close();
        }
    }

    void OnShutdown() override {
        if (looking)
            GetWindow().SetRelativeMouseMode(false);
        world = World{};
        renderer.Shutdown();
    }

public:
    explicit Beach(Config opt)
        : Application({"Tidal Cove  |  해안 준비 중", opt.width, opt.height, true, opt.scripted()}),
          cfg(opt) {}

    bool Complete() const {
        if (cfg.smoke)
            return warm >= 20;
        return !cfg.scripted() || frame == (!cfg.capture.empty() ? 1u : cfg.frames);
    }
};

int run(int argc, char** argv) {
    Config c;
    bool hasFrames = false, hasTime = false, hasSize = false, windowed = false;
    for (int i = 1; i < argc; i++) {
        std::string_view arg(argv[i]);
        auto next = [&]() {
            if (++i >= argc || !*argv[i])
                throw std::runtime_error("옵션 값 누락");
            return std::string_view(argv[i]);
        };
        auto number = [&](double low, double high) {
            auto s = next();
            // macOS libc++ does not provide floating-point std::from_chars.
            double v = 0;
            std::istringstream input{std::string(s)};
            input.imbue(std::locale::classic());
            input >> std::noskipws >> v;
            if (s.front() == '+' || input.fail() || !input.eof() || !(v >= low && v <= high))
                throw std::runtime_error("잘못된 옵션");
            return v;
        };
        auto file = [&]() {
            auto v = next();
            return fs::path(
                std::u8string_view(reinterpret_cast<const char8_t*>(v.data()), v.size()));
        };
        if (arg == "--help") {
            std::cout << "SampleTidalCove --demo --manual --foam --sand --fracture --field --ocean "
                         "--bubbles --reef --sunset --plain-post --all-grains "
                         "--windowed --fullscreen --size W H "
                         "--capture NEW.ppm "
                         "--time S --sequence DIR --benchmark --frames 1..1164 --mute --dlss\n";
            return 0;
        }
        if (arg == "--test-contacts") {
            World w;
            w.Reset();
            std::array<double, 121> dryBed{};
            double liftChange = 0;
            for (int n = 0; n < 2328; n++) {
                const Vec3 previous = w.rock;
                w.Direct(n / 60.);
                if (n == 161 || n == 176) {
                    for (size_t k = 0; k < dryBed.size(); ++k) {
                        const double h = w.Bed(-.54 + .025 * (k % 11), .50 + .025 * (k / 11));
                        if (n == 161)
                            dryBed[k] = h;
                        else
                            liftChange = std::max(liftChange, std::abs(h - dryBed[k]));
                    }
                    if (n == 176) {
                        std::cout << "lift_bed_change_m=" << liftChange << '\n';
                        if (liftChange > .0001)
                            return 1;
                    }
                }
                double volume = 0;
                for (const auto& g : w.particles.Grains())
                    volume += g.Volume();
                if (std::abs(w.suspendedVolume - volume) > 1.e-13)
                    return 1;
                const auto travel = w.rock - previous;
                if (n > 0 && travel.Dot(travel) > .18 * .18) {
                    std::cerr << "stone jumped at step " << n << std::endl;
                    return 1;
                }
                if (n % 6 == 0)
                    for (int column = -50; column <= 50; column++)
                        for (int j = -16; j <= 100; j++) {
                            auto h = w.Bed(column / 32., j / 32.);
                            if (!std::isfinite(h) || h > .112 * j / 32. + .25) {
                                std::cerr << "unstable sand " << n << " " << column << " " << j
                                          << " " << h << std::endl;
                                return 1;
                            }
                        }
            }
            std::cout << "impacts=" << w.impacts << " depth=" << w.dug << " sediment=" << w.cloud
                      << " fractures=" << w.particles.Fractures() << std::endl;
            if (w.impacts < 2 || w.dug < .12 || w.cloud < 28 || !std::isfinite(w.rock.y) ||
                !w.particles.Fractures())
                return 1;
            w.Reset();
            return w.impacts == 0 && w.dug == 0 && w.held && w.particles.Grains().empty() ? 0 : 1;
        } else if (arg == "--demo")
            c.demo = true;
        else if (arg == "--manual")
            c.demo = false;
        else if (arg == "--foam")
            c.foam = true;
        else if (arg == "--sand")
            c.sand = true;
        else if (arg == "--fracture")
            c.fracture = true;
        else if (arg == "--field")
            c.field = true;
        else if (arg == "--ocean")
            c.ocean = true;
        else if (arg == "--bubbles")
            c.bubbles = true;
        else if (arg == "--reef")
            c.reef = true;
        else if (arg == "--sunset")
            c.sunset = true;
        else if (arg == "--plain-post")
            c.enhanced = false;
        else if (arg == "--all-grains")
            c.allGrains = true;
        else if (arg == "--benchmark")
            c.benchmark = true;
        else if (arg == "--windowed")
            windowed = true;
        else if (arg == "--fullscreen")
            c.fullscreen = true;
        else if (arg == "--test-window")
            c.testWindow = true;
        else if (arg == "--size") {
            hasSize = true;
            c.width = uint32(number(320, 3840));
            c.height = uint32(number(240, 2160));
        } else if (arg == "--mute")
            c.mute = true;
        else if (arg == "--dlss")
            c.dlss = true;
        else if (arg == "--smoke-test") {
            c.smoke = true;
            c.width = 960;
            c.height = 540;
        } else if (arg == "--time") {
            hasTime = true;
            c.at = number(0, 38.8);
        } else if (arg == "--capture")
            c.capture = file();
        else if (arg == "--sequence")
            c.sequence = file();
        else if (arg == "--frames") {
            const auto frames = number(1, 1164);
            if (std::floor(frames) != frames)
                return 2;
            c.frames = uint32(frames);
            hasFrames = true;
        } else
            return 2;
    }
    if (c.fullscreen && (windowed || c.scripted()))
        return 2;
    if (c.testWindow) {
        if (hasSize || hasFrames || c.smoke || c.benchmark || !c.sequence.empty() ||
            !c.capture.empty())
            return 2;
        c.frames = 3;
    }
    if (!hasSize && (c.testWindow || !c.scripted())) {
        c.width = 1280;
        c.height = 720;
    }
    if ((c.sand || c.fracture) && (c.foam || !c.demo || c.smoke || (c.sand && c.fracture)))
        return 2;
    if (c.field && (c.foam || c.sand || c.fracture || !c.demo || c.smoke))
        return 2;
    if (c.sunset && !c.reef && !c.bubbles)
        c.ocean = true;
    if (!c.enhanced && !(c.ocean || c.reef || c.bubbles))
        return 2;
    if ((c.ocean || c.bubbles || c.reef) &&
        (c.field || c.foam || c.sand || c.fracture || !c.demo || c.smoke ||
         int(c.ocean) + int(c.reef) + int(c.bubbles) > 1))
        return 2;
    if (c.fracture && !hasFrames && !c.sequence.empty())
        c.frames = 210;
    if (c.fracture && (c.at > .5 || (!c.sequence.empty() && c.at + (c.frames - 1) / 1200. > .5)))
        return 2;
    if (c.sand && !hasTime)
        c.at = 1.85;
    if (c.sand && !hasFrames && !c.sequence.empty())
        c.frames = 180;
    if (c.benchmark && !hasFrames)
        c.frames = 120;
    if (c.benchmark && (c.smoke || !c.capture.empty() || !c.sequence.empty()))
        return 2;
    if (hasFrames && c.sequence.empty() && !c.benchmark)
        return 2;
    if ((c.benchmark || !c.sequence.empty()) &&
        c.at + (c.frames - 1) * 2. / c.simulationRate() >= Duration)
        return 2;
    if (!c.capture.empty() && (fs::exists(c.capture) || fs::is_symlink(c.capture) ||
                               c.capture.extension() != ".ppm" || !c.sequence.empty() || c.smoke))
        return 2;
    if (!c.sequence.empty()) {
        if (c.smoke)
            return 2;
        fs::create_directories(c.sequence);
        if (!fs::is_empty(c.sequence))
            return 2;
    }
    Beach app(c);
    if (!app.Initialize())
        return 1;
    return app.Run() == 0 && app.Complete() ? 0 : 1;
}
} // namespace
LUX_ENGINE_MAIN(run)
