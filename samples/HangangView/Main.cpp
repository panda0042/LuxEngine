#include "HangangGeometry.hpp"

#include <LuxEngine/Application.hpp>
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Platform/Input.hpp>
#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <SDL3/SDL.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace LuxEngine;
using Clock = std::chrono::steady_clock;

struct Options {
    std::filesystem::path capture;
    std::filesystem::path captureSequence;
    uint32 width = 1760;
    uint32 height = 990;
    uint32 benchmarkFrames = 0;
    uint32 sequenceFrames = 0;
    bool explicitSize = false;
    bool rayTracing = true;
    bool waterRt = true;
    bool waterFilter = true;
    bool waterTemporal = true;
    bool reflectionRt = false;
    bool refractionRt = true;
    bool sunRt = true;
    bool localShadow = true;
    bool taa = true;
    bool post = true;
    bool display2 = false;
    bool fullscreen = false;
    bool smoke = false;
    bool benchmarkPan = false;
    bool benchmarkFastPan = false;
    bool sequenceFreezeScene = false;
};

SDL_DisplayID FindDisplay2() {
    int count = 0;
    auto* displays = SDL_GetDisplays(&count);
    SDL_DisplayID target = 0;
#if defined(_WIN32)
    for (int i = 0; displays && i < count; ++i) {
        const auto handle = static_cast<HMONITOR>(
            SDL_GetPointerProperty(SDL_GetDisplayProperties(displays[i]),
                                   SDL_PROP_DISPLAY_WINDOWS_HMONITOR_POINTER, nullptr));
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof monitor;
        if (handle && GetMonitorInfoW(handle, &monitor) &&
            std::wstring_view(monitor.szDevice) == LR"(\\.\DISPLAY2)") {
            target = displays[i];
            break;
        }
    }
#else
    if (displays && count >= 2)
        target = displays[1];
#endif
    SDL_free(displays);
    return target;
}

bool OnDisplay2(Window& window, SDL_DisplayID display) {
    auto* native = window.GetNativeHandle();
    if (!display || SDL_GetDisplayForWindow(native) != display)
        return false;
#if defined(_WIN32)
    const auto hwnd = static_cast<HWND>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(native), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof monitor;
    return hwnd && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL), &monitor) &&
           std::wstring_view(monitor.szDevice) == LR"(\\.\DISPLAY2)";
#else
    return true;
#endif
}

void PlaceOnDisplay2(Window& window, SDL_DisplayID display) {
    if (!display)
        throw std::runtime_error("두 번째 모니터를 찾지 못했습니다.");
    auto* native = window.GetNativeHandle();
    const auto centered = static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(display));
    if (!SDL_SetWindowPosition(native, centered, centered) || !SDL_SyncWindow(native) ||
        !OnDisplay2(window, display))
        throw std::runtime_error("한강 뷰를 DISPLAY2에 배치하지 못했습니다.");
    const auto* mode = SDL_GetCurrentDisplayMode(display);
    if (mode)
        std::cout << "display=DISPLAY2 mode=" << mode->w << 'x' << mode->h
                  << " refresh_hz=" << mode->refresh_rate << '\n';
}

std::filesystem::path FromUtf8(std::string_view path) {
    return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

bool ParseUnsigned(std::string_view text, uint32 minimum, uint32 maximum, uint32& number) {
    const auto [end, result] = std::from_chars(text.data(), text.data() + text.size(), number);
    return result == std::errc{} && end == text.data() + text.size() && number >= minimum &&
           number <= maximum;
}

bool ParseSize(std::string_view text, Options& options) {
    const auto split = text.find('x');
    if (split == std::string_view::npos)
        return false;
    return ParseUnsigned(text.substr(0, split), 640, 7680, options.width) &&
           ParseUnsigned(text.substr(split + 1), 360, 4320, options.height);
}

double FastPanOffset(uint64 frame) {
    constexpr double halfSweep = .26;
    const auto phase = static_cast<uint32>(frame % 120);
    const auto smooth = [](double t) { return t * t * (3 - 2 * t); };
    if (phase < 20 || phase >= 100)
        return -halfSweep;
    if (phase < 40)
        return halfSweep * (2 * smooth(double(phase - 20) / 20) - 1);
    if (phase < 80)
        return halfSweep;
    return halfSweep * (1 - 2 * smooth(double(phase - 80) / 20));
}

class HangangView final : public Application {
public:
    explicit HangangView(Options options)
        : Application({"한강의 푸른 저녁 · Hangang View", options.width, options.height,
                       options.benchmarkFrames == 0 && options.sequenceFrames == 0}),
          options_(std::move(options)) {}

    int Run() {
        const int status = Application::Run();
        return status == 0 && ((!options_.capture.empty() && !captureSaved_) ||
                               (options_.smoke && !reported_) ||
                               (sequenceFramesSaved_ != options_.sequenceFrames) ||
                               (options_.benchmarkFrames && !benchmarkComplete_))
                   ? 1
                   : status;
    }

private:
    void PrepareFallbackWater(GpuDevice& device) {
        const std::array waves{WaterWave{{1, .29}, .045, 10.6, .55, .3, .38},
                               WaterWave{{-.42, 1}, .027, 6.7, .68, 1.4, .29},
                               WaterWave{{.91, -.38}, .018, 4.6, .44, 2.9, .23}};
        if (!water_.Configure({{520, 172}, 168, 128, -.02}, waves) || !water_.SetTime(seconds_) ||
            !water_.SyncGpu(device))
            throw std::runtime_error("한강 수면을 준비하지 못했습니다.");
    }

    void PrepareWater(GpuDevice& device) {
        OceanSpectrumSettings spectrum;
        spectrum.resolution = 128;
        spectrum.patchLength = WaterPatchLength;
        spectrum.windDirection = {1, .29};
        spectrum.windSpeed = 3.8;
        spectrum.spectrumAmplitude = .000031;
        spectrum.choppiness = .33;
        spectrum.foamThreshold = .99;
        spectrum.seed = 137;
        spectrum.swells = {{{9, 3, .016, .3}, {-5, 12, .010, 1.4}, {17, -5, .005, 2.9}}};
        OceanSpectrum ocean;
        gpuWater_ = ocean.Initialize(spectrum) && fftWater_.UploadOcean(&device, ocean);
        if (!gpuWater_)
            PrepareFallbackWater(device);
    }

    void DrawWater() {
        if (gpuWater_) {
            constexpr int columns = 6, rows = 2;
            constexpr double columnWidth = 520.0 / columns, rowLength = 172.0 / rows;
            const auto scale =
                Mat4::Scale({columnWidth / WaterPatchLength, 1, rowLength / WaterPatchLength});
            for (int z = 0; z < rows; ++z)
                for (int x = 0; x < columns; ++x) {
                    const Vec3 center{-260 + (x + .5) * columnWidth, -.02,
                                      -144 + (z + .5) * rowLength};
                    renderer_.DrawMesh(fftWater_, Mat4::Translate(center) * scale, waterMaterial_);
                }
        } else {
            renderer_.DrawMesh(water_.GetMesh(), Mat4::Translate({0, 0, -58}), waterMaterial_);
        }
    }

    void ConfigureLighting(const std::filesystem::path& assets) {
        settings_.sun = {{.72, -.052, .69}, {1, .79, .66}, .48f};
        settings_.environmentColor = {.15, .20, .28};
        settings_.environmentIntensity = 1.13f;
        settings_.showSkybox = true;
        settings_.imageBasedLighting = true;
        const auto sky = (assets / "HangangView" / "blue-hour.hdr").u8string();
        settings_.environmentPath.assign(sky.begin(), sky.end());
        settings_.waterReflection = {settings_.environmentPath, 0, 1.0f, 256};
        settings_.shadows = true;
        settings_.shadowRange = 260.f;
        settings_.shadowResolution = 4096;
        settings_.virtualShadows = true;
        settings_.fog = {{.39, .52, .72}, .0016f, 450.f, .024f, 0, .18f, false};
        settings_.rayTracing.inheritWaterReflections = false;
        settings_.rayTracing.maxDistance = 420;
        settings_.rayTracing.maxBounces = 1;
        waterMaterial_ = WaterSurface::MakeMaterial();
        waterMaterial_.albedoColor = {.59f, .75f, .85f, 1};
        waterMaterial_.roughness = .37f;
        waterMaterial_.specularAntialiasing = options_.waterFilter;
        waterMaterial_.water->absorption = {.30f, .135f, .074f};
    }

    void OnInit() override {
        if (options_.display2) {
            display_ = FindDisplay2();
            PlaceOnDisplay2(GetWindow(), display_);
        }
        if (options_.fullscreen) {
            auto* native = GetWindow().GetNativeHandle();
            if (!SDL_SetWindowFullscreen(native, true) || !SDL_SyncWindow(native))
                throw std::runtime_error("한강 뷰를 전체 화면으로 전환하지 못했습니다.");
        }
        auto& device = GetGpuDevice();
        const auto info = device.GetInfo();
        hardwareRt_ = info.rayTracing;
        std::cout << "gpu=" << info.deviceName << " hardware_ray_queries=" << hardwareRt_
                  << std::endl;
        renderer_.Init(&device);
        const char* base = SDL_GetBasePath();
        if (!base)
            throw std::runtime_error("리소스 디렉터리를 찾지 못했습니다.");
        const auto assets = FromUtf8(base) / "assets";
        world_.Upload(device, assets);
        PrepareWater(device);
        ConfigureLighting(assets);
        if (options_.sequenceFrames) {
            std::filesystem::create_directories(options_.captureSequence);
            if (!std::filesystem::is_empty(options_.captureSequence))
                throw std::runtime_error("연속 캡처에는 비어 있는 출력 폴더를 사용하세요.");
        }
        ResetCamera();
        waitStart_ = Clock::now();
    }

    void OnEvent(Event& event) override {
        Application::OnEvent(event);
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<KeyPressedEvent>([&](const KeyPressedEvent& key) {
            const auto code = static_cast<LuxKey>(key.GetKeyCode());
            if (key.IsRepeat() ||
                ((options_.benchmarkFrames || options_.sequenceFrames) && code != LuxKey::Escape))
                return false;
            switch (code) {
            case LuxKey::Escape:
                Close();
                break;
            case LuxKey::R:
                options_.rayTracing = !options_.rayTracing;
                break;
            case LuxKey::T:
                options_.taa = !options_.taa;
                break;
            case LuxKey::B:
                options_.post = !options_.post;
                break;
            case LuxKey::F:
                options_.waterFilter = !options_.waterFilter;
                waterMaterial_.specularAntialiasing = options_.waterFilter;
                break;
            case LuxKey::Y:
                options_.waterTemporal = !options_.waterTemporal;
                break;
            case LuxKey::L:
                options_.localShadow = !options_.localShadow;
                break;
            case LuxKey::Space:
                paused_ = !paused_;
                break;
            case LuxKey::Home:
                ResetCamera();
                break;
            default:
                return false;
            }
            return true;
        });
        if (options_.benchmarkFrames || options_.sequenceFrames)
            return;
        dispatcher.Dispatch<WindowLostFocusEvent>([&](const WindowLostFocusEvent&) {
            if (looking_)
                StopLooking();
            return false;
        });
        dispatcher.Dispatch<MouseButtonPressedEvent>([&](const MouseButtonPressedEvent& mouse) {
            if (mouse.GetMouseButton() != static_cast<int32>(LuxMouseButton::Right))
                return false;
            Input::ConsumeMouseDelta();
            looking_ = GetWindow().SetRelativeMouseMode(true);
            return looking_;
        });
        dispatcher.Dispatch<MouseButtonReleasedEvent>([&](const MouseButtonReleasedEvent& mouse) {
            if (!looking_ || mouse.GetMouseButton() != static_cast<int32>(LuxMouseButton::Right))
                return false;
            StopLooking();
            return true;
        });
    }

    void StopLooking() {
        GetWindow().SetRelativeMouseMode(false);
        Input::ConsumeMouseDelta();
        looking_ = false;
    }

    void ResetCamera() {
        yaw_ = InitialYaw +
               (options_.benchmarkFastPan || options_.sequenceFrames ? FastPanOffset(0) : 0.0);
        pitch_ = -.035;
        eye_ = {22, 5.5, 38.7};
    }

    void OnUpdate(double dt) override {
        if (options_.smoke || !options_.capture.empty() || options_.benchmarkFrames ||
            options_.sequenceFrames)
            return;
        if (!paused_)
            seconds_ += dt;
        if (looking_) {
            const auto [dx, dy] = Input::ConsumeMouseDelta();
            yaw_ += dx * .0025;
            pitch_ = std::clamp(pitch_ - dy * .0025, -.68, .66);
        }
        const double forward =
            double(Input::IsKeyPressed(LuxKey::W)) - Input::IsKeyPressed(LuxKey::S);
        const double side = double(Input::IsKeyPressed(LuxKey::D)) - Input::IsKeyPressed(LuxKey::A);
        const double speed = 6.5 * dt / std::max(1., std::hypot(forward, side));
        eye_ += Vec3{std::sin(yaw_), 0, -std::cos(yaw_)} * (forward * speed);
        eye_ += Vec3{std::cos(yaw_), 0, std::sin(yaw_)} * (side * speed);
        eye_.z = std::clamp(eye_.z, 30.6, 44.0);
        eye_.x = std::clamp(eye_.x, -65., 90.);
    }

    void OnRender(float) override {
        uint32 width = 0, height = 0;
        GetWindow().GetFramebufferSize(width, height);
        if ((options_.benchmarkFrames || options_.sequenceFrames) && reported_) {
            if (width != diagnosticWidth_ || height != diagnosticHeight_)
                throw std::runtime_error("측정 도중 프레임버퍼 크기가 변경됐습니다.");
            const uint64 frame = options_.sequenceFrames ? sequenceFramesSaved_ : benchmarkStep_++;
            const double time = static_cast<double>(frame) * GetFixedUpdateStep();
            seconds_ = InitialTime + (options_.sequenceFreezeScene ? 0.0 : time);
            if (options_.benchmarkFastPan || options_.sequenceFrames)
                yaw_ = InitialYaw + FastPanOffset(frame);
            else if (options_.benchmarkPan)
                yaw_ = InitialYaw + .23 * std::sin(.65 * time);
        }
        if (gpuWater_ && !fftWater_.UpdateOcean(static_cast<float>(seconds_))) {
            fftWater_.Release();
            gpuWater_ = false;
            PrepareFallbackWater(GetGpuDevice());
        }
        PerspectiveCamera camera(ToRadians(FieldOfView),
                                 double(std::max(1u, width)) / std::max(1u, height), .16, 670);
        camera.SetPosition(eye_);
        camera.SetTarget(eye_ + Vec3{std::sin(yaw_) * std::cos(pitch_), std::sin(pitch_),
                                     -std::cos(yaw_) * std::cos(pitch_)});
        const bool rt = options_.rayTracing && hardwareRt_;
        settings_.rayTracing.reflections = rt && options_.reflectionRt;
        settings_.rayTracing.waterReflections = rt && options_.waterRt;
        settings_.waterReflection.temporalAntialiasing =
            options_.waterTemporal && settings_.rayTracing.waterReflections;
        settings_.rayTracing.refractions = rt && options_.refractionRt;
        settings_.rayTracing.shadows = rt && options_.sunRt;
        settings_.temporalAntialiasing = options_.taa;
        settings_.screenSpaceAntialiasing = !options_.taa;
        settings_.bloomIntensity = options_.post ? .29f : 0.f;
        settings_.bloomThreshold = .72f;
        const bool localShadow = rt && options_.localShadow;
        const std::array lights{
            PointLight{{24.75, 4.90, 30.82}, {1, .79, .59}, 7.8f, 12.f, localShadow},
            PointLight{{13.95, 4.90, 30.82}, {1, .81, .64}, 6.0f, 12.f, localShadow},
            PointLight{{24, 5.8, 39.9}, {.52, .66, 1}, 4.3f, 10.f},
            PointLight{{-43, 5.2, -39}, {.34, .55, 1}, 2.55f, 19.f},
            PointLight{{-19, 5.1, -70}, {.47, .47, 1}, 2.6f, 20.f},
            PointLight{{7, 5.1, -105}, {.56, .42, 1}, 2.1f, 17.f}};
        GetGpuDevice().Clear(.023f, .037f, .07f, 1);
        renderer_.BeginScene(camera, settings_, 1.10f, lights);
        world_.Draw(renderer_, seconds_);
        DrawWater();
        renderer_.EndScene();
        if (!renderer_.GetLastAssetError().empty())
            throw std::runtime_error(renderer_.GetLastAssetError());
    }

    void RecordBenchmark(const GpuFrameStats& stats) {
        const uint64 lastFrame = benchmarkFirstFrame_ + options_.benchmarkFrames - 1;
        if (stats.gpuTimingFrame >= benchmarkFirstFrame_ && stats.gpuTimingFrame <= lastFrame &&
            stats.gpuTimingFrame > benchmarkGpuFrame_) {
            benchmarkGpuFrame_ = stats.gpuTimingFrame;
            if (std::isfinite(stats.gpuTimeMs) && stats.gpuTimeMs >= 0)
                benchmarkGpuMs_.push_back(stats.gpuTimeMs);
        }
        if (stats.gpuTimingFrame < lastFrame && stats.frameIndex < lastFrame + BenchmarkGpuTail)
            return;
        const auto count = benchmarkGpuMs_.size();
        if (count != options_.benchmarkFrames)
            throw std::runtime_error("벤치마크 GPU 타임스탬프가 누락됐습니다 (" +
                                     std::to_string(count) + "/" +
                                     std::to_string(options_.benchmarkFrames) + ").");
        std::sort(benchmarkGpuMs_.begin(), benchmarkGpuMs_.end());
        const auto percentile = [&](size_t percent) {
            return benchmarkGpuMs_[(percent * count + 99) / 100 - 1];
        };
        std::cout << std::fixed << std::setprecision(3)
                  << "HANGANG_BENCHMARK resolution=" << diagnosticWidth_ << 'x' << diagnosticHeight_
                  << " pan=" << options_.benchmarkPan << " fast_pan=" << options_.benchmarkFastPan
                  << " warmup_frames=" << BenchmarkWarmup << " frames=" << options_.benchmarkFrames
                  << " gpu_samples=" << count << " gpu_p50_ms=" << percentile(50)
                  << " gpu_p95_ms=" << percentile(95) << " gpu_fft=" << gpuWater_
                  << " water_rt=" << settings_.rayTracing.waterReflections
                  << " reflection_rt=" << settings_.rayTracing.reflections
                  << " refraction_rt=" << settings_.rayTracing.refractions
                  << " sun_rt=" << settings_.rayTracing.shadows << " local_shadows="
                  << (options_.rayTracing && hardwareRt_ && options_.localShadow)
                  << " water_filter=" << options_.waterFilter
                  << " water_temporal=" << settings_.waterReflection.temporalAntialiasing
                  << " water_temporal_resolve_passes=" << stats.waterTemporalResolvePasses
                  << " water_temporal_history_passes=" << stats.waterTemporalHistoryPasses
                  << std::endl;
        benchmarkComplete_ = true;
        Close();
    }

    void QueueCapture() {
        if (!GetGpuDevice().RequestFrameCapture())
            throw std::runtime_error("한강 화면 캡처를 예약하지 못했습니다.");
        capturePending_ = true;
    }

    void SaveCapture(const std::filesystem::path& path) {
        GpuFrameCapture image;
        if (!GetGpuDevice().ReadFrameCapture(image) || !image.width || !image.height ||
            image.rgba.size() != static_cast<size_t>(image.width) * image.height * 4 ||
            (options_.sequenceFrames &&
             (image.width != diagnosticWidth_ || image.height != diagnosticHeight_)))
            throw std::runtime_error("한강 화면 캡처를 읽지 못했습니다.");
        std::ofstream out(path, std::ios::binary);
        out << "P6\n" << image.width << ' ' << image.height << "\n255\n";
        std::vector<char> row(static_cast<size_t>(image.width) * 3);
        for (size_t y = 0; y < image.height; ++y) {
            const auto* rgba =
                reinterpret_cast<const char*>(image.rgba.data()) + y * image.width * 4;
            for (size_t x = 0; x < image.width; ++x)
                std::copy_n(rgba + x * 4, 3, row.data() + x * 3);
            out.write(row.data(), static_cast<std::streamsize>(row.size()));
        }
        out.close();
        if (!out)
            throw std::runtime_error("한강 화면 캡처를 저장하지 못했습니다.");
    }

    void OnFramePresented() override {
        if (reported_ && !capturePending_ && !options_.benchmarkFrames)
            return;
        const auto stats = GetGpuDevice().GetFrameStats();
        if (GetGpuDevice().GetCounters().validationErrors)
            throw std::runtime_error("한강 뷰 GPU 검증 오류");
        if (reported_ && options_.benchmarkFrames) {
            RecordBenchmark(stats);
            return;
        }
        if (capturePending_) {
            capturePending_ = false;
            if (options_.sequenceFrames) {
                std::ostringstream name;
                name << "frame-" << std::setfill('0') << std::setw(4) << sequenceFramesSaved_
                     << ".ppm";
                SaveCapture(options_.captureSequence / name.str());
                std::cout << std::setprecision(12)
                          << "HANGANG_SEQUENCE_FRAME index=" << sequenceFramesSaved_
                          << " simulation_s=" << seconds_ << " yaw_rad=" << yaw_
                          << " pitch_rad=" << pitch_ << " fov_y_deg=" << FieldOfView << '\n';
                if (++sequenceFramesSaved_ < options_.sequenceFrames)
                    QueueCapture();
                else
                    Close();
                return;
            }
            SaveCapture(options_.capture);
            captureSaved_ = true;
            Close();
            return;
        }
        if (Clock::now() - waitStart_ > std::chrono::seconds(45))
            throw std::runtime_error("한강 씬 준비 제한 시간을 넘겼습니다.");
        const bool expectsRt = settings_.rayTracing.Enabled() ||
                               (options_.rayTracing && hardwareRt_ && options_.localShadow);
        if (!renderer_.IsEnvironmentReady() || !renderer_.IsWaterReflectionReady() ||
            !stats.waterReflectionPasses || renderer_.GetStats().meshCount == 0 ||
            (expectsRt && !stats.rayTracedPasses) ||
            (options_.taa && !stats.temporalHistoryPasses) ||
            (settings_.waterReflection.temporalAntialiasing && !stats.waterTemporalHistoryPasses)) {
            stableFrames_ = 0;
            return;
        }
        if (++stableFrames_ < (options_.capture.empty() && !options_.sequenceFrames ? 4 : 18))
            return;
        if (options_.display2 && !OnDisplay2(GetWindow(), display_)) {
            PlaceOnDisplay2(GetWindow(), display_);
            stableFrames_ = 0;
            return;
        }
        std::cout << "scene_ready=1 ray_traced_passes=" << stats.rayTracedPasses
                  << " temporal_resolve_passes=" << stats.temporalResolvePasses
                  << " temporal_history_passes=" << stats.temporalHistoryPasses
                  << " temporal_motion_draws=" << stats.objectMotionDraws
                  << " volumetric_fog_passes=" << stats.volumetricFogPasses
                  << " water_reflection_passes=" << stats.waterReflectionPasses
                  << " water_rt=" << settings_.rayTracing.waterReflections
                  << " reflection_rt=" << settings_.rayTracing.reflections
                  << " refraction_rt=" << settings_.rayTracing.refractions
                  << " sun_rt=" << settings_.rayTracing.shadows << " local_shadows="
                  << (options_.rayTracing && hardwareRt_ && options_.localShadow)
                  << " water_filter=" << options_.waterFilter
                  << " water_temporal=" << settings_.waterReflection.temporalAntialiasing
                  << " water_temporal_resolve_passes=" << stats.waterTemporalResolvePasses
                  << " water_temporal_history_passes=" << stats.waterTemporalHistoryPasses
                  << " gpu_fft=" << gpuWater_
                  << " multiscale_bloom=" << (settings_.bloomIntensity > 0)
                  << " validation_errors=" << GetGpuDevice().GetCounters().validationErrors
                  << " gpu_ms=" << stats.gpuTimeMs
                  << (options_.display2 ? " verified_display=DISPLAY2" : "") << std::endl;
        reported_ = true;
        if (options_.sequenceFrames) {
            GetWindow().GetFramebufferSize(diagnosticWidth_, diagnosticHeight_);
            QueueCapture();
        } else if (!options_.capture.empty()) {
            QueueCapture();
        } else if (options_.benchmarkFrames) {
            benchmarkFirstFrame_ = stats.frameIndex + BenchmarkWarmup + 1;
            GetWindow().GetFramebufferSize(diagnosticWidth_, diagnosticHeight_);
            benchmarkGpuMs_.reserve(options_.benchmarkFrames);
        } else if (options_.smoke)
            Close();
    }

    void OnShutdown() override {
        fftWater_.Release();
        water_.ReleaseGpu();
        world_.Release();
        renderer_.Shutdown();
    }

    static constexpr double WaterPatchLength = 86;
    static constexpr double FieldOfView = 48;
    static constexpr double InitialYaw = -.23;
    static constexpr double InitialTime = 7.3;
    static constexpr uint32 BenchmarkWarmup = 60;
    static constexpr uint32 BenchmarkGpuTail = 16;
    Options options_;
    HangangGeometry world_;
    WaterSurface water_;
    Mesh3D fftWater_;
    Renderer3D::Context renderer_;
    Render3DSettings settings_;
    Material3D waterMaterial_;
    Vec3 eye_{};
    SDL_DisplayID display_ = 0;
    double yaw_ = 0, pitch_ = 0, seconds_ = InitialTime;
    bool looking_ = false, paused_ = false, hardwareRt_ = false, gpuWater_ = false;
    bool capturePending_ = false, captureSaved_ = false, reported_ = false;
    bool benchmarkComplete_ = false;
    uint64 benchmarkFirstFrame_ = 0, benchmarkGpuFrame_ = 0;
    uint64 benchmarkStep_ = 0;
    uint32 diagnosticWidth_ = 0, diagnosticHeight_ = 0;
    uint32 sequenceFramesSaved_ = 0;
    std::vector<double> benchmarkGpuMs_;
    int stableFrames_ = 0;
    Clock::time_point waitStart_;
};

int Run(int argc, char* argv[]) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        if (argument == "--help") {
            std::cout << "SampleHangangView [--display2] [--fullscreen] [--size WIDTHxHEIGHT]\n"
                         "  [--capture FILE.ppm | --capture-sequence DIR [--sequence-frames N] "
                         "[--sequence-freeze-scene]\n"
                         "   | --smoke-test | --benchmark-frames N [--benchmark-pan | "
                         "--benchmark-fast-pan]]\n"
                         "  [--rt-off] [--water-rt-off] [--reflection-rt-on | --reflection-rt-off] "
                         "[--refraction-rt-off] "
                         "[--sun-rt-off]\n  [--local-shadow-off] [--water-filter-off] "
                         "[--water-temporal-off] [--taa-off] [--post-off]\n";
            return 0;
        }
        if (argument == "--display2")
            options.display2 = true;
        else if (argument == "--fullscreen")
            options.fullscreen = true;
        else if (argument == "--smoke-test")
            options.smoke = true;
        else if (argument == "--rt-off")
            options.rayTracing = false;
        else if (argument == "--water-rt-off")
            options.waterRt = false;
        else if (argument == "--water-filter-off")
            options.waterFilter = false;
        else if (argument == "--water-temporal-off")
            options.waterTemporal = false;
        else if (argument == "--reflection-rt-on")
            options.reflectionRt = true;
        else if (argument == "--reflection-rt-off")
            options.reflectionRt = false;
        else if (argument == "--refraction-rt-off")
            options.refractionRt = false;
        else if (argument == "--sun-rt-off")
            options.sunRt = false;
        else if (argument == "--local-shadow-off")
            options.localShadow = false;
        else if (argument == "--taa-off")
            options.taa = false;
        else if (argument == "--post-off")
            options.post = false;
        else if (argument == "--benchmark-pan")
            options.benchmarkPan = true;
        else if (argument == "--benchmark-fast-pan")
            options.benchmarkFastPan = true;
        else if (argument == "--sequence-freeze-scene")
            options.sequenceFreezeScene = true;
        else if (argument == "--benchmark-frames" && i + 1 < argc) {
            if (!ParseUnsigned(argv[++i], 1, 10000, options.benchmarkFrames)) {
                std::cerr << "벤치마크 프레임 수는 1~10000이어야 합니다.\n";
                return 2;
            }
        } else if (argument == "--sequence-frames" && i + 1 < argc) {
            if (!ParseUnsigned(argv[++i], 1, 360, options.sequenceFrames)) {
                std::cerr << "연속 캡처 프레임 수는 1~360이어야 합니다.\n";
                return 2;
            }
        } else if (argument == "--capture-sequence" && i + 1 < argc)
            options.captureSequence = FromUtf8(argv[++i]);
        else if (argument == "--capture" && i + 1 < argc)
            options.capture = FromUtf8(argv[++i]);
        else if (argument == "--size" && i + 1 < argc && ParseSize(argv[++i], options))
            options.explicitSize = true;
        else {
            std::cerr << "지원하지 않는 옵션 " << argument << '\n';
            return 2;
        }
    }
    if (((options.benchmarkPan || options.benchmarkFastPan) && !options.benchmarkFrames) ||
        (options.benchmarkPan && options.benchmarkFastPan)) {
        std::cerr << "--benchmark-frames와 함께 사용할 시점 경로는 하나만 지정하세요.\n";
        return 2;
    }
    if ((options.sequenceFrames || options.sequenceFreezeScene) &&
        options.captureSequence.empty()) {
        std::cerr << "연속 캡처 옵션은 --capture-sequence와 함께 사용하세요.\n";
        return 2;
    }
    const auto runModes = static_cast<int>(options.smoke) +
                          static_cast<int>(!options.capture.empty()) +
                          static_cast<int>(!options.captureSequence.empty()) +
                          static_cast<int>(options.benchmarkFrames != 0);
    if (runModes > 1) {
        std::cerr << "캡처, 벤치마크, 스모크 테스트는 각각 실행하세요.\n";
        return 2;
    }
    if (!options.captureSequence.empty() && !options.sequenceFrames)
        options.sequenceFrames = 120;
    if (options.smoke && !options.explicitSize) {
        options.width = 640;
        options.height = 360;
    }
    HangangView game(std::move(options));
    return game.Initialize() ? game.Run() : 1;
}
} // namespace

LUX_ENGINE_MAIN(Run)
