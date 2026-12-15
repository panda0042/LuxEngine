#include "Common/SampleApplication.hpp"
#include "Landscape.hpp"
#include <LuxEngine/EntryPoint.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <locale>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace {
using namespace Haeundae;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;
constexpr std::array Names{"east",   "aerial",    "west",     "surf", "sand",
                           "marina", "promenade", "offshore", "shore"};
constexpr std::array Titles{"미포와 엘시티", "백사장 전경", "동백섬",   "물결",       "모래 입자",
                            "마린시티",      "파라솔",      "바다에서", "물가의 모래"};
constexpr std::array Keys{LuxKey::Num1, LuxKey::Num2, LuxKey::Num3, LuxKey::Num4, LuxKey::Num5,
                          LuxKey::Num6, LuxKey::Num7, LuxKey::Num8, LuxKey::Num9};

fs::path Path(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

struct Options {
    uint32 width = 1920, height = 1080;
    unsigned frames = 0;
    double time = 2.07;
    bool help = false, sunset = false, benchmark = false, uncapped = false, sound = false;
    bool tour = false, fullGrid = false, smoke = false, overcast = false;
    std::string aa = "auto";
    Shot shot = Shot::East;
    fs::path capture, sequence, album;

    bool Automated() const {
        return frames || benchmark || !capture.empty() || !sequence.empty() || !album.empty();
    }
};

unsigned Number(std::string_view s, unsigned low, unsigned high) {
    unsigned number = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), number);
    if (ec != std::errc{} || end != s.data() + s.size() || number < low || number > high)
        throw std::invalid_argument("숫자 설정이 허용 범위를 벗어났습니다.");
    return number;
}

Options Parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const auto next = [&]() -> std::string_view {
            if (++i >= argc || !argv[i][0])
                throw std::invalid_argument("설정값이 없습니다.");
            return argv[i];
        };
        const std::string_view a = argv[i];
        if (a == "--help")
            o.help = true;
        else if (a == "--size") {
            const auto s = next();
            const auto x = s.find('x');
            if (x == s.npos)
                throw std::invalid_argument("해상도는 1920x1080 형식입니다.");
            o.width = Number(s.substr(0, x), 320, 7680);
            o.height = Number(s.substr(x + 1), 180, 4320);
        } else if (a == "--view") {
            const auto name = next();
            const auto it = std::find(Names.begin(), Names.end(), name);
            if (it == Names.end())
                throw std::invalid_argument("시점 이름이 올바르지 않습니다.");
            o.shot = Shot(it - Names.begin());
        } else if (a == "--aa") {
            o.aa = next();
            if (o.aa != "auto" && o.aa != "quality" && o.aa != "dlaa" && o.aa != "taa")
                throw std::invalid_argument("안티앨리어싱 설정을 확인하세요.");
        } else if (a == "--time") {
            const auto s = next();
            std::istringstream input{std::string(s)};
            input.imbue(std::locale::classic());
            input >> std::noskipws >> o.time;
            if (s.front() == '+' || s.find_first_not_of("0123456789.eE+-") != s.npos ||
                input.fail() || !input.eof() || !(o.time >= 0 && o.time <= 3600))
                throw std::invalid_argument("시작 시간을 확인하세요.");
        } else if (a == "--smoke-test") {
            o.frames = 10;
            o.smoke = true;
            o.width = 960;
            o.height = 540;
        } else if (a == "--frames")
            o.frames = Number(next(), 1, 100000);
        else if (a == "--sequence")
            o.sequence = Path(next());
        else if (a == "--album")
            o.album = Path(next());
        else if (a == "--capture")
            o.capture = Path(next());
        else if (a == "--sunset")
            o.sunset = true;
        else if (a == "--overcast")
            o.overcast = true;
        else if (a == "--tour")
            o.tour = true;
        else if (a == "--benchmark")
            o.benchmark = true;
        else if (a == "--uncapped")
            o.uncapped = true;
        else if (a == "--sound")
            o.sound = true;
        else if (a == "--full-grid")
            o.fullGrid = true;
        else
            throw std::invalid_argument("지원하지 않는 옵션입니다. --help에서 확인하세요.");
    }
    if (int(!o.sequence.empty()) + int(!o.album.empty()) + int(!o.capture.empty()) +
                int(o.benchmark) >
            1 ||
        (!o.album.empty() && (o.tour || o.frames)) || (!o.capture.empty() && o.frames))
        throw std::invalid_argument("출력 모드를 하나만 지정해 주세요.");
    if (o.sunset && o.overcast)
        throw std::invalid_argument("하늘 설정은 하나만 선택하세요.");
    if (o.benchmark && !o.frames)
        o.frames = 240;
    if (!o.sequence.empty() && !o.frames)
        o.frames = 720;
    return o;
}

void Save(GpuDevice& gpu, const fs::path& path) {
    if (fs::exists(path))
        throw std::runtime_error("기존 파일은 덮어쓰지 않습니다.");
    const auto temp =
        path.parent_path() /
        ("haeundae-" + std::to_string(Clock::now().time_since_epoch().count()) + ".tmp");
    if (fs::exists(temp))
        throw std::runtime_error("캡처 임시 경로가 이미 사용 중입니다.");
    try {
        LuxSamples::WritePpmCapture(gpu, temp);
        std::error_code ec;
        fs::create_hard_link(temp, path, ec);
        if (ec && !fs::copy_file(temp, path))
            throw std::runtime_error("캡처 저장 실패");
        fs::remove(temp);
    } catch (...) {
        std::error_code ec;
        fs::remove(temp, ec);
        throw;
    }
}

struct Metrics {
    std::vector<double> frame, gpu, scene, shadow, post, temporal, cpu, wait;
    uint64 lastTiming = 0;
    Clock::time_point last;

    void Add(const GpuFrameStats& stats, double cpuMs) {
        const auto now = Clock::now();
        if (last != Clock::time_point{})
            frame.push_back(std::chrono::duration<double, std::milli>(now - last).count());
        last = now;
        cpu.push_back(cpuMs);
        wait.push_back(stats.cpuWaitMs);
        if (stats.gpuTimingFrame > lastTiming && stats.gpuTimeMs > 0) {
            lastTiming = stats.gpuTimingFrame;
            gpu.push_back(stats.gpuTimeMs);
            scene.push_back(stats.gpuSceneColorTimeMs);
            shadow.push_back(stats.gpuShadowTimeMs);
            post.push_back(stats.gpuPostTimeMs);
            temporal.push_back(stats.gpuTemporalTimeMs);
        }
    }

    void Print() const {
        if (frame.empty())
            return;
        const auto mean = [](const auto& a) {
            return a.empty() ? -1. : std::accumulate(a.begin(), a.end(), 0.) / double(a.size());
        };
        auto ordered = frame;
        std::sort(ordered.rbegin(), ordered.rend());
        const auto slow = std::max<size_t>(1, (frame.size() + 99) / 100);
        std::cout << "intervals=" << frame.size() << " fps=" << 1000. / mean(frame) << " slow1_fps="
                  << (1000. * double(slow)) /
                         std::accumulate(ordered.begin(), ordered.begin() + slow, 0.)
                  << " max_ms=" << ordered.front() << " p95_ms=" << ordered[frame.size() / 20]
                  << " cpu_render_ms=" << mean(cpu) << " cpu_wait_ms=" << mean(wait)
                  << " timed=" << gpu.size() << " gpu_ms=" << mean(gpu)
                  << " scene_ms=" << mean(scene) << " shadow_ms=" << mean(shadow)
                  << " temporal_ms=" << mean(temporal) << " post_ms=" << mean(post) << '\n';
    }
};

class Demo final : public Application {
public:
    explicit Demo(Options options)
        : Application(
              {"LuxEngine · 부산 해운대", options.width, options.height, !options.Automated()}),
          options_(std::move(options)), shot_(options_.shot), touring_(options_.tour) {}

    bool Complete() const {
        return !options_.Automated() || complete_;
    }

private:
    void Sky() {
        SetSky(settings_, assets_, options_.sunset, options_.overcast);
    }

    void OnInit() override {
        if (options_.Automated())
            SDL_HideWindow(GetWindow().GetNativeHandle());
        auto& gpu = GetGpuDevice();
        if ((options_.uncapped || options_.Automated()) && !GetWindow().SetVSync(false))
            throw std::runtime_error("수직 동기화 설정에 실패했습니다.");
        if (!SDL_GetBasePath())
            throw std::runtime_error("실행 경로를 확인할 수 없습니다.");
        assets_ = Path(SDL_GetBasePath()) / "assets";
        renderer_.Init(&gpu);
        const auto& info = gpu.GetInfo();
        if ((options_.aa == "quality" || options_.aa == "dlaa") && !info.dlss)
            throw std::runtime_error("이 장치에서는 요청한 DLSS 모드를 실행할 수 없습니다.");
        ConfigureBeach(settings_, info.rayTracing, info.dlss && options_.aa != "taa",
                       options_.aa != "dlaa");
        Sky();
        world_ = std::make_unique<Landscape>(gpu);
        world_->Initialize(gpu, assets_, options_.time);
        std::cout << std::fixed << std::setprecision(3) << "objects=" << world_->Objects()
                  << " sand_mips=" << world_->GrainMips()
                  << " bed_error_m=" << world_->Sea().ColliderError()
                  << " ray_device=" << info.rayTracing << " dlss_device=" << info.dlss << std::endl;
        Set(CameraAt(shot_));
        LuxSamples::BindMovement();
        for (size_t i = 0; i < Keys.size(); ++i)
            Input::BindAction(Names[i], Keys[i]);
        Input::BindAction("leave", LuxKey::Escape);
        Input::BindAction("tour", LuxKey::F);
        Input::BindAction("day", LuxKey::G);
        Input::BindAction("reset", LuxKey::R);
        Input::BindAction("pause", LuxKey::Space);
        Input::BindAction("sound", LuxKey::M);
        if (options_.sound && !StartSound())
            throw std::runtime_error("파도 소리를 재생하지 못했습니다.");
        Input::BindAction("aa", LuxKey::T);
        titleStart_ = Clock::now();
    }

    void Set(View v) {
        view_ = v;
        const auto dir = (v.target - v.eye).Normalized();
        yaw_ = std::atan2(dir.x, -dir.z);
        pitch_ = std::asin(std::clamp(dir.y, -1., 1.));
    }

    bool StartSound() {
        return AudioEngine::Init() &&
               AudioEngine::PlayMusic(Utf8(assets_ / "HaeundaeSurf.wav"), true, .28f);
    }

    void StopLook() {
        if (looking_)
            GetWindow().SetRelativeMouseMode(false);
        looking_ = false;
    }

    void OnEvent(Event& event) override {
        Application::OnEvent(event);
        if (options_.Automated())
            return;
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<WindowLostFocusEvent>([&](const WindowLostFocusEvent&) {
            StopLook();
            return false;
        });
        dispatcher.Dispatch<MouseButtonPressedEvent>([&](const MouseButtonPressedEvent& b) {
            if (b.GetMouseButton() != static_cast<int32>(LuxMouseButton::Right) || touring_)
                return false;
            Input::ConsumeMouseDelta();
            looking_ = GetWindow().SetRelativeMouseMode(true);
            return looking_;
        });
        dispatcher.Dispatch<MouseButtonReleasedEvent>([&](const MouseButtonReleasedEvent& b) {
            if (b.GetMouseButton() != static_cast<int32>(LuxMouseButton::Right))
                return false;
            StopLook();
            return true;
        });
    }

    void OnUpdate(double dt) override {
        if (options_.Automated() || !GetWindow().HasFocus())
            return;
        if (Input::WasActionPressed("leave"))
            Close();
        if (Input::WasActionPressed("day")) {
            if (options_.sunset) {
                options_.sunset = false;
                options_.overcast = true;
            } else if (options_.overcast) {
                options_.overcast = false;
            } else {
                options_.sunset = true;
            }
            Sky();
        }
        if (Input::WasActionPressed("sound")) {
            if (AudioEngine::IsMusicPlaying())
                AudioEngine::StopMusic();
            else if (!StartSound())
                Log::Warn("파도 소리를 재생하지 못했습니다.");
        }
        if (Input::WasActionPressed("pause"))
            paused_ = !paused_;
        if (Input::WasActionPressed("aa") && GetGpuDevice().GetInfo().dlss) {
            if (!settings_.dlss)
                settings_.dlss = settings_.dlssQuality = true;
            else if (settings_.dlssQuality)
                settings_.dlssQuality = false;
            else
                settings_.dlss = false;
        }
        if (Input::WasActionPressed("tour")) {
            StopLook();
            touring_ = !touring_;
            tourTime_ = 0;
        }
        for (size_t i = 0; i < Keys.size(); ++i)
            if (Input::WasActionPressed(Names[i]) || (i == 0 && Input::WasActionPressed("reset"))) {
                touring_ = false;
                shot_ = Shot(i);
                Set(CameraAt(shot_));
            }
        if (!paused_)
            accumulated_ += dt;
        if (touring_) {
            if (!paused_)
                tourTime_ += dt;
            Set(Tour(tourTime_));
            if (tourTime_ >= 24.)
                touring_ = false;
            return;
        }
        const auto key = [](LuxKey k) { return int(Input::IsKeyPressed(k)); };
        const auto [dx, dy] = Input::ConsumeMouseDelta();
        const auto scale = key(LuxKey::C) ? .32 : 1.;
        yaw_ += ((key(LuxKey::L) - key(LuxKey::J)) * dt + (looking_ ? dx * .0025 : 0.)) * scale;
        pitch_ = std::clamp(
            pitch_ +
                ((key(LuxKey::I) - key(LuxKey::K)) * dt - (looking_ ? dy * .0025 : 0.)) * scale,
            -1.56, 1.56);
        const double speed = key(LuxKey::LeftCtrl) ? .065 : key(LuxKey::LeftShift) ? 87. : 9.;
        const auto move = LuxSamples::Movement();
        const Vec3 f{std::sin(yaw_), 0, -std::cos(yaw_)}, r{std::cos(yaw_), 0, std::sin(yaw_)};
        auto& p = view_.eye;
        p += (f * move.y + r * move.x + Vec3{0, double(key(LuxKey::E) - key(LuxKey::Q)), 0}) *
             (speed * dt);
        p.z = std::clamp(p.z, -738., 738.);
        p.x = std::clamp(p.x, Beach.ShoreX(p.z) - Width(p.z) - 5., 927.);
        p.y = std::clamp(p.y, std::max(.35, Bed(p.x, p.z) + .021), 740.);
        view_.target = p + f * std::cos(pitch_) + Vec3{0, std::sin(pitch_), 0};
    }

    void OnRender(float) override {
        const auto start = Clock::now();
        const bool scripted = options_.Automated();
        const bool moving = scripted && options_.frames != 0;
        const auto dt =
            scripted ? (moving && index_ > 0 ? 1. / 30. : 0.) : std::min(.25, accumulated_);
        accumulated_ = 0;
        world_->Prepare(dt);
        const double seconds = index_ / 30.;
        const auto view =
            scripted ? (touring_ ? Tour(seconds)
                                 : CameraAt(shot_, options_.sequence.empty() ? 0 : seconds))
                     : view_;
        PerspectiveCamera camera;
        const auto fov = !scripted && Input::IsKeyPressed(LuxKey::C) ? 22. : view.fov;
        const auto ground = Bed(view.eye.x, view.eye.z);
        const double nearPlane = std::clamp((view.eye.y - std::max(0., ground)) * .18, .002, .55);
        camera.SetPerspective(
            ToRadians(fov), double(GetWindow().GetWidth()) / std::max(1u, GetWindow().GetHeight()),
            nearPlane, 11000.);
        camera.SetPosition(view.eye);
        camera.SetTarget(view.target);
        settings_.weatherTime = world_->Sea().Time();
        const auto t = float(std::fmod(world_->Sea().Time(), 64. * Beach.periodSeconds));
        const CoastalWaterFrame coast{t, SurfHeight, 1, Beach};
        renderer_.ResetStats();
        renderer_.BeginScene(camera, settings_, options_.sunset ? 1.02f : 1.04f, {}, coast);
        world_->Draw(renderer_, view.eye, options_.fullGrid);
        renderer_.EndScene();
        if (!renderer_.GetLastAssetError().empty())
            throw std::runtime_error(renderer_.GetLastAssetError());
        ready_ = renderer_.IsEnvironmentReady() && renderer_.IsWaterReflectionReady() &&
                 !renderer_.HasPendingMaterialTextures();
        capture_ =
            ready_ && settled_ >= Warmup() &&
            (!options_.capture.empty() || !options_.sequence.empty() || !options_.album.empty());
        if (capture_ && !GetGpuDevice().RequestFrameCapture())
            throw std::runtime_error("화면 캡처 요청에 실패했습니다.");
        cpu_ = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    unsigned Warmup() const {
        return options_.smoke ? 2 : options_.benchmark ? 48 : 26;
    }

    void Report(const GpuFrameStats& s) {
        std::cout << "view=" << Names[int(shot_)] << " output=" << options_.width << 'x'
                  << options_.height << " frames=" << index_ + 1
                  << " ocean_triangles=" << world_->OceanTriangles()
                  << " spray=" << world_->SprayCount()
                  << " submitted=" << renderer_.GetStats().meshCount
                  << " dropped=" << renderer_.GetStats().droppedDraws << " draws=" << s.drawCalls
                  << " instanced=" << s.instancedObjects << " indirect=" << s.indirectDrawCalls
                  << " visible=" << s.completedVisibleInstances
                  << " candidates=" << s.completedCullingCandidates
                  << " compute=" << s.computeDispatches << " RT=" << s.rayTracedPasses
                  << " AS=" << s.accelerationStructureBuilds
                  << " ray_misses=" << s.rayTriangleBudgetMisses
                  << " GI=" << s.rayDiffuseResolvePasses << " denoiser=" << s.rayDenoiserPasses
                  << " dlss=" << s.dlssPasses << " internal=" << s.dlssRenderWidth << 'x'
                  << s.dlssRenderHeight << " temporal=" << s.temporalResolvePasses
                  << " history=" << s.temporalHistoryPasses
                  << " water_history=" << s.waterTemporalHistoryPasses
                  << " water_motion=" << s.waterMotionDraws << " shadows=" << s.virtualShadowPages
                  << " fog=" << s.volumetricFogPasses << " gpu_ms=" << s.gpuTimeMs
                  << " validation=" << GetGpuDevice().GetCounters().validationErrors << std::endl;
    }

    void OnFramePresented() override {
        const auto stats = GetGpuDevice().GetFrameStats();
        if (!ready_) {
            if (!loading_)
                loading_ = Clock::now();
            if (Clock::now() - *loading_ > std::chrono::seconds(150))
                throw std::runtime_error("해변의 환경 지도를 불러오지 못했습니다.");
            return;
        }
        loading_.reset();
        if (!options_.Automated()) {
            ++titleFrames_;
            const auto now = Clock::now();
            const auto seconds = std::chrono::duration<double>(now - titleStart_).count();
            if (seconds > .75) {
                std::ostringstream title;
                title << "LuxEngine · 부산 해운대  |  "
                      << (touring_ ? "해안 비행" : Titles[int(shot_)])
                      << (options_.sunset     ? " · 노을"
                          : options_.overcast ? " · 구름"
                                              : " · 한낮")
                      << "  |  " << int(titleFrames_ / seconds + .5) << " FPS  "
                      << (stats.dlssPasses ? settings_.dlssQuality ? "DLSS Quality" : "DLAA"
                                           : "TAA")
                      << (stats.rayTracedPasses ? " + RT" : "")
                      << "  |  1~9 시점 · F 비행 · G 빛 · M 파도 소리 · T AA · 우클릭 · WASD · Q/E "
                         "· Esc";
                SDL_SetWindowTitle(GetWindow().GetNativeHandle(), title.str().c_str());
                titleStart_ = now;
                titleFrames_ = 0;
            }
            return;
        }
        if (GetGpuDevice().GetCounters().validationErrors || renderer_.GetStats().droppedDraws ||
            stats.rayTriangleBudgetMisses)
            throw std::runtime_error("GPU 검증 오류 또는 렌더링 누락이 있습니다.");
        if (settled_++ < Warmup())
            return;
        if (settings_.dlss != bool(stats.dlssPasses) || !stats.temporalResolvePasses ||
            (settings_.rayTracing.Enabled() && !stats.rayTracedPasses) || !stats.computeDispatches)
            throw std::runtime_error("필수 렌더 패스를 실행하지 못했습니다.");
        if (options_.benchmark)
            metrics_.Add(stats, cpu_);
        if (capture_) {
            fs::path target = options_.capture;
            if (!options_.album.empty())
                target = options_.album / (std::string(Names[int(shot_)]) + ".ppm");
            if (!options_.sequence.empty()) {
                std::ostringstream name;
                name << std::setw(5) << std::setfill('0') << index_ << ".ppm";
                target = options_.sequence / name.str();
            }
            Save(GetGpuDevice(), target);
        }
        if (!options_.album.empty()) {
            Report(stats);
            if (int(shot_) + 1 < int(Shot::Count)) {
                shot_ = Shot(int(shot_) + 1);
                settled_ = 0;
                return;
            }
        } else {
            if (index_ + 1 < std::max(1u, options_.frames)) {
                ++index_;
                return;
            }
            Report(stats);
            metrics_.Print();
        }
        complete_ = true;
        Close();
    }

    void OnShutdown() override {
        StopLook();
        world_.reset();
        renderer_.Shutdown();
    }

    Options options_;
    Shot shot_;
    bool touring_, looking_ = false, paused_ = false;
    bool ready_ = false, capture_ = false, complete_ = false;
    double yaw_ = 0, pitch_ = 0, tourTime_ = 0, accumulated_ = 0, cpu_ = 0;
    unsigned index_ = 0, settled_ = 0, titleFrames_ = 0;
    Clock::time_point titleStart_;
    std::optional<Clock::time_point> loading_;
    View view_;
    fs::path assets_;
    Metrics metrics_;
    Renderer3D::Context renderer_;
    Render3DSettings settings_;
    std::unique_ptr<Landscape> world_;
};

int Run(int argc, char** argv) {
    const auto o = Parse(argc, argv);
    if (o.help) {
        std::cout
            << "부산 해운대 · 1 미포  2 전경  3 동백섬  4 파도  5 모래  6 마린시티  7 파라솔  8 "
               "바다  9 물가\n"
               "WASD 이동 · Q/E 고도 · 우클릭 시점 · Shift 가속 · Ctrl 정밀 · C 확대 · Space 정지\n"
               "M 파도 소리 · F 비행 · G 한낮/노을/구름 · T DLSS/DLAA/TAA · R 초기 위치 · Esc "
               "종료\n"
               "--view east|aerial|west|surf|sand|marina|promenade|offshore|shore --time 2.07 "
               "[--sunset|--overcast] --tour\n"
               "--aa auto|quality|dlaa|taa --size 1920x1080 --smoke-test --uncapped --full-grid "
               "--sound\n"
               "--benchmark --frames N --capture file.ppm --album dir --sequence dir\n";
        return 0;
    }
    if (!o.capture.empty() &&
        (fs::exists(o.capture) || fs::is_symlink(o.capture) ||
         (!o.capture.parent_path().empty() && !fs::is_directory(o.capture.parent_path()))))
        throw std::runtime_error("캡처 경로가 이미 사용 중이거나 상위 경로가 없습니다.");
    for (const auto& dir : {o.album, o.sequence})
        if (!dir.empty()) {
            fs::create_directories(dir);
            if (!fs::is_empty(dir))
                throw std::runtime_error("프레임은 비어 있는 폴더에만 저장할 수 있습니다.");
        }
    if (o.Automated())
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    Demo demo(o);
    if (!demo.Initialize())
        return 1;
    return demo.Run() == 0 && demo.Complete() ? 0 : 1;
}
} // namespace

LUX_ENGINE_MAIN(Run)
