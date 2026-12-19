#include "AsterRidge/Landscape.hpp"
#include "Common/SampleApplication.hpp"
#include "Temple.hpp"
#include <LuxEngine/Audio/AudioEngine.hpp>
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Runtime/ScenePlayer.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_video.h>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace {
using namespace Mere;
namespace fs = std::filesystem;
using Quality = SceneRenderQuality;

std::string utf8(const fs::path& path) {
    const auto v = path.u8string();
    return {v.begin(), v.end()};
}

struct Config {
    Quality quality = Quality::High;
    uint32 width = 1600, height = 900, frames = 0, view = 1;
    fs::path photo, sequence, sceneFile;
    bool demo = false, mute = false, twilight = false;

    bool recording() const {
        return !sequence.empty() || !photo.empty();
    }
};

struct View {
    Vec3 eye, aim;
    double fov;
};

View shot(unsigned index) {
    switch (index) {
    case 2:
        return {{-18, 5, 20}, {1, 10.4, -1}, 50};
    case 3:
        return {{18, 23, 27}, {0, 6.2, 1}, 49};
    case 4:
        return {{3, 10.8, 12}, {0, 10.6, 0}, 49};
    case 5:
        return {{-13.2, 1.8, 28.4}, {0, 8.3, 0}, 48};
    default:
        return {{0, 5.1, 33}, {0, 9.75, 0}, 43};
    }
}

View fly(double t) {
    t = std::fmod(t, 24.);
    const double angle = .67 * std::sin(t * Tau / 24);
    const double r = 26 + 7 * std::cos(t * Tau / 24);
    const double h = 5.1 + 12.2 * (.5 - .5 * std::cos(t * Tau / 24));
    return {
        {r * std::sin(angle), h, r * std::cos(angle)}, {0, 9.45 + .36 * std::sin(.55 * t), 0}, 44.};
}

View movie(double t) {
    if (t < 6)
        return {{-13.2 + 1.35 * t, 2.25 + .47 * t, 28.4 - .29 * t}, {0, 8.75 + .17 * t, 0}, 47.};
    if (t < 12) {
        const double a = (t - 9.) * .115;
        const double r = 13.2 + (t - 6.) * .85;
        return {{r * std::sin(a), 8.3 + (t - 6.) * .85, r * std::cos(a)}, {0, 10.7, 0}, 45.};
    }
    if (t < 18) {
        const double a = 1.06 - .105 * (t - 12.);
        return {{37 * std::sin(a), 27. - (t - 12.) * 1.72, 37 * std::cos(a)},
                {0, 6.4 + .36 * (t - 12.), 0},
                47.};
    }
    return {{-4.3 + .72 * (t - 18.), 4.65 + .17 * (t - 18.), 38.2 - 1.09 * (t - 18.)},
            {0, 9.6, 0},
            43.};
}

double smooth(double x) {
    x = std::clamp(x, 0., 1.);
    return x * x * (3 - 2 * x);
}

class MereApp final : public Application {
    Config config;
    AsterRidge::Landscape land;
    Temple temple;
    Renderer3D::Context renderer;
    Render3DSettings settings;
    std::vector<PointLight> lights;
    View manual{};
    double yaw = 0, pitch = 0, time = 0, flight = 0, released = -10;
    uint64 history = 1;
    uint32 ready = 0, presented = 0, written = 0;
    bool paused = false, loaded = false, pending = false, looking = false, audio = false;
    std::chrono::steady_clock::time_point first;
    fs::path base;

    void jump(View v) {
        manual = v;
        auto d = (v.aim - v.eye).Normalized();
        pitch = std::asin(d.y);
        yaw = std::atan2(d.x, -d.z);
        config.demo = false;
        ++history;
    }

    void grade(Quality q) {
        config.quality = q;
        const bool dark = config.twilight;
        settings = {};
        settings.shadowRange = 146;
        if (!ApplySceneRenderQuality(settings, q))
            throw std::runtime_error("품질 적용 실패");
        settings.imageBasedLighting = false;
        settings.dynamicAtmosphere = true;
        settings.dynamicSkyLighting = true;
        settings.environmentIntensity = dark ? .77f : 1.14f;
        settings.atmosphereSolarIrradiance = dark ? 2.7f : 6.2f;
        settings.environmentColor = dark ? Vec3{.18, .27, .54} : Vec3{.23, .33, .53};
        settings.sun.direction = dark ? Vec3{-.36, -.11, .92} : Vec3{-.53, -.34, .8};
        settings.sun.color = dark ? Vec3{1, .35, .16} : Vec3{1, .61, .36};
        settings.sun.intensity = dark ? 3.3f : 6.9f;
        settings.aerosolDensity = dark ? .84f : .48f;
        settings.cloudCoverage = dark ? .36f : .24f;
        settings.cloudShadowStrength = .12f;
        settings.windVelocity = {3, 1};
        settings.fog.color = dark ? Vec3{.27, .38, .71} : Vec3{.46, .61, .85};
        settings.fog.density = dark ? .00156f : .00103f;
        settings.fog.baseHeight = 43;
        settings.fog.heightFalloff = .0048f;
        settings.fog.anisotropy = .39f;
        settings.fog.multipleScattering = .18f;
        settings.fog.historyWeight = .84f;
        settings.fog.maxDistance = 2600;
        settings.fog.volumes = {{{-118, 44, 102}, 120, .004f, {1.3, .046, 1.1}, {}}};
        settings.rayTracing.maxDistance = 380;
        settings.rayTracing.indirectStrength = .21f;
        settings.rayTracing.inheritWaterReflections = false;
        settings.rayTracing.waterReflections = q != Quality::Balanced;
        settings.waterReflection.environmentPath =
            utf8(base / "assets/LakesideSunrise/lakeside_sunrise_water.hdr");
        settings.waterReflection.faceSize = 256;
        settings.waterReflection.intensity = dark ? .25f : .51f;
        settings.waterReflection.temporalAntialiasing = true;
        settings.localExposure = .24f;
        settings.bloomRadius = .83f;
        settings.bloomScatter = .73f;
        settings.bloomFireflySuppression = .26f;
        settings.vignette = .22f;
        settings.colorGrade.contrast = 1.16f;
        settings.colorGrade.saturation = 1.18f;
        settings.colorGrade.vibrance = .13f;
        settings.colorGrade.temperatureK = dark ? 6200 : 7000;
        settings.colorGrade.gamma = {1.06f, 1.07f, 1.105f};
        settings.colorGrade.lift = {.001f, .003f, .007f};
        if (!ValidateRender3DSettings(settings))
            throw std::runtime_error("화면 설정 오류");
        ++history;
        std::string title = "성륜의 호수   /   Astral Mere     ·     ";
        title += q == Quality::Balanced ? "균형" : q == Quality::High ? "높음" : "시네마틱";
        title += "     |     Space 공명     F 자동 비행     1~5 시점     T 시간대     F1~F3 품질";
        SDL_SetWindowTitle(GetWindow().GetNativeHandle(), title.c_str());
    }

    void light(Vec3 p, Vec3 c, float strength, float radius) {
        lights.push_back({Origin + p, c, strength, radius});
    }

    void exportScene() const {
        Scene scene;
        auto options = scene.GetSettings();
        options.renderLayer = "lux.astral-mere";
        options.render3D = settings;
        options.render3D.waterReflection.environmentPath.clear();
        options.exposure = config.twilight ? 1.22f : 1.05f;
        if (!scene.SetSettings(options))
            throw std::runtime_error("장면 설정을 저장할 수 없습니다.");
        constexpr std::array views{"성륜", "황금 첨탑", "호수 상공", "별의 심장", "수면"};
        for (unsigned i = 0; i < views.size(); ++i) {
            const auto v = shot(i + 1);
            auto entity = scene.CreateEntity(std::to_string(i + 1) + " · " + views[i]);
            auto& pose = entity.GetComponent<TransformComponent>();
            const auto forward = (v.aim - v.eye).Normalized();
            pose.position = Origin + v.eye;
            pose.rotation = {std::asin(forward.y), std::atan2(-forward.x, -forward.z), 0};
            auto& camera = entity.AddComponent<CameraComponent>();
            camera.isPrimary = i + 1 == config.view;
            camera.isPerspective = true;
            camera.fov = v.fov;
            camera.nearClip = .16;
            camera.farClip = 6500;
        }
        unsigned id = 0;
        for (const auto& light : lights) {
            auto entity = scene.CreateEntity("광원 " + std::to_string(++id));
            entity.GetComponent<TransformComponent>().position = light.position;
            auto& lamp = entity.AddComponent<PointLightComponent>();
            lamp.color = light.color;
            lamp.intensity = light.intensity;
            lamp.radius = light.radius;
        }
        const auto file = utf8(config.sceneFile);
        Scene restored;
        if (fs::exists(config.sceneFile) || !scene.Serialize(file) || !restored.Deserialize(file) ||
            restored.GetEntityCount() != scene.GetEntityCount())
            throw std::runtime_error("장면 내보내기 실패");
    }

    void OnInit() override {
        const auto* dir = SDL_GetBasePath();
        if (!dir)
            throw std::runtime_error("실행 경로 오류");
        base = fs::u8path(dir);
        auto& gpu = GetGpuDevice();
        renderer.Init(&gpu);
        land.Initialize(gpu, base / "assets", true, true);
        temple.build(gpu);
        grade(config.quality);
        temple.floor.paint.normalTexture = utf8(base / "assets/TropicalRock/normal.png");
        temple.floor.paint.normalScale = .28f;
        temple.floor.paint.triplanarScale = .44f;
        temple.trim.paint.normalTexture = temple.floor.paint.normalTexture;
        temple.trim.paint.normalScale = .085f;
        temple.trim.paint.triplanarScale = .72f;
        if (!config.demo)
            jump(shot(config.view));
        Input::BindAction("resonate", LuxKey::Space);
        Input::BindAction("fly", LuxKey::F);
        Input::BindAction("twilight", LuxKey::T);
        Input::BindAction("music", LuxKey::M);
        Input::BindAction("pause", LuxKey::P);
        Input::BindAction("reset", LuxKey::R);
        Input::BindAction("exit", LuxKey::Escape);
        Input::BindAction("balanced", LuxKey::F1);
        Input::BindAction("high", LuxKey::F2);
        Input::BindAction("cinematic", LuxKey::F3);
        Input::BindAction("one", LuxKey::Num1);
        Input::BindAction("two", LuxKey::Num2);
        Input::BindAction("three", LuxKey::Num3);
        Input::BindAction("four", LuxKey::Num4);
        Input::BindAction("five", LuxKey::Num5);
    }

    void OnUpdate(double dt) override {
        if (Input::WasActionPressed("exit")) {
            Close();
            return;
        }
        if (config.recording() || !loaded)
            return;
        if (config.frames) {
            time += dt;
            flight += dt;
            return;
        }
        if (Input::WasActionPressed("pause"))
            paused = !paused;
        if (Input::WasActionPressed("balanced"))
            grade(Quality::Balanced);
        if (Input::WasActionPressed("high"))
            grade(Quality::High);
        if (Input::WasActionPressed("cinematic"))
            grade(Quality::Cinematic);
        if (Input::WasActionPressed("twilight")) {
            config.twilight = !config.twilight;
            grade(config.quality);
        }
        if (Input::WasActionPressed("music") && audio) {
            config.mute = !config.mute;
            AudioEngine::SetMasterVolume(config.mute ? 0.f : 1.f);
        }
        if (Input::WasActionPressed("reset")) {
            jump(shot(1));
            paused = false;
            released = -10;
        }
        if (Input::WasActionPressed("fly")) {
            if (config.demo)
                jump(fly(flight));
            else {
                config.demo = true;
                flight = 0;
                ++history;
            }
        }
        int key = 1;
        for (auto name : {"one", "two", "three", "four", "five"}) {
            if (Input::WasActionPressed(name))
                jump(shot(key));
            ++key;
        }
        if (Input::WasActionPressed("resonate") && time - released > 5.6) {
            paused = false;
            released = time;
            if (audio && !config.mute)
                AudioEngine::PlaySound(utf8(base / "assets/ring.wav"), .6f);
        }
        if (!paused) {
            time += dt;
            if (config.demo)
                flight += dt;
        }
        const bool look = Input::IsMouseButtonPressed(LuxMouseButton::Right);
        if (look != looking) {
            looking = look;
            GetWindow().SetRelativeMouseMode(look);
            Input::ConsumeMouseDelta();
        }
        const auto axis = [](LuxKey a, LuxKey b) {
            return int(Input::IsKeyPressed(a)) - int(Input::IsKeyPressed(b));
        };
        const auto forward = axis(LuxKey::W, LuxKey::S), right = axis(LuxKey::D, LuxKey::A),
                   up = axis(LuxKey::E, LuxKey::Q);
        if (config.demo && (forward || right || up || look))
            jump(fly(flight));
        if (config.demo)
            return;
        auto [dx, dy] = Input::ConsumeMouseDelta();
        yaw += (look ? dx * .0024 : 0) + axis(LuxKey::L, LuxKey::J) * dt;
        pitch = std::clamp(pitch - (look ? dy * .0024 : 0) + axis(LuxKey::I, LuxKey::K) * dt, -1.51,
                           1.51);
        const auto facing = Vec3{std::sin(yaw), 0, -std::cos(yaw)};
        manual.eye += (facing * forward + Vec3{std::cos(yaw), 0, std::sin(yaw)} * right + Up * up) *
                      (dt * (Input::IsKeyPressed(LuxKey::LeftShift) ? 23. : 6.5));
        manual.eye.y = std::clamp(manual.eye.y, .45, 160.);
        manual.aim = manual.eye + facing * std::cos(pitch) + Up * std::sin(pitch);
    }

    void OnRender(float) override {
        auto& gpu = GetGpuDevice();
        uint32 w = 0, h = 0;
        GetWindow().GetFramebufferSize(w, h);
        if (!w || !h)
            return;
        const double t =
            config.sequence.empty() ? (config.photo.empty() ? time : 3.6) : written / 30.;
        const double pulse = config.sequence.empty() ? t - released : t - 7.;
        const double power = smooth(pulse / 1.35) * (1 - smooth((pulse - 2.35) / 3.));
        const double phase = Tau * smooth(pulse / 5.5);
        auto v = !config.sequence.empty() ? movie(t) : config.demo ? fly(flight) : manual;
        if (!config.sequence.empty() && written == 540 && !config.twilight) {
            config.twilight = true;
            grade(config.quality);
        }
        PerspectiveCamera camera(ToRadians(v.fov), double(w) / h, .16, 6500);
        camera.SetPosition(Origin + v.eye);
        camera.SetTarget(Origin + v.aim);
        camera.SetHistoryId(history + written / 180);
        lights.clear();
        light(Axis + Vec3{0, 0, 2.2}, {.055, .66, 1}, float(23 + 31 * power), 14);
        light({0, 4.9, 1.8}, {.06, .85, 1}, 15, 8);
        for (double s : {-1., 1.}) {
            for (int k = 0; k < 5; k++) {
                int i = 2 + 4 * k;
                light({s * 3.57, std::max(.88, 2.74 - i * .245) + 1.6, 7.15 + i * 1.42},
                      {1, .36, .074}, 6, 4.5f);
            }
            light({s * 10.4, 9, 1.1}, {1, .48, .14}, 13, 10);
            light({s * 7.6, 8.3, 6.2}, {1, .42, .06}, 8, 6);
        }
        settings.bloomIntensity = float((config.twilight ? .126 : .091) + power * .13);
        settings.weatherTime = t;
        land.UpdateWater(gpu, t);
        renderer.ResetStats();
        renderer.BeginScene(camera,
                            SceneRenderView(settings, config.twilight ? 1.22f : 1.05f, lights));
        land.Draw(renderer, camera, h);
        temple.draw(renderer, t, power, phase);
        renderer.EndScene();
        pending = config.recording() && ready >= 32;
        if (pending && !gpu.RequestFrameCapture())
            throw std::runtime_error("화면 캡처 요청 실패");
    }

    void OnFramePresented() override {
        auto& gpu = GetGpuDevice();
        if (++presented > 1800 && !loaded)
            throw std::runtime_error("에셋 시간 초과");
        if (!renderer.GetLastAssetError().empty())
            throw std::runtime_error(renderer.GetLastAssetError());
        if (!loaded &&
            (!renderer.IsWaterReflectionReady() || renderer.HasPendingMaterialTextures()))
            return;
        if (!loaded) {
            loaded = true;
            if (!config.sceneFile.empty())
                exportScene();
            first = std::chrono::steady_clock::now();
            if (!config.recording() && fs::exists(base / "assets/mere.wav")) {
                audio = AudioEngine::Init();
                if (audio) {
                    AudioEngine::SetMasterVolume(config.mute ? 0.f : 1.f);
                    audio = AudioEngine::PlayMusic(utf8(base / "assets/mere.wav"), true, .52f);
                    if (config.frames && audio)
                        audio = AudioEngine::PlaySound(utf8(base / "assets/ring.wav"), .25f);
                }
            }
        }
        ++ready;
        if (pending) {
            auto target = config.photo;
            if (!config.sequence.empty()) {
                std::ostringstream f;
                f << std::setw(4) << std::setfill('0') << written << ".ppm";
                target = config.sequence / f.str();
            }
            LuxSamples::WritePpmCapture(gpu, target);
            ++written;
        }
        if ((!config.photo.empty() && written == 1) ||
            (!config.sequence.empty() && written == 720) ||
            (config.frames && ready >= config.frames)) {
            auto stats = gpu.GetFrameStats();
            double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count();
            std::cout << "AstralMere frames=" << ready << " saved=" << written
                      << " RT=" << stats.rayTracedPasses << " DLSS=" << stats.dlssPasses
                      << " internal=" << stats.dlssRenderWidth << "x" << stats.dlssRenderHeight
                      << " TAA=" << stats.temporalResolvePasses << " GPU_ms=" << stats.gpuTimeMs
                      << " elapsed=" << seconds << " audio=" << audio
                      << " validation=" << gpu.GetCounters().validationErrors << std::endl;
            if (!stats.temporalResolvePasses || gpu.GetCounters().validationErrors)
                throw std::runtime_error("GPU 회귀 검사 실패");
            Close();
        }
    }

    void OnShutdown() override {
        if (looking)
            GetWindow().SetRelativeMouseMode(false);
        temple = Temple{};
        land = AsterRidge::Landscape{};
        renderer.Shutdown();
    }

public:
    explicit MereApp(Config c)
        : Application({"Astral Mere", c.width, c.height, false}), config(std::move(c)) {}

    bool complete() const {
        return !config.recording() || written == (config.sequence.empty() ? 1u : 720u);
    }
};

int Run(int argc, char** argv) {
    Config c;
    for (int i = 1; i < argc; i++) {
        std::string_view arg = argv[i];
        auto next = [&]() -> std::string_view {
            if (++i == argc)
                throw std::runtime_error("옵션 값 누락");
            return argv[i];
        };
        auto number = [&](unsigned low, unsigned high) {
            auto text = next();
            unsigned value = 0;
            auto [p, e] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (e != std::errc{} || p != text.data() + text.size() || value < low || value > high)
                throw std::runtime_error("잘못된 숫자");
            return value;
        };
        if (arg == "--help") {
            std::cout << "AstralMere [--quality balanced|high|cinematic] [--view 1..5] [--tour] "
                         "[--twilight] [--mute] [--size W H] [--frames N] [--capture file.ppm | "
                         "--sequence directory] [--export scene.lux]\n";
            return 0;
        } else if (arg == "--size") {
            c.width = number(320, 4096);
            c.height = number(240, 2160);
        } else if (arg == "--quality") {
            auto s = next();
            if (s == "balanced")
                c.quality = Quality::Balanced;
            else if (s == "high")
                c.quality = Quality::High;
            else if (s == "cinematic")
                c.quality = Quality::Cinematic;
            else
                throw std::runtime_error("잘못된 품질");
        } else if (arg == "--view")
            c.view = number(1, 5);
        else if (arg == "--tour")
            c.demo = true;
        else if (arg == "--mute")
            c.mute = true;
        else if (arg == "--frames")
            c.frames = number(1, 100000);
        else if (arg == "--smoke-test") {
            c.frames = 32;
            c.width = 960;
            c.height = 540;
        } else if (arg == "--twilight")
            c.twilight = true;
        else if (arg == "--capture")
            c.photo = fs::u8path(next());
        else if (arg == "--export")
            c.sceneFile = fs::u8path(next());
        else if (arg == "--sequence") {
            c.sequence = fs::u8path(next());
            c.demo = true;
        } else
            return 2;
    }
    if (!c.photo.empty() &&
        (!c.sequence.empty() || c.photo.extension() != ".ppm" || fs::exists(c.photo)))
        return 2;
    if (!c.sceneFile.empty()) {
        if (c.sceneFile.extension() != ".lux" || fs::exists(c.sceneFile) || c.frames)
            return 2;
        c.frames = 12;
    }
    if (c.recording() && c.frames)
        return 2;
    if (!c.sequence.empty()) {
        fs::create_directories(c.sequence);
        if (!fs::is_empty(c.sequence))
            return 2;
    }
    MereApp app(c);
    if (!app.Initialize())
        return 1;
    return app.Run() == 0 && app.complete() ? 0 : 1;
}
} // namespace
LUX_ENGINE_MAIN(Run)
