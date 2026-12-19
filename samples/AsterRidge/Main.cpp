#include "AssetWait.hpp"
#include "Common/SampleApplication.hpp"
#include "Landscape.hpp"
#include <LuxEngine/EntryPoint.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
using namespace LuxEngine;
namespace fs = std::filesystem;
using AsterRidge::Observatory;

constexpr unsigned FlightFrames = 360;
constexpr unsigned WarmupFrames = 18;
constexpr unsigned MeasuredFrames = 24;
constexpr double FlightDuration = FlightFrames / 30.0;

struct View {
    Vec3 position, target;
};

constexpr View TarnView{{-246, 139, 351}, {53, 219, -640}};
constexpr View ChaletView{{-140, 56.1, 236}, {-132, 55.7, 175}};
constexpr View IceDetailView{{-147, 48, 195}, {-151, 55, 117}};

constexpr std::array Flight{
    View{{-150, 293, 367}, {109, 380, -790}}, View{{-3, 236, 184}, {126, 265, -505}},
    View{{47, 184, 5}, {115, 164, -137}},     View{{129, 184, -35}, {115, 161, -139}},
    View{{188, 193, -52}, {99, 161, -153}},   View{{241, 214, 22}, {95, 182, -216}},
    View{{295, 252, 109}, {53, 216, -390}}};

constexpr std::array TarnFlight{
    TarnView,
    View{{-225, 109, 279}, {-134, 76, 82}},
    View{{-225, 85, 221}, {-148, 57, 89}},
    View{{-214, 65, 191}, {-154, 57, 105}},
    View{{-191, 54, 183}, {-157, 55, 110}},
    View{{-165, 49, 189}, {-154, 55, 113}},
    IceDetailView,
};

constexpr std::array WinterFlight{
    View{{-180, 132, 343}, {-88, 140, -130}},
    View{{-176, 96, 278}, {-125, 66, 155}},
    View{{-166, 79, 244}, {-126, 58, 171}},
    View{{-157, 70, 237}, {-125, 56, 181}},
    View{{-148, 61, 232}, {-128, 55, 182}},
    View{{-143, 57.6, 232}, {-130, 55, 177}},
    ChaletView,
};

Vec3 Spline(Vec3 a, Vec3 b, Vec3 c, Vec3 d, double t) {
    const auto t2 = t * t;
    return (b * 2 + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t2 +
            (b * 3 - a - c * 3 + d) * (t2 * t)) *
           .5;
}

View FlightView(double progress, bool tarn, bool winter = false) {
    const auto& path = winter ? WinterFlight : tarn ? TarnFlight : Flight;
    const auto location = std::clamp(progress, 0.0, 1.0) * (path.size() - 1);
    const auto i = std::min(static_cast<size_t>(location), path.size() - 2);
    const auto& a = path[i ? i - 1 : i];
    const auto& b = path[i];
    const auto& c = path[i + 1];
    const auto& d = path[std::min(i + 2, path.size() - 1)];
    const auto t = location - static_cast<double>(i);
    return {Spline(a.position, b.position, c.position, d.position, t),
            Spline(a.target, b.target, c.target, d.target, t)};
}

fs::path ReadPath(std::string_view value) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size()));
}

enum class Antialiasing { Auto, Taa, Dlaa, Quality, Performance, Ultra };

uint32 Dimension(std::string_view value) {
    uint32 size = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), size);
    if (error != std::errc{} || end != value.data() + value.size() || size < 64 || size > 8192)
        throw std::runtime_error("창의 각 크기는 64~8192 사이의 정수여야 합니다.");
    return size;
}

enum class Profile { Original, Fast, Maximum };

struct Options {
    LuxSamples::Options basic;
    fs::path sequence;
    bool flythrough = false;
    bool benchmark = false;
    bool uncapped = false;
    bool gpuCulling = false;
    Profile profile = Profile::Original;
    bool wideShot = false;
    bool iceDetail = false;
    bool winter = false;
    bool sunrise = false;
    uint32 width = 0, height = 0;
    Antialiasing aa = Antialiasing::Auto;
    bool indirect = false;
    bool balanced = false;
    bool baselinePost = false;
    bool reflections = false;
};

Options Parse(int argc, char** argv) {
    Options result;
    bool explicitGi = false;
    std::vector<char*> common{argv[0]};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--benchmark")
            result.benchmark = true;
        else if (arg == "--max-fps" || arg == "--fast") {
            result.profile = arg == "--fast" ? Profile::Fast : Profile::Maximum;
            result.uncapped = true;
        } else if (arg == "--uncapped")
            result.uncapped = true;
        else if (arg == "--gpu-culling")
            result.gpuCulling = true;
        else if (arg == "--flythrough")
            result.flythrough = true;
        else if (arg == "--winter") {
            result.winter = true;
            result.sunrise = true;
        } else if (arg == "--ice-detail") {
            result.iceDetail = true;
            result.sunrise = true;
        } else if (arg == "--wide")
            result.wideShot = true;
        else if (arg == "--sunrise")
            result.sunrise = true;
        else if (arg == "--reflections")
            result.reflections = true;
        else if (arg == "--baseline-post")
            result.baselinePost = true;
        else if (arg == "--taa")
            result.aa = Antialiasing::Taa;
        else if (arg == "--size" && i + 1 < argc) {
            const std::string_view size(argv[++i]);
            const auto split = size.find_first_of("xX");
            if (split == size.npos)
                throw std::runtime_error("창 크기를 1920x1080 형식으로 지정해 주세요.");
            result.width = Dimension(size.substr(0, split));
            result.height = Dimension(size.substr(split + 1));
        } else if (arg == "--aa" && i + 1 < argc) {
            const std::string_view mode(argv[++i]);
            if (mode == "dlaa")
                result.aa = Antialiasing::Dlaa;
            else if (mode == "quality")
                result.aa = Antialiasing::Quality;
            else if (mode == "performance")
                result.aa = Antialiasing::Performance;
            else if (mode == "ultra")
                result.aa = Antialiasing::Ultra;
            else if (mode == "taa")
                result.aa = Antialiasing::Taa;
            else
                throw std::runtime_error(
                    "--aa 옵션은 dlaa, quality, performance, ultra, taa를 지원합니다.");
        } else if (arg == "--gi" && i + 1 < argc) {
            const std::string_view mode(argv[++i]);
            if (mode != "on" && mode != "off" && mode != "balanced")
                throw std::runtime_error("--gi 옵션은 on, balanced 또는 off를 지원합니다.");
            explicitGi = true;
            result.balanced = mode == "balanced";
            result.indirect = mode != "off";
        } else if (arg == "--sequence" && i + 1 < argc) {
            result.sequence = ReadPath(argv[++i]);
            if (result.sequence.empty())
                throw std::runtime_error("비행 영상의 프레임을 저장할 폴더를 지정해 주세요.");
            result.flythrough = true;
        } else
            common.push_back(argv[i]);
    }
    result.basic = LuxSamples::ParseOptions(static_cast<int>(common.size()), common.data());
    if (result.benchmark && (result.basic.frames || !result.basic.capture.empty() ||
                             !result.sequence.empty() || result.flythrough))
        throw std::runtime_error(
            "벤치마크와 자동 비행·캡처·프레임 지정은 함께 사용할 수 없습니다.");
    if (!result.sequence.empty() && (result.basic.frames || !result.basic.capture.empty()))
        throw std::runtime_error("연속 캡처에는 다른 프레임 출력 옵션을 함께 쓸 수 없습니다.");
    if (result.profile != Profile::Original && !result.sunrise)
        throw std::runtime_error("성능 설정은 빙하호와 산장 장면에서 사용할 수 있습니다.");
    if (result.winter && !explicitGi)
        result.balanced = result.indirect = true;
    if (!result.width) {
        if (result.basic.frames) {
            result.width = 640;
            result.height = 360;
        } else if (result.iceDetail || result.winter) {
            result.width = 1920;
            result.height = 1080;
        } else {
            result.width = result.sunrise ? 2560 : 1280;
            result.height = result.sunrise ? 1440 : 720;
        }
    }
    if (!result.sunrise && (result.indirect || result.reflections ||
                            result.aa == Antialiasing::Dlaa || result.aa >= Antialiasing::Quality))
        throw std::runtime_error(
            "레이 간접광·반사와 DLSS는 --sunrise 또는 --ice-detail에서 지원합니다.");
    return result;
}

struct FlightControl {
    Vec3 position;
    double yaw = 0, pitch = 0;

    Vec3 Forward() const {
        return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
    }

    void SetView(View view) {
        position = view.position;
        const auto direction = (view.target - view.position).Normalized();
        yaw = std::atan2(direction.x, -direction.z);
        pitch = std::asin(std::clamp(direction.y, -1.0, 1.0));
    }
};

class ObservatoryFlight final : public Application {
public:
    explicit ObservatoryFlight(Options options)
        : Application({options.winter    ? "LuxEngine · 첫눈 내린 호숫가 산장"
                       : options.sunrise ? "LuxEngine · 아스테르 빙하호의 새벽"
                                         : "LuxEngine · 아스테르 능선 관측소",
                       options.width, options.height}),
          options_(std::move(options)), touring_(options_.flythrough) {}

    bool Complete() const {
        return (!options_.benchmark || frameTimes_.size() == FlightFrames) &&
               (options_.sequence.empty() || captured_ == FlightFrames) &&
               (options_.basic.capture.empty() || stillSaved_);
    }

private:
    View StartView() const {
        if (options_.winter)
            return WinterFlight.back();
        if (options_.iceDetail)
            return IceDetailView;
        return options_.sunrise ? TarnView : Flight.front();
    }

    void OnInit() override {
        const auto* base = SDL_GetBasePath();
        if (!base)
            throw std::runtime_error("샘플 에셋 경로를 찾을 수 없습니다.");
        auto& gpu = GetGpuDevice();
        if (options_.uncapped && !GetWindow().SetVSync(false))
            throw std::runtime_error("수직 동기화를 해제하지 못했습니다.");
        renderer_.Init(&gpu);
        const auto assets = ReadPath(base) / "assets";
        world_.Initialize(gpu, assets, options_.sunrise, options_.winter);
        free_.SetView(StartView());
        LuxSamples::BindMovement();
        Input::BindAction("climb", LuxKey::E);
        Input::BindAction("descend", LuxKey::Q);
        Input::BindAction("look-left", LuxKey::J);
        Input::BindAction("look-right", LuxKey::L);
        Input::BindAction("look-up", LuxKey::I);
        Input::BindAction("look-down", LuxKey::K);
        Input::BindAction("tour", LuxKey::F);
        Input::BindAction("exit", LuxKey::Escape);
        Input::BindAction("reset-flight", LuxKey::R);
        Input::BindAction("toggle-post", LuxKey::P);
        Input::BindAction("chalet", LuxKey::Num1);
        Input::BindAction("glacier", LuxKey::Num2);
        Input::BindAction("summit", LuxKey::Num3);
        Input::BindAction("porch", LuxKey::Num4);
        Input::BindAction("maximum", LuxKey::F1);
        Input::BindAction("fast", LuxKey::F2);
        Input::BindAction("original", LuxKey::F3);
        Input::BindAction("toggle-culling", LuxKey::F4);
        Input::BindAction("toggle-gi", LuxKey::G);
        Input::BindAction("toggle-aa", LuxKey::T);
        Input::BindAction("toggle-ray-shadows", LuxKey::H);

        settings_.sun = {{.70, -.30, .43}, {1, .80, .56}, 3.7f};
        settings_.environmentColor = {.20, .27, .38};
        const auto sky = (assets / "LakesideOcean" / "wasteland_clouds_puresky_4k.hdr").u8string();
        settings_.environmentPath.assign(sky.begin(), sky.end());
        settings_.environmentRotation = -75;
        settings_.environmentIntensity = .56f;
        settings_.showSkybox = true;
        settings_.shadowRange = 165;
        settings_.shadowResolution = 2048;
        settings_.temporalAntialiasing = true;
        settings_.gtaoRadius = 1.35f;
        settings_.contactShadowDistance = .7f;
        settings_.bloomIntensity = .105f;
        settings_.bloomThreshold = 1.25f;
        settings_.colorGrade.saturation = 1.08f;
        settings_.vignette = .105f;
        settings_.dlss = false;
        settings_.windVelocity = {4.2, 1.0};
        settings_.fog.color = {.69, .77, .87};
        settings_.fog.baseHeight = 55;
        settings_.fog.maxDistance = 2400;
        settings_.fog.density = .00215f;
        settings_.fog.heightFalloff = .012f;
        settings_.fog.anisotropy = .31f;
        settings_.fog.multipleScattering = .17f;
        settings_.fog.historyWeight = .80f;
        settings_.fog.volumes = {{{-138, 66, -118}, 410, .0016f, {1.45, .12, .76}, {}},
                                 {{341, 71, -513}, 460, .0012f, {1.21, .15, .82}, {}}};
        lights_ = {{Observatory + Vec3{-19, 3, 7}, {1, .61, .3}, 48.f, 14},
                   {Observatory + Vec3{19, 3, 7}, {1, .61, .3}, 48.f, 14}};
        const auto info = gpu.GetInfo();
        if (options_.sunrise) {
            const auto dawn =
                (assets / "LakesideSunrise" / "lakeside_sunrise_water.hdr").u8string();
            settings_.environmentPath.clear();
            settings_.imageBasedLighting = false;
            settings_.showSkybox = false;
            settings_.dynamicAtmosphere = true;
            settings_.dynamicSkyLighting = true;
            settings_.environmentIntensity = 1.1f;
            settings_.atmosphereSolarIrradiance = 6.5f;
            settings_.aerosolDensity = .68f;
            settings_.waterReflection.environmentPath.assign(dawn.begin(), dawn.end());
            settings_.waterReflection.intensity = .53f;
            settings_.waterReflection.faceSize = 256;
            settings_.sun = {{-.36, -.32, .90}, {1, .53, .23}, 7.5f};
            settings_.cloudCoverage = .33f;
            settings_.cloudShadowStrength = .16f;
            settings_.environmentColor = {.23, .33, .53};
            settings_.fog.color = {.56, .68, .86};
            settings_.fog.baseHeight = 43;
            settings_.fog.density = .00103f;
            settings_.fog.heightFalloff = .005f;
            settings_.fog.anisotropy = .42f;
            settings_.textureLodBias = -.45f;
            SetTarnPost(!options_.baselinePost);
            settings_.fog.volumes = {{{-124, 48, 83}, 215, .00085f, {1.35, .10, .89}, {}},
                                     {{406, 63, -578}, 430, .0014f, {1.23, .12, .84}, {}}};
            settings_.shadowResolution = 2048;
            settings_.shadowRange = 410;
            settings_.cascadedShadows = true;
            settings_.virtualShadows = true;
            settings_.shadowLightAngularRadius = .011f;
            settings_.waterReflection.temporalAntialiasing = true;
            settings_.rayTracing.inheritWaterReflections = false;
            settings_.rayTracing.reflections = info.rayTracing && options_.reflections;
            settings_.rayTracing.waterReflections = info.rayTracing;
            settings_.rayTracing.refractions = info.rayTracing;
            settings_.rayTracing.maxDistance = 1600;
            settings_.rayTracing.shadows = info.rayTracing;
            settings_.rayTracing.indirectDiffuse = info.rayTracing && options_.indirect;
            settings_.rayTracing.indirectStrength = .20f;
            settings_.rayTracing.denoiser = info.rayTracing && options_.balanced;
            const auto aa = options_.aa;
            settings_.dlss = info.dlss && aa != Antialiasing::Taa &&
                             (aa != Antialiasing::Auto || !options_.basic.frames);
            settings_.dlssPreset = aa == Antialiasing::Ultra         ? DlssPreset::UltraPerformance
                                   : aa == Antialiasing::Performance ? DlssPreset::Performance
                                                                     : DlssPreset::Quality;
            settings_.dlssQuality =
                settings_.dlss && (aa >= Antialiasing::Quality ||
                                   (aa == Antialiasing::Auto && options_.height > 1080));
            lights_.push_back({{-194, 94, 159}, {.64, .80, 1.}, 2.65f, 108.f});
            if (options_.winter) {
                settings_.sun = {{-.53, -.34, .80}, {1, .56, .31}, 6.8f};
                settings_.environmentIntensity = 1.25f;
                settings_.aerosolDensity = .42f;
                settings_.cloudCoverage = .26f;
                settings_.fog.density = .00088f;
                settings_.fog.color = {.46, .61, .85};
                settings_.fog.volumes = {{{-127, 46, 95}, 164, .0027f, {1, .059, .73}, {}}};
                lights_ = {{{-123, 53, 218}, {1, .41, .12}, 12.f, 9},
                           {{-128, 52.6, 213}, {1, .36, .11}, 6.f, 7},
                           {{-135.5, 52.35, 224.4}, {1, .48, .18}, 6.f, 5}};
            }
            lights_[0].castsShadow = info.rayTracing;
            lights_[1].castsShadow = info.rayTracing;
        }
        initialProfile_ = options_.profile;
        original_ = settings_;
        originalLights_ = lights_;
        originalPost_ = options_.baselinePost;
        ApplyProfile(options_.profile);
        Log::Info(std::string(options_.winter    ? "첫눈 내린 호숫가 산장 | "
                              : options_.sunrise ? "아스테르 빙하호의 새벽 | "
                                                 : "아스테르 능선 관측소 | ") +
                  info.deviceName);
        LogQuality();
    }

    void ApplyProfile(Profile profile) {
        settings_ = original_;
        lights_ = originalLights_;
        options_.baselinePost = originalPost_;
        options_.profile = profile;
        if (profile == Profile::Original) {
            if (options_.profile != initialProfile_ && settings_.dlss) {
                settings_.dlssQuality = true;
                settings_.dlssPreset = DlssPreset::Quality;
            }
            return;
        }
        if (profile == Profile::Fast && settings_.dlss)
            settings_.dlssPreset = DlssPreset::Quality;
        settings_.rayTracing = {};
        for (auto& light : lights_)
            light.castsShadow = false;
        settings_.waterReflection.temporalAntialiasing = false;
        settings_.gtaoRadius = 0;
        settings_.contactShadowDistance = 0;
        settings_.shadowResolution = 1024;
        settings_.shadowRange = 165;
        settings_.shadowLightAngularRadius = 0;
        settings_.virtualShadows = false;
        settings_.cascadedShadows = false;
        settings_.shadows = profile == Profile::Fast;
        if (options_.aa == Antialiasing::Auto) {
            settings_.dlss = GetGpuDevice().GetInfo().dlss;
            settings_.dlssQuality = settings_.dlss;
            settings_.dlssPreset =
                profile == Profile::Maximum ? DlssPreset::UltraPerformance : DlssPreset::Quality;
        }
        if (profile == Profile::Maximum) {
            settings_.fog.density = 0;
            settings_.fog.volumes.clear();
            settings_.cloudCoverage = 0;
            settings_.cloudShadowStrength = 0;
            settings_.localExposure = 0;
            settings_.bloomIntensity = 0;
        }
    }

    void LogQuality() const {
        const auto aa = !settings_.dlss          ? "TAA"
                        : !settings_.dlssQuality ? "DLAA"
                        : settings_.dlssPreset == DlssPreset::UltraPerformance
                            ? "DLSS Ultra Performance"
                        : settings_.dlssPreset == DlssPreset::Performance ? "DLSS Performance"
                                                                          : "DLSS Quality";
        Log::Info(std::string(aa) + (settings_.shadows ? " | 그림자 켬" : " | 그림자 끔") +
                  (settings_.rayTracing.reflections ? " | 표면 반사 RT 켬" : "") +
                  (settings_.rayTracing.shadows ? " | 방향광 RT 켬" : " | 방향광 RT 끔") +
                  (settings_.rayTracing.indirectDiffuse
                       ? settings_.rayTracing.denoiser ? " | 간접광 RT 균형" : " | 간접광 RT 켬"
                       : " | 간접광 RT 끔"));
    }

    void SetTarnPost(bool enabled) {
        settings_.physicallyBasedBloom = enabled;
        settings_.bloomIntensity = enabled ? .061f : .105f;
        settings_.bloomRadius = enabled ? .82f : 1.f;
        settings_.bloomScatter = enabled ? .62f : .68f;
        settings_.bloomFireflySuppression = enabled ? .38f : 0.f;
        settings_.localExposure = enabled ? .27f : 0.f;
        settings_.vignette = .16f;
        auto& grade = settings_.colorGrade;
        grade = {};
        grade.saturation = enabled ? 1.21f : 1.08f;
        if (enabled) {
            grade.temperatureK = 6650.f;
            grade.contrast = 1.26f;
            grade.vibrance = .16f;
            grade.lift = {.001f, .003f, .002f};
            grade.gamma = {1.05f, 1.08f, 1.07f};
            grade.midtones = {.14f, .18f, .06f};
            grade.highlights = {.19f, .08f, -.13f};
            if (options_.winter) {
                grade.temperatureK = 7100.f;
                grade.contrast = 1.16f;
                grade.saturation = 1.12f;
                grade.gamma = {1.08f, 1.09f, 1.11f};
                settings_.bloomIntensity = .074f;
            }
        }
    }

    void StopLooking() {
        if (looking_) {
            GetWindow().SetRelativeMouseMode(false);
            Input::ConsumeMouseDelta();
            looking_ = false;
        }
    }

    void OnEvent(Event& event) override {
        Application::OnEvent(event);
        if (options_.benchmark || options_.basic.frames || !options_.sequence.empty() ||
            !options_.basic.capture.empty())
            return;
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<WindowLostFocusEvent>([&](const WindowLostFocusEvent&) {
            StopLooking();
            return false;
        });
        dispatcher.Dispatch<MouseButtonPressedEvent>([&](const MouseButtonPressedEvent& button) {
            if (button.GetMouseButton() != static_cast<int32>(LuxMouseButton::Right) || touring_)
                return false;
            Input::ConsumeMouseDelta();
            looking_ = GetWindow().SetRelativeMouseMode(true);
            return looking_;
        });
        dispatcher.Dispatch<MouseButtonReleasedEvent>([&](const MouseButtonReleasedEvent& button) {
            if (button.GetMouseButton() != static_cast<int32>(LuxMouseButton::Right))
                return false;
            StopLooking();
            return true;
        });
    }

    double GetFixedUpdateStep() const override {
        return options_.uncapped ? 1. / 120 : 1. / 60;
    }

    void OnUpdate(double dt) override {
        if (Input::WasActionPressed("exit")) {
            Close();
            return;
        }
        if (options_.benchmark || !options_.sequence.empty() || !options_.basic.capture.empty())
            return;
        if (options_.sunrise &&
            (Input::WasActionPressed("maximum") || Input::WasActionPressed("fast") ||
             Input::WasActionPressed("original"))) {
            ApplyProfile(Input::WasActionPressed("maximum") ? Profile::Maximum
                         : Input::WasActionPressed("fast")  ? Profile::Fast
                                                            : Profile::Original);
            LogQuality();
        }
        if (options_.sunrise && !options_.basic.frames && Input::WasActionPressed("toggle-culling"))
            options_.gpuCulling = !options_.gpuCulling;
        if (options_.sunrise && Input::WasActionPressed("toggle-gi")) {
            if (GetGpuDevice().GetInfo().rayTracing)
                settings_.rayTracing.indirectDiffuse = !settings_.rayTracing.indirectDiffuse;
            LogQuality();
        }
        if (options_.sunrise && Input::WasActionPressed("toggle-ray-shadows")) {
            if (GetGpuDevice().GetInfo().rayTracing)
                settings_.rayTracing.shadows = !settings_.rayTracing.shadows;
            LogQuality();
        }
        if (options_.sunrise && Input::WasActionPressed("toggle-aa")) {
            if (GetGpuDevice().GetInfo().dlss) {
                const bool toQuality = settings_.dlss && !settings_.dlssQuality;
                settings_.dlss = !settings_.dlss || toQuality;
                settings_.dlssQuality = toQuality;
            }
            LogQuality();
        }
        if (options_.sunrise && Input::WasActionPressed("toggle-post")) {
            options_.baselinePost = !options_.baselinePost;
            SetTarnPost(!options_.baselinePost);
        }
        if (options_.winter) {
            const auto jump = [&](const char* action, View view) {
                if (Input::WasActionPressed(action)) {
                    free_.SetView(view);
                    touring_ = false;
                }
            };
            jump("chalet", ChaletView);
            jump("glacier", IceDetailView);
            jump("summit", WinterFlight.front());
            jump("porch", {{-123, 52.4, 225}, {-123, 52.8, 216}});
        }
        if (Input::WasActionPressed("reset-flight")) {
            free_.SetView(StartView());
            touring_ = false;
        }
        if (Input::WasActionPressed("tour")) {
            StopLooking();
            if (touring_)
                free_.SetView(
                    FlightView(tourTime_ / FlightDuration, options_.sunrise, options_.winter));
            else
                tourTime_ = 0;
            touring_ = !touring_;
        }
        if (touring_) {
            tourTime_ += dt;
            if (tourTime_ >= FlightDuration) {
                free_.SetView(FlightView(1., options_.sunrise, options_.winter));
                touring_ = false;
            }
            return;
        }
        const auto axis = [](const char* positive, const char* negative) {
            return int(Input::IsActionDown(positive)) - int(Input::IsActionDown(negative));
        };
        const bool slow =
            Input::IsKeyPressed(LuxKey::LeftCtrl) || Input::IsKeyPressed(LuxKey::RightCtrl);
        const bool boost =
            Input::IsKeyPressed(LuxKey::LeftShift) || Input::IsKeyPressed(LuxKey::RightShift);
        const double speed = slow ? 2.5 : boost ? 130. : 20.;
        const double sensitivity = slow || Input::IsKeyPressed(LuxKey::C) ? .32 : 1.;
        const auto [dx, dy] = Input::ConsumeMouseDelta();
        free_.yaw += (axis("look-right", "look-left") * dt * 1.4 + (looking_ ? dx * .0023 : 0)) *
                     sensitivity;
        free_.pitch = std::clamp(
            free_.pitch + (axis("look-up", "look-down") * dt * 1.25 - (looking_ ? dy * .0023 : 0)) *
                              sensitivity,
            -1.54, 1.54);
        const auto move = LuxSamples::Movement();
        const auto forward = Vec3{std::sin(free_.yaw), 0, -std::cos(free_.yaw)};
        const auto right = Vec3{std::cos(free_.yaw), 0, std::sin(free_.yaw)};
        free_.position = free_.position + (forward * move.y + right * move.x) * (speed * dt);
        free_.position.x = std::clamp(free_.position.x, -1200.0, 1400.0);
        free_.position.z = std::clamp(free_.position.z, -1750.0, 840.0);
        const auto clearance =
            std::hypot(free_.position.x - Observatory.x, free_.position.z - Observatory.z) < 15
                ? 23.
                : 1.65;
        const double ground = AsterRidge::FlightGround(free_.position.x, free_.position.z,
                                                       options_.sunrise, options_.winter);
        free_.position.y =
            std::clamp(free_.position.y + axis("climb", "descend") * speed * .75 * dt,
                       ground + clearance, 1950.0);
    }

    bool EnvironmentReady() const {
        return options_.sunrise ? renderer_.IsWaterReflectionReady()
                                : renderer_.IsEnvironmentReady();
    }

    void OnRender(float elapsed) override {
        auto& gpu = GetGpuDevice();
        PerspectiveCamera camera;
        camera.SetPerspective(
            ToRadians(!options_.benchmark && !touring_ && options_.basic.capture.empty() &&
                              Input::IsKeyPressed(LuxKey::C)
                          ? 22
                      : options_.sunrise ? 57
                                         : 47),
            double(GetWindow().GetWidth()) / std::max(1u, GetWindow().GetHeight()), .35, 6500);
        const bool recording = !options_.sequence.empty();
        const bool still = !options_.basic.capture.empty();
        auto view = View{free_.position, free_.position + free_.Forward()};
        const auto flightFrame = options_.benchmark ? frameTimes_.size() : captured_;
        if (recording || options_.benchmark)
            view = FlightView(double(flightFrame) / (FlightFrames - 1), options_.sunrise,
                              options_.winter);
        else if (still)
            view = options_.sunrise && !options_.wideShot
                       ? StartView()
                       : FlightView(options_.wideShot ? 0.0 : .48, false);
        else if (touring_)
            view = FlightView(tourTime_ / FlightDuration, options_.sunrise, options_.winter);
        if (touring_ || recording || still || options_.benchmark)
            view.position.y = std::max(
                view.position.y,
                AsterRidge::GroundHeight(view.position.x, view.position.z, options_.sunrise) + 5);
        camera.SetPosition(view.position);
        camera.SetTarget(view.target);
        settings_.weatherTime = recording || options_.benchmark ? double(flightFrame) / 30.0
                                : still                         ? 8.0
                                                                : elapsed;
        world_.UpdateWater(gpu, settings_.weatherTime);
        renderer_.ResetStats();
        settings_.gpuFrustumCulling = options_.gpuCulling;
        renderer_.BeginScene(camera,
                             SceneRenderView(settings_, options_.sunrise ? 1.13f : .82f, lights_));
        uint32 width = 0, height = 0;
        GetWindow().GetFramebufferSize(width, height);
        terrainTriangles_ = world_.Draw(renderer_, camera, height);
        renderer_.EndScene();
        if (!renderer_.GetLastAssetError().empty() &&
            renderer_.GetLastAssetError() != lastRendererError_) {
            lastRendererError_ = renderer_.GetLastAssetError();
            Log::Warn(lastRendererError_);
        }
        if (renderer_.GetStats().meshCount < (options_.sunrise ? 13u : 6u))
            throw std::runtime_error("관측소의 지형·수목·시설을 렌더러에 제출하지 못했습니다.");
        const auto captureAfter = WarmupFrames + (options_.sunrise && still ? MeasuredFrames : 0);
        captureFrame_ = EnvironmentReady() && !renderer_.HasPendingMaterialTextures() &&
                        (recording || still) && presented_ >= captureAfter;
        if (captureFrame_ && !gpu.RequestFrameCapture())
            throw std::runtime_error("비행 프레임 캡처를 요청하지 못했습니다.");
    }

    void OnFramePresented() override {
        const auto& stats = GetGpuDevice().GetFrameStats();
        if ((options_.benchmark || options_.basic.frames || !options_.basic.capture.empty() ||
             !options_.sequence.empty()) &&
            GetGpuDevice().GetCounters().validationErrors)
            throw std::runtime_error("GPU 검증 중 오류가 발생했습니다.");
        if (!settings_.dlss && stats.dlssPasses)
            throw std::runtime_error("TAA 설정에서 DLSS 패스가 실행되었습니다.");
        const bool ready = EnvironmentReady() && !renderer_.HasPendingMaterialTextures();
        if (assetWait_.Expired(ready, std::chrono::steady_clock::now()))
            throw std::runtime_error("아스테르 능선의 환경맵 또는 재질을 준비하지 못했습니다. " +
                                     renderer_.GetLastAssetError());
        if (!ready)
            return;
        ++presented_;
        const bool gpuCulling = stats.cullingCandidates && stats.indirectDrawCalls;
        const auto logVisibility = [&] {
            std::cout << "culling=" << (gpuCulling ? "gpu" : "cpu")
                      << " indirect=" << stats.indirectDrawCalls
                      << " candidates=" << stats.cullingCandidates << '\n';
        };
        if ((options_.uncapped || options_.sunrise) && !options_.benchmark &&
            !options_.basic.frames && options_.sequence.empty() && options_.basic.capture.empty()) {
            const auto now = std::chrono::steady_clock::now();
            if (!titleFrames_)
                titleSince_ = now;
            ++titleFrames_;
            const double span = std::chrono::duration<double>(now - titleSince_).count();
            if (span >= .75) {
                std::ostringstream caption;
                caption << (options_.winter ? "LuxEngine · 첫눈 내린 호숫가 산장" : "LuxEngine")
                        << "  |  " << std::fixed << std::setprecision(1)
                        << (titleFrames_ - 1) / span << " FPS  |  "
                        << (options_.profile == Profile::Maximum ? "F1 최고 FPS"
                            : options_.profile == Profile::Fast  ? "F2 균형"
                                                                 : "F3 원래 설정");
                if (options_.sunrise) {
                    caption << "  |  F4 " << (gpuCulling ? "GPU 선별" : "CPU 선별");
                    if (gpuCulling) {
                        caption << " · 간접 " << stats.indirectDrawCalls;
                        if (stats.completedCullingCandidates)
                            caption << " · 가시 " << stats.completedVisibleInstances << '/'
                                    << stats.completedCullingCandidates;
                    } else if (options_.gpuCulling)
                        caption << " (GPU 요청)";
                }
                if (options_.winter)
                    caption << "  |  1 산장 · 2 빙산 · 3 상공 · 4 현관";
                caption << "  |  F 자동 비행 · 우클릭 시점 · WASD 이동 · Q/E 고도 · Ctrl 정밀 · "
                           "Shift 가속 · C 확대";
                SDL_SetWindowTitle(GetWindow().GetNativeHandle(), caption.str().c_str());
                titleFrames_ = 0;
            }
        }
        if (options_.benchmark && presented_ % 60 == 0)
            std::cout << "presented=" << presented_ << " GPU=" << stats.gpuTimeMs
                      << " ms wait=" << stats.cpuWaitMs << " ms" << std::endl;
        if (options_.benchmark && presented_ >= 60) {
            const auto now = std::chrono::steady_clock::now();
            if (presented_ > 60)
                frameTimes_.push_back(
                    std::chrono::duration<double, std::milli>(now - lastFrame_).count());
            lastFrame_ = now;
            if (frameTimes_.size() == FlightFrames) {
                std::ranges::sort(frameTimes_, std::greater<>{});
                const auto lowCount = (FlightFrames + 99) / 100;
                const auto fps = [&](size_t count) {
                    return 1000.0 * count /
                           std::accumulate(frameTimes_.begin(), frameTimes_.begin() + count, 0.);
                };
                std::cout << std::fixed << std::setprecision(2) << "frames=" << frameTimes_.size()
                          << " fps=" << fps(FlightFrames) << " low1=" << fps(lowCount)
                          << " worstMs=" << frameTimes_.front()
                          << " vsync=" << GetWindow().IsVSync() << " DLSS=" << stats.dlssRenderWidth
                          << 'x' << stats.dlssRenderHeight << " RT=" << stats.rayTracedPasses
                          << " draws=" << stats.drawCalls << " batches=" << stats.instancedDrawCalls
                          << " instances=" << stats.instancedObjects
                          << " indirect=" << stats.indirectDrawCalls
                          << " completedVisible=" << stats.completedVisibleInstances << "/"
                          << stats.completedCullingCandidates
                          << " farTrees=" << world_.FarTreeCount() << '/' << world_.TreeCount()
                          << " detailTrees=" << world_.DetailedTreeCount()
                          << " giHistory=" << stats.rayDiffuseHistoryPasses
                          << " depthReuse=" << stats.rayDepthReusePasses
                          << " validation=" << GetGpuDevice().GetCounters().validationErrors
                          << '\n';
                Close();
            }
        }
        if ((options_.basic.frames || !options_.basic.capture.empty()) &&
            settings_.rayTracing.indirectDiffuse && settings_.rayTracing.denoiser &&
            !stats.rayDenoiserPasses)
            throw std::runtime_error("요청한 간접광 필터가 실행되지 않았습니다.");
        if (options_.sunrise && !options_.basic.capture.empty() && presented_ > WarmupFrames &&
            stats.gpuTimeMs >= 0 && stats.gpuPostTimeMs >= 0 &&
            stats.gpuTimingFrame > timingFrame_) {
            timingFrame_ = stats.gpuTimingFrame;
            gpuSamples_.push_back(stats.gpuTimeMs);
            postSamples_.push_back(stats.gpuPostTimeMs);
            const std::array phases{stats.gpuShadowTimeMs, stats.gpuSceneColorTimeMs,
                                    stats.gpuCompositeTimeMs, stats.gpuTemporalTimeMs};
            for (size_t i = 0; i < phases.size(); ++i)
                if (phases[i] >= 0)
                    phaseSamples_[i].push_back(phases[i]);
        }
        if (captureFrame_) {
            if (!options_.sequence.empty()) {
                std::ostringstream file;
                file << "frame-" << std::setw(4) << std::setfill('0') << ++captured_ << ".ppm";
                LuxSamples::WritePpmCapture(GetGpuDevice(), options_.sequence / file.str());
                if (captured_ == FlightFrames)
                    Close();
            } else if (!options_.basic.capture.empty()) {
                LuxSamples::WritePpmCapture(GetGpuDevice(), options_.basic.capture);
                std::cout << "DLSS " << stats.dlssPasses << " (" << stats.dlssRenderWidth << 'x'
                          << stats.dlssRenderHeight << "), temporal " << stats.temporalResolvePasses
                          << ", RT " << stats.rayTracedPasses << ", fog "
                          << stats.volumetricFogPasses << ", virtual pages "
                          << stats.virtualShadowPages << '/' << stats.requestedShadowPages
                          << ", GPU " << stats.gpuTimeMs << " ms, post " << stats.gpuPostTimeMs
                          << " ms, validation " << GetGpuDevice().GetCounters().validationErrors
                          << '\n';
                if (!gpuSamples_.empty()) {
                    std::ranges::sort(gpuSamples_);
                    std::ranges::sort(postSamples_);
                    const auto middle = gpuSamples_.size() / 2;
                    std::cout << "Timing samples " << gpuSamples_.size() << ", GPU median "
                              << gpuSamples_[middle] << " ms, final post median "
                              << postSamples_[middle] << " ms\n";
                }
                std::cout << "Terrain triangles " << terrainTriangles_ << '\n';
                logVisibility();
                std::cout << "Batches " << stats.instancedDrawCalls << ", instances "
                          << stats.instancedObjects << ", far trees " << world_.FarTreeCount()
                          << '/' << world_.TreeCount() << ", detail trees "
                          << world_.DetailedTreeCount() << '\n';
                std::cout << "GI filter " << stats.rayDenoiserPasses << ", ReSTIR "
                          << stats.restirPasses << ", water history "
                          << stats.waterTemporalHistoryPasses << ", GI history "
                          << stats.rayDiffuseHistoryPasses << ", depth reuse "
                          << stats.rayDepthReusePasses << ", draws " << stats.drawCalls
                          << ", AS builds " << stats.accelerationStructureBuilds << '\n';
                constexpr std::array names{"shadow", "scene", "composite", "temporal"};
                for (size_t i = 0; i < names.size(); ++i) {
                    auto& samples = phaseSamples_[i];
                    if (samples.empty())
                        continue;
                    std::ranges::sort(samples);
                    std::cout << names[i] << " median " << samples[samples.size() / 2] << " ms\n";
                }
                stillSaved_ = true;
                Close();
            }
        }
        if (options_.basic.frames && options_.basic.capture.empty() &&
            presented_ >= options_.basic.frames) {
            if (options_.sunrise && !stats.temporalResolvePasses && !stats.dlssPasses)
                throw std::runtime_error("빙하호에서 시간 누적 패스가 누락됐습니다.");
            if (settings_.rayTracing.shadows && !stats.rayTracedPasses)
                throw std::runtime_error("빙하호에서 요청한 레이 조명이 실행되지 않았습니다.");
            if (options_.sunrise)
                logVisibility();
            Close();
        }
    }

    void OnShutdown() override {
        StopLooking();
        world_ = AsterRidge::Landscape{};
        renderer_.Shutdown();
    }

    Options options_;
    bool looking_ = false, originalPost_ = false;
    unsigned titleFrames_ = 0;
    std::chrono::steady_clock::time_point titleSince_;
    Profile initialProfile_ = Profile::Original;
    Render3DSettings original_;
    std::vector<PointLight> originalLights_;
    bool touring_, stillSaved_ = false, captureFrame_ = false;
    AsterRidge::AssetWait assetWait_;
    std::chrono::steady_clock::time_point lastFrame_;
    std::vector<double> frameTimes_;
    size_t terrainTriangles_ = 0;
    unsigned presented_ = 0, captured_ = 0;
    double tourTime_ = 0;
    uint64 timingFrame_ = 0;
    std::vector<double> gpuSamples_, postSamples_;
    std::array<std::vector<double>, 4> phaseSamples_;
    std::string lastRendererError_;
    FlightControl free_;
    Renderer3D::Context renderer_;
    AsterRidge::Landscape world_;
    Render3DSettings settings_;
    std::vector<PointLight> lights_;
};

int Run(int argc, char** argv) {
    auto options = Parse(argc, argv);
    if (options.basic.help) {
        std::cout
            << "아스테르 능선 관측소\nWASD 이동 · Q/E 고도 · IJKL 시점 · F 자동 비행 · R "
               "처음 위치 · Esc 종료\n"
               "빙하호에서 H 방향광 그림자 · G 간접광 · T 안티앨리어싱 · P 후처리\n"
               "--sunrise | --ice-detail | --winter [--aa dlaa|quality|performance|ultra|taa] "
               "[--gi on|balanced|off] [--reflections] [--size 1920x1080]\n"
               "산장 보기  1 산장 · 2 빙산 · 3 상공 · 4 현관\n"
               "우클릭 시점 · Shift 가속 · Ctrl 정밀 · C 확대 · F1 최대 FPS · F2 균형 · F3 초기 "
               "설정 · F4 CPU/GPU 시야 선별 전환\n"
               "--max-fps  --fast  --benchmark  --uncapped  --gpu-culling  --taa  --baseline-post  "
               "--flythrough  --capture 파일.ppm [--wide]  "
               "--sequence 빈폴더  --smoke-test\n";
        return 0;
    }
    if (!options.sequence.empty()) {
        fs::create_directories(options.sequence);
        if (!fs::is_empty(options.sequence))
            throw std::runtime_error("시연 프레임은 비어 있는 폴더에 저장해 주세요.");
    }
    ObservatoryFlight demo(std::move(options));
    if (!demo.Initialize())
        return 1;
    return demo.Run() == 0 && demo.Complete() ? 0 : 1;
}
} // namespace

LUX_ENGINE_MAIN(Run)
