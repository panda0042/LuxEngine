#include <RainyCreek/Capture.hpp>
#include <RainyCreek/Catalog.hpp>
#include <RainyCreek/CreekApplication.hpp>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <numeric>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace RainyCreek {
namespace le = LuxEngine;

namespace {

constexpr unsigned BenchmarkWarmup = 72;

#ifdef _WIN32
HMONITOR NativeMonitor(SDL_DisplayID display) {
    return static_cast<HMONITOR>(SDL_GetPointerProperty(
        SDL_GetDisplayProperties(display), SDL_PROP_DISPLAY_WINDOWS_HMONITOR_POINTER, nullptr));
}
#endif

SDL_DisplayID FindMonitor(unsigned number) {
    int count = 0;
    std::unique_ptr<SDL_DisplayID, decltype(&SDL_free)> displays(SDL_GetDisplays(&count), SDL_free);
    if (!displays)
        return 0;
#ifdef _WIN32
    const auto name = L"\\\\.\\DISPLAY" + std::to_wstring(number);
    for (int i = 0; i < count; ++i) {
        const auto id = displays.get()[i];
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(NativeMonitor(id), reinterpret_cast<MONITORINFO*>(&info)) &&
            name == info.szDevice)
            return id;
    }
    return 0;
#else
    return number <= static_cast<unsigned>(count) ? displays.get()[number - 1] : 0;
#endif
}

bool IsOnMonitor(SDL_Window* window, SDL_DisplayID monitor) {
    if (SDL_GetDisplayForWindow(window) != monitor)
        return false;
#ifdef _WIN32
    const auto native = static_cast<HWND>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    return native && MonitorFromWindow(native, MONITOR_DEFAULTTONULL) == NativeMonitor(monitor);
#else
    return true;
#endif
}

OrbitState CinematicOrbit(double time) {
    const double phase = time * .24;
    return {static_cast<float>(.16 + .11 * std::sin(phase)),
            static_cast<float>(.145 + .02 * std::sin(phase + .8)),
            static_cast<float>(8.0 + .25 * std::cos(phase)),
            {-.11 + .14 * std::sin(phase), 1.04, -2.25}};
}

} // namespace

CreekApplication::CreekApplication(Options options, Catalog catalog)
    : Application({"Rainy Creek | LuxEngine", options.width, options.height}),
      options_(std::move(options)), catalog_(std::move(catalog)),
      state_(options_.lighting, options_.lamps) {}

CreekApplication::~CreekApplication() {
    Shutdown();
}

void CreekApplication::OnInit() {
    if (options_.monitor) {
        auto* window = GetWindow().GetNativeHandle();
        monitor_ = FindMonitor(options_.monitor);
        if (!monitor_)
            throw std::runtime_error("지정한 모니터를 찾을 수 없습니다.");
        const int center = static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(monitor_));
        if (!SDL_SetWindowPosition(window, center, center) || !SDL_SyncWindow(window) ||
            !IsOnMonitor(window, monitor_))
            throw std::runtime_error("지정한 모니터에 Rainy Creek 창을 배치하지 못했습니다.");
        SDL_Rect bounds{};
        if (!SDL_GetDisplayBounds(monitor_, &bounds))
            throw std::runtime_error("지정한 모니터의 화면 영역을 확인하지 못했습니다.");
        std::cout << "Rainy Creek: 모니터 " << options_.monitor << " (" << bounds.x << ", "
                  << bounds.y << ", " << bounds.w << "×" << bounds.h << ")\n"
                  << std::flush;
    }
    cinematic_ = options_.cinematic;
    enhanced_ = options_.enhanced;
    renderer_.Initialize(GetGpuDevice(), std::move(catalog_), !options_.unoptimized,
                         !options_.fixedTime);
    if (options_.fixedTime)
        state_.SetTime(*options_.fixedTime);
    const bool vsync =
        options_.benchmark ? options_.benchmarkVsync : !options_.smoke && !options_.disableVsync;
    if (!GetWindow().SetVSync(vsync) && options_.benchmark)
        throw std::runtime_error("벤치마크에서 수직 동기화 설정을 적용하지 못했습니다.");
    vsync_ = GetWindow().IsVSync();
    UpdateWindowTitle();
    if (options_.benchmark)
        benchmarkFrameMs_.reserve(options_.frames);
    if (!options_.trace.empty())
        benchmarkTrace_.reserve(options_.frames);
}

void CreekApplication::UpdateWindowTitle() {
    std::string title =
        enhanced_ ? "Rainy Creek | LuxEngine — 개선" : "Rainy Creek | LuxEngine — 이전";
    title += vsync_ ? " | VSync 켜짐" : " | VSync 꺼짐";
    SDL_SetWindowTitle(GetWindow().GetNativeHandle(), title.c_str());
}

void CreekApplication::Execute(Command command) {
    state_.Apply(command);
    if (command == Command::Reset) {
        orbit_.Reset();
        cinematic_ = options_.cinematic;
        cinematicStart_.reset();
        cinematicStartTime_.reset();
        orbiting_ = panning_ = false;
        enhanced_ = options_.enhanced;
        UpdateWindowTitle();
    }
}

bool CreekApplication::EnvironmentReady() const {
    const auto& settings = state_.GetSettings();
    return renderer_.EnvironmentReady(settings.lighting, enhanced_ && settings.water);
}

void CreekApplication::UpdateCamera(double renderTime, float elapsedSeconds) {
    if (!cinematic_)
        return;
    const auto target = CinematicOrbit(renderTime);
    if (cinematicStart_) {
        if (!cinematicStartTime_)
            cinematicStartTime_ = elapsedSeconds;
        const double progress = (elapsedSeconds - *cinematicStartTime_) / .65;
        if (progress < 1) {
            orbit_.SetState(BlendOrbit(*cinematicStart_, target, progress));
            return;
        }
        cinematicStart_.reset();
        cinematicStartTime_.reset();
    }
    orbit_.SetState(target);
}

void CreekApplication::OnEvent(le::Event& event) {
    // 닫기/크기 변경은 기본 Application 처리도 반드시 거칩니다.
    Application::OnEvent(event);
    if (options_.benchmark)
        return;
    le::EventDispatcher dispatcher(event);
    dispatcher.Dispatch<le::MouseMovedEvent>([&](le::MouseMovedEvent& moved) {
        // 현재 Window API는 focus-lost 콜백을 발행하지 않으므로 실제 상태로 드래그를 해제합니다.
        if (!GetWindow().HasFocus() || !le::Input::IsMouseButtonPressed(le::LuxMouseButton::Left))
            orbiting_ = false;
        if (!GetWindow().HasFocus() || !le::Input::IsMouseButtonPressed(le::LuxMouseButton::Middle))
            panning_ = false;
        const float dx = moved.GetX() - mouseX_;
        const float dy = moved.GetY() - mouseY_;
        mouseX_ = moved.GetX();
        mouseY_ = moved.GetY();
        if (orbiting_)
            orbit_.Drag(dx, dy);
        if (panning_)
            orbit_.Pan(dx, dy);
        return orbiting_ || panning_;
    });
    dispatcher.Dispatch<le::MouseButtonPressedEvent>([&](le::MouseButtonPressedEvent& pressed) {
        if (!GetWindow().HasFocus())
            return false;
        const auto [x, y] = le::Input::GetMousePosition();
        mouseX_ = x;
        mouseY_ = y;
        if (pressed.GetMouseButton() == static_cast<int>(le::LuxMouseButton::Left)) {
            orbiting_ = true;
        } else if (pressed.GetMouseButton() == static_cast<int>(le::LuxMouseButton::Middle))
            panning_ = true;
        if (orbiting_ || panning_) {
            cinematic_ = false;
            cinematicStart_.reset();
            cinematicStartTime_.reset();
        }
        return orbiting_ || panning_;
    });
    dispatcher.Dispatch<le::MouseButtonReleasedEvent>([&](le::MouseButtonReleasedEvent& released) {
        if (released.GetMouseButton() == static_cast<int>(le::LuxMouseButton::Left))
            orbiting_ = false;
        if (released.GetMouseButton() == static_cast<int>(le::LuxMouseButton::Middle))
            panning_ = false;
        return false;
    });
    dispatcher.Dispatch<le::MouseScrolledEvent>([&](le::MouseScrolledEvent& scrolled) {
        cinematic_ = false;
        cinematicStart_.reset();
        cinematicStartTime_.reset();
        orbit_.Zoom(scrolled.GetYOffset());
        return true;
    });
    dispatcher.Dispatch<le::KeyPressedEvent>([&](le::KeyPressedEvent& pressed) {
        if (pressed.IsRepeat())
            return false;
        switch (static_cast<le::LuxKey>(pressed.GetKeyCode())) {
        case le::LuxKey::Space:
            Execute(Command::Pause);
            break;
        case le::LuxKey::Escape:
        case le::LuxKey::R:
            Execute(Command::Reset);
            break;
        case le::LuxKey::L:
            Execute(Command::Lighting);
            break;
        case le::LuxKey::P:
            Execute(Command::Lamps);
            break;
        case le::LuxKey::S:
            Execute(Command::Shadows);
            break;
        case le::LuxKey::W:
            Execute(Command::Rain);
            break;
        case le::LuxKey::H:
            Execute(Command::Water);
            break;
        case le::LuxKey::G:
            Execute(Command::Wind);
            break;
        case le::LuxKey::J:
            Execute(Command::Lod);
            break;
        case le::LuxKey::B:
            enhanced_ = !enhanced_;
            UpdateWindowTitle();
            break;
        case le::LuxKey::V:
            if (GetWindow().SetVSync(!vsync_)) {
                vsync_ = !vsync_;
                UpdateWindowTitle();
            }
            break;
        case le::LuxKey::C:
            cinematic_ = !cinematic_;
            cinematicStartTime_.reset();
            if (cinematic_) {
                cinematicStart_ = orbit_.GetState();
                orbiting_ = panning_ = false;
            } else {
                cinematicStart_.reset();
            }
            break;
        case le::LuxKey::Equals:
            state_.AdjustExposure(.1f);
            break;
        case le::LuxKey::Minus:
            state_.AdjustExposure(-.1f);
            break;
        default:
            return false;
        }
        return true;
    });
    if (event.GetEventType() == le::EventType::WindowLostFocus)
        orbiting_ = panning_ = false;
}

void CreekApplication::OnUpdate(double dt) {
    if (!options_.fixedTime && !options_.smoke && !options_.benchmark)
        state_.Update(dt);
}

void CreekApplication::SmokeStep() {
    const auto press = [&](le::LuxKey key) {
        le::KeyPressedEvent event(static_cast<int>(key));
        OnEvent(event);
    };
    switch (rendered_) {
    case 5:
        press(le::LuxKey::Space);
        orbit_.Drag(55, 20);
        break;
    case 9:
        press(le::LuxKey::Space);
        orbit_.Zoom(2);
        break;
    case 13:
        press(le::LuxKey::P);
        press(le::LuxKey::W);
        break;
    case 18:
        press(le::LuxKey::H);
        press(le::LuxKey::G);
        break;
    case 23:
        press(le::LuxKey::S);
        press(le::LuxKey::L);
        break;
    case 28:
        press(le::LuxKey::J);
        GetWindow().SetSize(960, 640);
        break;
    case 34:
        orbit_.Pan(25, -18);
        break;
    case 40:
        GetWindow().SetSize(options_.width, options_.height);
        break;
    case 48:
        press(le::LuxKey::Escape);
        break;
    case 54:
    case 60:
        press(le::LuxKey::B);
        break;
    case 66:
        press(le::LuxKey::C);
        break;
    default:
        break;
    }
    if (!options_.fixedTime && !state_.GetSettings().paused)
        state_.Update(1.0 / 60);
}

void CreekApplication::OnRender(float elapsedSeconds) {
    bool environmentReady = EnvironmentReady();
    if (options_.smoke && environmentReady && lastSmokeStep_ != rendered_) {
        lastSmokeStep_ = rendered_;
        SmokeStep();
        environmentReady = EnvironmentReady();
    }
    if (options_.benchmark && environmentReady)
        state_.SetTime(static_cast<double>(rendered_) / 60.0);
    const bool capture =
        environmentReady && !options_.capture.empty() && rendered_ + 1 >= options_.frames;
    if (capture && !GetGpuDevice().RequestFrameCapture())
        throw std::runtime_error("GPU 프레임 캡처를 요청하지 못했습니다.");
    GetGpuDevice().Clear(.015f, .025f, .045f, 1);
    auto width = GetWindow().GetWidth();
    auto height = GetWindow().GetHeight();
    GetWindow().GetFramebufferSize(width, height);
    if (options_.benchmark && environmentReady) {
        if (!benchmarkWidth_) {
            benchmarkWidth_ = width;
            benchmarkHeight_ = height;
        } else if (width != benchmarkWidth_ || height != benchmarkHeight_) {
            throw std::runtime_error("벤치마크 도중 프레임버퍼 크기가 변경됐습니다.");
        }
    }
    double renderTime = state_.Time();
    if (!options_.benchmark && !options_.fixedTime && !options_.smoke && !options_.unoptimized &&
        !state_.GetSettings().paused) {
        renderTime = std::max(0.0, renderTime - (1.0 - GetRenderInterpolationAlpha()) *
                                                    GetFixedUpdateStep());
    }
    UpdateCamera(renderTime,
                 options_.smoke ? static_cast<float>(rendered_) / 60.f : elapsedSeconds);
    renderer_.Draw(GetGpuDevice(), state_,
                   orbit_.Camera(static_cast<float>(width) / std::max(1u, height)), renderTime,
                   {.enhanced = enhanced_,
                    .cachedWater = !options_.unoptimized && !options_.fixedTime,
                    .specularAntialiasing = options_.specularAntialiasing,
                    .multiscaleBloom = options_.multiscaleBloom});
    if (renderer_.Statistics().meshCount < 160)
        throw std::runtime_error("Rainy Creek의 일부 장면 메시가 누락되었습니다.");
    const bool readyAfterDraw = EnvironmentReady();
    captureReady_ = capture && readyAfterDraw;
    if (environmentReady && readyAfterDraw)
        ++rendered_;
    if (readyAfterDraw) {
        environmentWait_ = {};
    } else {
        const auto now = std::chrono::steady_clock::now();
        if (!environmentWait_)
            environmentWait_ = now;
        else if (now - *environmentWait_ > std::chrono::seconds(45))
            throw std::runtime_error(
                "Rainy Creek HDR 환경맵 또는 수면 반사 준비 시간을 초과했습니다.");
    }
    if (!options_.trace.empty())
        benchmarkRenderEnd_ = std::chrono::steady_clock::now();
}

void CreekApplication::OnFramePresented() {
    benchmarkPresented_ = true;
    if (!options_.trace.empty())
        benchmarkPresentReturn_ = std::chrono::steady_clock::now();
}

void CreekApplication::RecordBenchmark(double milliseconds) {
    const auto stats = GetGpuDevice().GetFrameStats();
    if (!benchmarkFirstFrame_)
        benchmarkFirstFrame_ = stats.frameIndex;
    benchmarkFrameMs_.push_back(milliseconds);
    benchmarkDrawCalls_ += stats.drawCalls;
    benchmarkRayInstanceAllocations_ += stats.rayInstanceBufferAllocations;
    benchmarkRayInstanceReuses_ += stats.rayInstanceBufferReuses;
    benchmarkUploadWaitMs_ += stats.uploadWaitMs;
    benchmarkUploadBytes_ += static_cast<double>(stats.uploadBytes);
    if (!options_.trace.empty()) {
        BenchmarkTraceRow row{.stats = stats,
                              .simulationTime = state_.Time(),
                              .runFrameMs = milliseconds,
                              .afterRenderToPresentMs =
                                  std::chrono::duration<double, std::milli>(
                                      benchmarkPresentReturn_ - benchmarkRenderEnd_)
                                      .count(),
                              .skippedFrames = benchmarkTraceSkipped_,
                              .waterEnabled = state_.GetSettings().water};
        if (previousBenchmarkPresentReturn_) {
            row.presentReturnIntervalMs =
                std::chrono::duration<double, std::milli>(benchmarkPresentReturn_ -
                                                          *previousBenchmarkPresentReturn_)
                    .count();
        }
        previousBenchmarkPresentReturn_ = benchmarkPresentReturn_;
        benchmarkTraceSkipped_ = 0;
        benchmarkTrace_.push_back(row);
    }
    if (stats.gpuTimingFrame >= benchmarkFirstFrame_ && stats.gpuTimingFrame > benchmarkGpuFrame_) {
        benchmarkGpuFrame_ = stats.gpuTimingFrame;
        if (stats.gpuTimeMs >= 0) {
            benchmarkGpuMs_ += stats.gpuTimeMs;
            ++benchmarkGpuSamples_;
        }
        if (stats.gpuShadowTimeMs >= 0) {
            benchmarkShadowMs_ += stats.gpuShadowTimeMs;
            ++benchmarkShadowSamples_;
        }
    }
}

void CreekApplication::PrintBenchmark() {
    std::sort(benchmarkFrameMs_.begin(), benchmarkFrameMs_.end());
    const auto count = benchmarkFrameMs_.size();
    const auto percentile = [&](double percent) {
        return benchmarkFrameMs_[static_cast<size_t>(std::ceil(percent * count)) - 1];
    };
    const double mean = std::accumulate(benchmarkFrameMs_.begin(), benchmarkFrameMs_.end(), 0.0) /
                        static_cast<double>(count);
    const auto average = [](double sum, size_t samples) {
        return samples ? sum / static_cast<double>(samples) : -1.0;
    };
    const auto& device = GetGpuDevice();
    std::cout << std::fixed << std::setprecision(3)
              << "RAINY_CREEK_BENCHMARK optimized=" << !options_.unoptimized
              << " enhanced=" << options_.enhanced
              << " specular_aa=" << (options_.enhanced && options_.specularAntialiasing)
              << " multiscale_bloom=" << (options_.enhanced && options_.multiscaleBloom)
              << " resolution=" << benchmarkWidth_ << 'x' << benchmarkHeight_ << " frames=" << count
              << " warmup_frames=" << BenchmarkWarmup << " mean_ms=" << mean
              << " p50_ms=" << percentile(.50) << " p95_ms=" << percentile(.95)
              << " p99_ms=" << percentile(.99)
              << " gpu_mean_ms=" << average(benchmarkGpuMs_, benchmarkGpuSamples_)
              << " gpu_samples=" << benchmarkGpuSamples_
              << " gpu_shadow_mean_ms=" << average(benchmarkShadowMs_, benchmarkShadowSamples_)
              << " draw_calls_mean=" << average(benchmarkDrawCalls_, count)
              << " ray_instance_allocations=" << benchmarkRayInstanceAllocations_
              << " ray_instance_reuses=" << benchmarkRayInstanceReuses_
              << " upload_wait_mean_ms=" << average(benchmarkUploadWaitMs_, count)
              << " upload_bytes_mean=" << average(benchmarkUploadBytes_, count)
              << " vsync=" << options_.benchmarkVsync
              << " validation_errors=" << device.GetCounters().validationErrors << " device=\""
              << device.GetInfo().deviceName << "\"\n";
}

void CreekApplication::WriteBenchmarkTrace() const {
    if (options_.trace.empty())
        return;
    if (!options_.trace.parent_path().empty())
        std::filesystem::create_directories(options_.trace.parent_path());
    std::ofstream out(options_.trace, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("벤치마크 CSV를 열지 못했습니다.");

    out.imbue(std::locale::classic());
    out << "submitted_frame,simulation_time_s,run_frame_ms,after_render_to_present_return_ms,"
           "present_return_interval_ms,"
           "skipped_since_previous_row,gpu_timing_frame,gpu_ms,gpu_shadow_ms,cpu_wait_ms,"
           "upload_cpu_ms,upload_wait_ms,upload_bytes,draw_calls,as_builds,water_enabled,"
           "water_reflection_passes,ray_passes,taa_resolve_passes,taa_history_passes,"
           "fog_passes,ray_fog_passes,ray_instance_buffer_allocations,ray_instance_buffer_reuses\n"
        << std::fixed << std::setprecision(6);
    for (const auto& row : benchmarkTrace_) {
        const auto& stats = row.stats;
        out << stats.frameIndex << ',' << row.simulationTime << ',' << row.runFrameMs << ','
            << row.afterRenderToPresentMs << ',';
        if (row.presentReturnIntervalMs)
            out << *row.presentReturnIntervalMs;
        out << ',' << row.skippedFrames << ',' << stats.gpuTimingFrame << ',' << stats.gpuTimeMs
            << ',' << stats.gpuShadowTimeMs << ',' << stats.cpuWaitMs << ',' << stats.uploadCpuMs
            << ',' << stats.uploadWaitMs << ',' << stats.uploadBytes << ',' << stats.drawCalls
            << ',' << stats.accelerationStructureBuilds << ',' << row.waterEnabled << ','
            << stats.waterReflectionPasses << ',' << stats.rayTracedPasses << ','
            << stats.temporalResolvePasses << ',' << stats.temporalHistoryPasses << ','
            << stats.volumetricFogPasses << ',' << stats.rayVolumetricFogPasses << ','
            << stats.rayInstanceBufferAllocations << ',' << stats.rayInstanceBufferReuses << '\n';
    }
    out.close();
    if (!out)
        throw std::runtime_error("벤치마크 CSV를 저장하지 못했습니다.");
}

int CreekApplication::RunSample() {
    auto lastReady = std::chrono::steady_clock::now();
    unsigned lastSmokeVSyncFrame = 0;
    for (;;) {
        const auto before = options_.benchmark ? std::chrono::steady_clock::now() : lastReady;
        const unsigned beforeRendered = rendered_;
        benchmarkPresented_ = false;
        const auto result = RunFrame();
        if (result == FrameResult::Error)
            return 1;
        if (result == FrameResult::Stopped)
            return options_.capture.empty() && !options_.benchmark ? 0 : 1;
        if (result == FrameResult::Skipped) {
            if (!options_.trace.empty() && rendered_ >= BenchmarkWarmup)
                ++benchmarkTraceSkipped_;
            if (options_.frames &&
                std::chrono::steady_clock::now() - lastReady > std::chrono::seconds(30))
                throw std::runtime_error("GPU 프레임 준비 시간을 초과했습니다.");
            SDL_Delay(1);
            continue;
        }
        lastReady = std::chrono::steady_clock::now();
        if (options_.smoke && rendered_ != lastSmokeVSyncFrame &&
            (rendered_ == 68 || rendered_ == 70)) {
            lastSmokeVSyncFrame = rendered_;
            const bool previous = vsync_;
            le::KeyPressedEvent key(static_cast<int>(le::LuxKey::V));
            OnEvent(key);
            if (vsync_ == previous || GetWindow().IsVSync() != vsync_)
                throw std::runtime_error("실행 중 수직 동기화 전환을 검증하지 못했습니다.");
            std::cout << "Rainy Creek: 수직 동기화 전환 " << int(vsync_) << '\n';
        }
        if (options_.benchmark) {
            if (rendered_ == beforeRendered || rendered_ <= BenchmarkWarmup)
                continue;
            if (!benchmarkPresented_)
                throw std::runtime_error("벤치마크 프레임을 화면에 제출하지 못했습니다.");
            RecordBenchmark(std::chrono::duration<double, std::milli>(lastReady - before).count());
            if (benchmarkFrameMs_.size() < options_.frames)
                continue;
            if (monitor_ && !IsOnMonitor(GetWindow().GetNativeHandle(), monitor_))
                throw std::runtime_error("Rainy Creek 창이 지정한 모니터에서 벗어났습니다.");
            PrintBenchmark();
            WriteBenchmarkTrace();
            return GetGpuDevice().GetCounters().validationErrors == 0 ? 0 : 1;
        }
        if (options_.frames && rendered_ >= options_.frames && EnvironmentReady() &&
            (options_.capture.empty() || (captureReady_ && benchmarkPresented_))) {
            if (monitor_ && !IsOnMonitor(GetWindow().GetNativeHandle(), monitor_))
                throw std::runtime_error("Rainy Creek 창이 지정한 모니터에서 벗어났습니다.");
            if (!options_.capture.empty())
                WriteCapture(GetGpuDevice(), options_.capture);
            const auto counters = GetGpuDevice().GetCounters();
            if (options_.smoke || !options_.capture.empty()) {
                const auto stats = GetGpuDevice().GetFrameStats();
                std::cout << "Rainy Creek: " << counters.framesSubmitted
                          << " 프레임, GPU 검증 오류 " << counters.validationErrors << "개\n"
                          << "Rainy Creek: 수면 HDR 반사 " << stats.waterReflectionPasses
                          << ", 하드웨어 레이 패스 " << stats.rayTracedPasses << ", TAA "
                          << stats.temporalResolvePasses << '\n';
            }
            return counters.validationErrors == 0 ? 0 : 1;
        }
    }
}

void CreekApplication::OnShutdown() {
    renderer_.Shutdown();
    orbiting_ = panning_ = false;
}

int RunRainyCreek(int argc, char** argv) {
    auto options = ParseOptions(argc, argv);
    if (options.help) {
        PrintHelp();
        return 0;
    }
    auto catalog = LoadCatalog(options.assets);
    if (options.validate) {
        ValidateCatalog(catalog);
        std::cout << "Rainy Creek 모델·텍스처·환경맵 검사를 통과했습니다.\n";
        return 0;
    }
    CreekApplication app(std::move(options), std::move(catalog));
    return app.Initialize() ? app.RunSample() : 1;
}

} // namespace RainyCreek
