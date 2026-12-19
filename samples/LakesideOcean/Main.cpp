#include "CoastalWaveContact.hpp"
#include "Northlight.hpp"
#include <Common/SampleApplication.hpp>
#include <LuxEngine/Application.hpp>
#include <LuxEngine/Assets/AssetManager.hpp>
#include <LuxEngine/Audio/AudioEngine.hpp>
#include <LuxEngine/EntryPoint.hpp>
#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <locale>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace LuxEngine;

constexpr double Patch = 64;
constexpr double HalfPatch = Patch / 2;
constexpr double BuoyRadius = .21;
constexpr double Tau = 2 * std::numbers::pi;
constexpr int FirstWaterRow = -2, LastCoastalWaterRow = 1;
constexpr double CoastHorizon = 1800;
constexpr double CoastalSeaLevel = Northlight::SeaLevel;
constexpr Vec3 BreakersEye{-7.4, 1.27, 11.0};
constexpr Vec3 BreakersTarget{4.5, .64, -18.4};
constexpr Vec3 ShallowsEye{2.4, 3.1, 7.8};
constexpr Vec3 ShallowsTarget{5.2, .12, 4.15};

enum class CameraView { Default, Shore, Waterline, Breakers, Aerial, Beacon };

struct Options {
    bool smoke = false;
    bool benchmark = false;
    bool pacedBenchmark = false;
    bool uncapped = false;
    bool rayTracing = true;
    bool fixedWindow = false;
    bool squall = false;
    bool cinematic = false;
    bool showcase = false;
    bool shallowInspection = false;
    bool postProcessing = true;
    bool seaMist = true;
    std::optional<double> foamHalfLife;
    std::optional<bool> dlss;
    bool dlssQuality = false;
    std::optional<bool> temporalAntialiasing;
    std::filesystem::path capture;
    std::filesystem::path sequence;
    unsigned tick = 120;
    unsigned sequenceLength = 180;
    uint32 width = 1440, height = 810, oceanGrid = 256;
    CameraView view = CameraView::Default;
};

void MakeHorizon(GpuDevice& device, Mesh3D& mesh) {
    constexpr double left = -Patch - HalfPatch, right = Patch + HalfPatch;
    constexpr double back = FirstWaterRow * Patch - HalfPatch;
    constexpr double front = LastCoastalWaterRow * Patch + HalfPatch;
    std::vector<Vertex3D> vertices;
    std::vector<uint32> indices;
    const auto strip = [&](double x0, double z0, double x1, double z1) {
        const auto first = static_cast<uint32>(vertices.size());
        for (const auto p : {Vec2{x0, z0}, Vec2{x0, z1}, Vec2{x1, z0}, Vec2{x1, z1}})
            vertices.push_back({{p.x, -.11, p.y}, {0, 1, 0}, {p.x / Patch, p.y / Patch}});
        indices.insert(indices.end(),
                       {first, first + 1, first + 2, first + 2, first + 1, first + 3});
    };
    constexpr double overlap = 5;
    strip(-CoastHorizon, -CoastHorizon, CoastHorizon, back + overlap);
    strip(-CoastHorizon, front - overlap, CoastHorizon, CoastHorizon);
    strip(-CoastHorizon, back + overlap, left + overlap, front - overlap);
    strip(right - overlap, back + overlap, CoastHorizon, front - overlap);
    if (!mesh.Upload(&device, vertices, indices))
        throw std::runtime_error("Could not upload the ocean horizon");
}

double WaterTextureNoise(double u, double v, uint32 width, uint32 depth, uint32 seed) {
    const double x = u * width, z = v * depth;
    const int ix = static_cast<int>(std::floor(x)), iz = static_cast<int>(std::floor(z));
    const double fx = x - ix, fz = z - iz;
    constexpr std::array<Vec2, 8> gradients{{{1, 0},
                                             {0, 1},
                                             {-1, 0},
                                             {0, -1},
                                             {.7071, .7071},
                                             {-.7071, .7071},
                                             {-.7071, -.7071},
                                             {.7071, -.7071}}};
    const auto corner = [&](int dx, int dz) {
        const uint32 px = static_cast<uint32>(ix + dx) & (width - 1);
        const uint32 pz = static_cast<uint32>(iz + dz) & (depth - 1);
        uint32 hash = (px * 0x85ebca6bu) ^ (pz * 0xc2b2ae35u) ^ seed;
        hash ^= hash >> 16u;
        hash *= 0x7feb352du;
        hash ^= hash >> 15u;
        hash *= 0x846ca68bu;
        hash ^= hash >> 16u;
        const auto direction = gradients[hash & 7u];
        return direction.x * (fx - dx) + direction.y * (fz - dz);
    };
    const auto fade = [](double t) { return t * t * t * (t * (6 * t - 15) + 10); };
    return .5 + .76 * std::lerp(std::lerp(corner(0, 0), corner(1, 0), fade(fx)),
                                std::lerp(corner(0, 1), corner(1, 1), fade(fx)), fade(fz));
}

std::vector<uint8> MakeBubbleCoverage(uint32 size) {
    std::vector<uint8> coverage(size_t(size) * size, 13);
    uint32 state = 0xd06597e1u;
    const auto jitter = [&] {
        state ^= state << 13u;
        state ^= state >> 17u;
        state ^= state << 5u;
        return double(state >> 8u) / 16777216.;
    };
    const uint32 mask = size - 1;
    const auto grain = [&](double x, double y) {
        const double pick = jitter();
        const double radius = .74 + 1.57 * pick * pick;
        const double width = radius * (.85 + .50 * jitter());
        const double depth = radius * (.86 + .40 * jitter());
        const double lean = (jitter() - .5) * .60;
        const double density = .35 + .49 * jitter();
        const double inverseWidth = 1. / width, inverseDepth = 1. / depth;
        const double span = width * (1 + std::abs(lean));
        for (int py = static_cast<int>(std::floor(y - depth));
             py <= static_cast<int>(std::ceil(y + depth)); ++py) {
            const double v = (py + .5 - y) * inverseDepth;
            const double rowWeight = 1. - v * v;
            for (int px = static_cast<int>(std::floor(x - span));
                 px <= static_cast<int>(std::ceil(x + span)); ++px) {
                const double u = (px + .5 - x) * inverseWidth + lean * v;
                const double body = std::max(0., rowWeight - u * u);
                const double amount = density * body * (.56 + .44 * body);
                const auto index = size_t(static_cast<uint32>(py) & mask) * size +
                                   (static_cast<uint32>(px) & mask);
                coverage[index] += static_cast<uint8>((255 - coverage[index]) * amount);
            }
        }
    };
    const size_t groups = coverage.size() / 63;
    for (size_t i = 0; i < groups; ++i) {
        const double x = jitter() * size, y = jitter() * size;
        const double width = 4.0 + 3.5 * jitter(), depth = 3.5 + 3.2 * jitter();
        for (int member = 0; member < 6; ++member) {
            const double offsetX = (jitter() + jitter() - 1.) * width;
            const double offsetY = (jitter() + jitter() - 1.) * depth;
            grain(x + offsetX, y + offsetY);
        }
        const double fleckX = jitter() * size, fleckY = jitter() * size;
        grain(fleckX, fleckY);
    }
    return coverage;
}

void MakeCapillaryNormal(GpuDevice& device, GpuTexture& texture) {
    constexpr uint32 size = 2048;
    const auto foamPattern = MakeBubbleCoverage(size);

    struct Ripple {
        double x, z, steepness, phase;
    };

    std::array ripples{
        Ripple{26, 31, .13, .8},      Ripple{-24, 61, .115, 2.1},   Ripple{58, -35, .12, 4.6},
        Ripple{57, 86, .105, 1.5},    Ripple{113, 41, .10, 5.7},    Ripple{-99, 57, .092, 3.9},
        Ripple{134, -89, .083, 1.3},  Ripple{49, 189, .08, 4.1},    Ripple{247, 67, .073, 2.7},
        Ripple{-239, 189, .064, 5.3}, Ripple{317, -259, .053, 2.2}, Ripple{102, 443, .05, 3.2},
        Ripple{443, 271, .044, 4.7},  Ripple{-545, 273, .039, .4},  Ripple{633, -315, .03, 2.6}};
    for (auto& ripple : ripples)
        ripple.steepness /= std::hypot(ripple.x, ripple.z);
    std::vector<uint8> pixels(size * size * 4);
    const auto encode = [](double v) { return static_cast<uint8>(std::lround(127.5 * (v + 1))); };
    for (uint32 y = 0; y < size; ++y)
        for (uint32 x = 0; x < size; ++x) {
            const double u = Tau * x / size, v = Tau * y / size;
            Vec3 n{0, 0, 1};
            const double warpX = .022 * std::sin(13 * u + 9 * v);
            const double warpZ = .019 * std::cos(7 * u - 15 * v);
            for (const auto& ripple : ripples) {
                const double slope =
                    ripple.steepness *
                    std::cos(ripple.x * (u + warpX) + ripple.z * (v + warpZ) + ripple.phase);
                n.x += ripple.x * slope;
                n.y += ripple.z * slope;
            }
            n = n.Normalized();
            const size_t index = (y * size + x) * 4;
            pixels[index] = encode(n.x);
            pixels[index + 1] = encode(n.y);
            pixels[index + 2] = encode(n.z);
            pixels[index + 3] = foamPattern[index / 4];
        }
    TextureSampling sampling{true, TextureAddressMode::Repeat, true, true,
                             TextureMipSemantic::NormalMean};
    if (!texture.Initialize(&device, size, size, pixels.data(), TextureFilter::Linear,
                            TextureColorSpace::Linear, sampling))
        throw std::runtime_error("Could not upload capillary wave normals");
}

std::string AssetPath(const char* group, const char* filename) {
    const char* executable = SDL_GetBasePath();
    if (!executable)
        throw std::runtime_error("Could not locate the coastal reflection asset");
    const auto directory =
        std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(executable)));
    const auto path = (directory / "assets" / group / filename).u8string();
    return {reinterpret_cast<const char*>(path.data()), path.size()};
}

std::filesystem::path PathFromUtf8(std::string_view text) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

class FrameBufferedMesh {
public:
    bool Initialize(GpuDevice& gpu, std::span<const Vertex3D> vertices,
                    std::span<const uint32> indices) {
        std::vector<Mesh3D> buffers(std::max(2u, gpu.GetInfo().framesInFlight));
        for (auto& mesh : buffers)
            if (!mesh.UploadStreamed(&gpu, vertices, indices))
                return false;
        buffers_ = std::move(buffers);
        active_ = 0;
        return true;
    }

    // Stage at most once per render frame. The current mesh remains readable until publication.
    bool Stage(std::span<const Vertex3D> vertices) {
        return buffers_[Next()].UpdateVertices(vertices);
    }

    void Publish() {
        active_ = Next();
    }

    const Mesh3D& Current() const {
        return buffers_[active_];
    }

    void Release() {
        buffers_.clear();
    }

private:
    size_t Next() const {
        return (active_ + 1) % buffers_.size();
    }

    std::vector<Mesh3D> buffers_;
    size_t active_ = 0;
};

class NorthlightDemo final : public Application {
public:
    explicit NorthlightDemo(Options options)
        : Application({"LuxEngine · Northlight Cape", options.width, options.height,
                       !options.fixedWindow && !options.benchmark}),
          options_(std::move(options)) {}

    int Run() {
        try {
            const int result = Application::Run();
            if (result == 0 && IsScripted() && !runFinished_) {
                std::cerr << "Northlight run ended before collecting its results.\n";
                return 1;
            }
            return result;
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            return 1;
        }
    }

private:
    bool IsCapturing() const {
        return !options_.capture.empty() || !options_.sequence.empty();
    }

    void ToggleSurfAudio() {
        if (AudioEngine::IsMusicPlaying())
            AudioEngine::StopMusic();
        else if (!AudioEngine::PlayMusic(AssetPath("LakesideOcean", "surf.wav"), true, .24f))
            std::cerr << "Could not play the coastal surf ambience.\n";
    }

    void ConfigureFramePacing() {
        if (options_.uncapped) {
            if (!GetGpuDevice().SetVSync(false))
                throw std::runtime_error("Could not disable VSync for uncapped rendering");
            std::cout << "Frame limit off | VSync off" << '\n';
            return;
        }
        if (IsCapturing() || options_.smoke || (options_.benchmark && !options_.pacedBenchmark))
            return;
        const auto display = SDL_GetDisplayForWindow(GetWindow().GetNativeHandle());
        const auto* mode = SDL_GetCurrentDisplayMode(display);
        const double refresh = mode && mode->refresh_rate > 0 ? mode->refresh_rate : 60;
        const auto interval = options_.showcase
                                  ? static_cast<uint32>(std::max(1l, std::lround(refresh / 60.)))
                                  : static_cast<uint32>(std::max(1., std::ceil(refresh / 90.5)));
        const double target = refresh / interval;
        auto& gpu = GetGpuDevice();
        const bool nativePacing = interval <= gpu.GetInfo().maxVSyncInterval;
        if (nativePacing) {
            if (!gpu.SetVSyncInterval(interval))
                throw std::runtime_error("Could not set the coastal VSync interval");
        } else {
            framePeriod_ = static_cast<uint64>(std::lround(1e9 / target));
        }
        std::cout << "Display " << refresh << " Hz | frame target " << target << " FPS | "
                  << (nativePacing ? "VSync interval " + std::to_string(interval)
                                   : "software pacing")
                  << '\n';
    }

    void PaceFrame(uint64 now) {
        if (!framePeriod_)
            return;
        if (!frameDeadline_ || now > frameDeadline_ + framePeriod_)
            frameDeadline_ = now;
        if (now < frameDeadline_)
            SDL_DelayPrecise(frameDeadline_ - now);
        frameDeadline_ += framePeriod_;
    }

    void ResetOrbit() {
        beachEye_ = {-13.8, 2.70, 12.5};
        beachYaw_ = .71;
        beachPitch_ = -.10;
        if (options_.cinematic) {
            beachEye_ = {-12.6, 2.15, 11.2};
            beachYaw_ = .57;
            beachPitch_ = -.065;
        }
        if (options_.showcase) {
            beachEye_ = {-8.2, 2.15 + Northlight::Bed(-8.2, 12.9), 12.9};
            beachYaw_ = .24;
            beachPitch_ = -.087;
        }
        breakersEye_ = previousBreakersEye_ =
            options_.shallowInspection ? ShallowsEye : BreakersEye;
        const Vec3 direction =
            (options_.shallowInspection ? ShallowsTarget : BreakersTarget) - breakersEye_;
        breakersYaw_ = std::atan2(direction.x, -direction.z);
        breakersPitch_ = std::atan2(direction.y, std::hypot(direction.x, direction.z));
    }

    void StopLooking() {
        if (!looking_)
            return;
        GetWindow().SetRelativeMouseMode(false);
        Input::ConsumeMouseDelta();
        looking_ = false;
    }

    void AddBeachCollider() {
        auto mesh = std::make_shared<TriangleMeshCollider3DData>();
        constexpr uint32 width = 45, depth = 69;
        mesh->vertices.reserve(width * depth);
        mesh->indices.reserve((width - 1) * (depth - 1) * 6);
        for (uint32 row = 0; row < depth; ++row) {
            for (uint32 column = 0; column < width; ++column) {
                const double x = -25 + 1.4 * column, z = -46 + 1.4 * row;
                mesh->vertices.push_back({x, Northlight::Bed(x, z), z});
                if (row + 1 < depth && column + 1 < width) {
                    const uint32 a = row * width + column, b = a + width;
                    mesh->indices.insert(mesh->indices.end(), {a, b, a + 1, a + 1, b, b + 1});
                }
            }
        }
        auto shore = scene_.CreateEntity("Beach terrain");
        shore.AddComponent<Rigidbody3DComponent>().type = BodyType::Static;
        shore.AddComponent<TriangleMeshCollider3DComponent>().mesh = std::move(mesh);
        scene_.OnUpdate(scene_.GetSettings().fixedStep);
        RaycastHit3D hit;
        if (!scene_.Raycast3D({-12, 6, 4}, {0, -1, 0}, 12, hit) || hit.entityId != shore.GetId())
            throw std::runtime_error("Beach collider was not queryable after initialization");
        beachColliderError_ = std::abs(hit.point.y - Northlight::Bed(-12, 4));
        if (beachColliderError_ > .13)
            throw std::runtime_error("Beach rendering and collision heights differ");
    }

    void SetLighting(bool enabled) {
        const auto& caps = GetGpuDevice().GetInfo();
        const bool compute = enabled && options_.showcase && caps.rayTracingCompute;
        auto& ray = settings_.rayTracing;
        ray.shadows = ray.refractions = ray.waterReflections = enabled;
        ray.reflections = enabled && options_.cinematic;
        ray.indirectDiffuse = enabled && options_.showcase;
        ray.indirectStrength = .19f;
        ray.denoiser = ray.indirectDiffuse && caps.rayTracing;
        ray.restirDirect = ray.restirIndirect = compute;
        settings_.radianceCascades = {compute ? .23f : 0.f, 5};
        settings_.fog.rayTracedShadows = compute;
        settings_.waterReflection.temporalAntialiasing = enabled && options_.cinematic;
        settings_.hierarchicalReflections = !enabled || !caps.rayTracing;
    }

    void OnInit() override {
        auto& gpu = GetGpuDevice();
        if (options_.benchmark &&
            (!gpu.GetInfo().gpuTimestamps || !gpu.SetVSync(options_.pacedBenchmark)))
            throw std::runtime_error("Could not configure the coastal benchmark");
        ConfigureFramePacing();
        renderer_.Init(&gpu);
        const auto detailStart = std::chrono::steady_clock::now();
        const auto detailMap = AssetPath("LakesideOcean", "coastal-capillary.png");
        const bool baked = std::filesystem::is_regular_file(PathFromUtf8(detailMap));
        if (baked) {
            int width = 0, height = 0;
            std::vector<uint8> rgba;
            if (!AssetManager::DecodeTextureCpu(detailMap, width, height, rgba) || width != 2048 ||
                height != 2048 ||
                !capillary_.Initialize(
                    &gpu, width, height, rgba.data(), TextureFilter::Linear,
                    TextureColorSpace::Linear,
                    {true, TextureAddressMode::Repeat, true, true, TextureMipSemantic::NormalMean}))
                throw std::runtime_error(
                    "Could not load the coastal capillary normal and foam map");
        } else {
            MakeCapillaryNormal(gpu, capillary_);
        }
        if (options_.benchmark) {
            const std::chrono::duration<double, std::milli> elapsed =
                std::chrono::steady_clock::now() - detailStart;
            std::cout << "capillary_source=" << (baked ? "baked" : "procedural")
                      << " prepare_ms=" << elapsed.count() << '\n';
        }
        MakeHorizon(gpu, horizon_);
        MakeSurfEffects(gpu);
        cape_.Upload(gpu);
        AddBeachCollider();

        OceanSpectrumSettings spectrum;
        spectrum.patchLength = Patch;
        spectrum.seed = 48;
        spectrum.resolution = options_.oceanGrid;
        spectrum.windDirection = {-.91, -.4};
        spectrum.spectrumAmplitude = .00011;
        spectrum.choppiness = 1.22;
        spectrum.foamThreshold = .947;
        spectrum.foamSoftness = .105;
        spectrum.windSpeed = options_.cinematic ? 7.1 : 6.6;
        spectrum.swells = {{{4, 1, .215, .85},
                            {6, -2, .105, 2.2},
                            {8, 2, options_.cinematic ? .074 : .045, -.65}}};
        if (options_.showcase) {
            spectrum.windSpeed = 8.9;
            spectrum.spectrumAmplitude = .00021;
            spectrum.choppiness = 1.32;
            spectrum.swells = {{{3, 1, .29, .7}, {5, -2, .135, 2.2}, {11, 4, .067, -.65}}};
        }
        if (options_.squall) {
            spectrum.windSpeed = 11.4;
            spectrum.choppiness = 1.41;
            spectrum.spectrumAmplitude = .00026;
        }
        spectrum.foamHalfLifeSeconds =
            options_.foamHalfLife.value_or(options_.cinematic ? 1.35 : 0.);
        if (!ocean_.Initialize(spectrum) || !water_.UploadOcean(&gpu, ocean_))
            throw std::runtime_error("Could not create the GPU FFT ocean");

        const std::array positions{Vec3{4.8, 2.6, -4.2}, Vec3{8.1, .24, -14.9},
                                   Vec3{13.8, .22, -24.1}};
        for (const auto& p : positions) {
            auto buoy = scene_.CreateEntity("Buoy");
            if (!beachProbe_)
                beachProbe_ = buoy.GetId();
            buoy.GetComponent<TransformComponent>().position = p + Vec3{0, CoastalSeaLevel, 0};
            buoy.AddComponent<Rigidbody3DComponent>().mass = 12;
            buoy.AddComponent<BoxCollider3DComponent>().size = {BuoyRadius * 2, .3, BuoyRadius * 2};
        }
        settings_.showSkybox = true;
        settings_.shadowNormalBias = .05f;
        settings_.virtualShadows = true;
        settings_.cascadedShadows = options_.showcase;
        settings_.environmentRotation = 145;
        settings_.environmentPath = AssetPath("LakesideOcean", "coastal_clouds.hdr");
        settings_.waterReflection = {settings_.environmentPath, 145, 1, 512};
        settings_.sun.direction = {0, -.618, -.786};
        settings_.fog = {{.72, .84, .91}, .00086f, 650, .11f, CoastalSeaLevel, .28f, false};
        settings_.environmentIntensity = .86f;
        settings_.environmentColor = {.23, .32, .37};
        settings_.sun.color = {1, .955, .84};
        settings_.sun.intensity = 2.95f;
        settings_.shadowRange = 78;
        settings_.shadowResolution = 4096;
        settings_.bloomIntensity = .11f;
        settings_.bloomThreshold = 1.3f;
        settings_.screenSpaceAntialiasing = true;
        settings_.temporalAntialiasing = options_.temporalAntialiasing.value_or(true);
        settings_.rayTracing.maxDistance = 48;
        settings_.rayTracing.maxBounces = 1;
        if (options_.cinematic) {
            settings_.environmentPath =
                AssetPath("LakesideOcean", "wasteland_clouds_puresky_4k.hdr");
            settings_.environmentRotation = -75;
            settings_.environmentIntensity = .32f;
            settings_.waterReflection = {settings_.environmentPath, -75, .29f, 512,
                                         options_.rayTracing};
            settings_.sun = {{-.769, -.134, .624}, {1, .76, .50}, 2.25f};
            settings_.fog = {{.42, .55, .69}, .00078f, 900, .085f, CoastalSeaLevel, .54f, false};
            settings_.shadowResolution = 4096;
            settings_.shadowRange = 92;
            settings_.shadowNormalBias = .012f;
            settings_.rayTracing.maxDistance = 76;
            settings_.bloomIntensity = .14f;
            settings_.bloomThreshold = 1.24f;
            settings_.colorGrade.saturation = 1.08f;
            settings_.colorGrade.contrast = 1.15f;
            settings_.colorGrade.temperatureK = 6850.f;
            settings_.vignette = .12f;
        }
        if (options_.showcase) {
            settings_.environmentIntensity = .42f;
            settings_.environmentColor = {.25, .34, .45};
            settings_.waterReflection.intensity = .24f;
            settings_.sun.color = {1, .62, .37};
            settings_.sun.intensity = 2.35f;
            settings_.fog = {{.32, .53, .72}, .00255f, 900, .056f, CoastalSeaLevel, .38f, false};
            settings_.fog.densityVariation = .12f;
            settings_.fog.multipleScattering = .13f;
            settings_.fog.historyWeight = .16f;
            settings_.gtaoRadius = 1.2f;
            settings_.contactShadowDistance = 2.f;
            settings_.gpuFrustumCulling = true;
            settings_.lensFlareStrength = options_.postProcessing && !options_.squall ? .008f : 0.f;
            settings_.shadowLightAngularRadius = .013f;
            settings_.textureLodBias = -.25f;
            settings_.bloomIntensity = .10f;
            settings_.physicallyBasedBloom = true;
            settings_.bloomFireflySuppression = .22f;
            settings_.localExposure = .14f;
            settings_.colorGrade.saturation = 1.19f;
            settings_.colorGrade.contrast = 1.12f;
            settings_.colorGrade.temperatureK = 5900;
            settings_.vignette = .08f;
            if (!IsScripted() && AudioEngine::Init())
                ToggleSurfAudio();
        }
        settings_.windVelocity = spectrum.windDirection * spectrum.windSpeed;
        if (options_.squall) {
            settings_.dynamicAtmosphere = settings_.dynamicSkyLighting = true;
            settings_.cloudCoverage = .72f;
            settings_.cloudShadowStrength = .68f;
            settings_.rainfall = .62f;
            settings_.surfaceWetness = .86f;
            settings_.aerosolDensity = 1.65f;
            settings_.sun.color = {.83, .91, 1.};
            settings_.sun.direction = {-.7, -.42, .58};
            settings_.fog.density = .006f;
            settings_.fog.color = {.46, .55, .63};
            settings_.environmentPath = AssetPath("LakesideOcean", "coastal_clouds.hdr");
            settings_.environmentRotation = 145;
            settings_.waterReflection = {settings_.environmentPath, 145, .47f, 512};
            settings_.colorGrade.temperatureK = 7400;
        }
        SetLighting(options_.rayTracing);
        const bool supportsDlss = gpu.GetInfo().dlss;
        if (options_.dlss.value_or(false) && !supportsDlss)
            throw std::runtime_error("DLSS was requested but the D3D12 device could not enable it");
        settings_.dlss = options_.dlss.value_or(options_.cinematic &&
                                                settings_.temporalAntialiasing && supportsDlss);
        settings_.dlssQuality =
            settings_.dlss && (options_.dlss ? options_.dlssQuality : options_.showcase);
        settings_.temporalAntialiasing |= settings_.dlss;
        if (!options_.postProcessing) {
            settings_.bloomIntensity = 0;
            settings_.colorGrade = {};
            settings_.vignette = 0;
            settings_.localExposure = 0;
        }
        fogDensity_ = settings_.fog.density;
        ResetOrbit();
        if (IsCapturing())
            for (unsigned tick = 0; tick < options_.tick; ++tick)
                StepOcean(GetFixedUpdateStep());
        start_ = std::chrono::steady_clock::now();
    }

    void OnEvent(Event& event) override {
        Application::OnEvent(event);
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<WindowLostFocusEvent>([&](const WindowLostFocusEvent&) {
            StopLooking();
            return false;
        });
        const bool freeBeachView =
            (options_.view == CameraView::Default || options_.view == CameraView::Breakers);
        if (freeBeachView && !IsScripted()) {
            dispatcher.Dispatch<MouseButtonPressedEvent>([&](const MouseButtonPressedEvent& mouse) {
                if (mouse.GetMouseButton() != static_cast<int32>(LuxMouseButton::Right))
                    return false;
                Input::ConsumeMouseDelta();
                looking_ = GetWindow().SetRelativeMouseMode(true);
                return looking_;
            });
            dispatcher.Dispatch<MouseButtonReleasedEvent>(
                [&](const MouseButtonReleasedEvent& mouse) {
                    if (!looking_ ||
                        mouse.GetMouseButton() != static_cast<int32>(LuxMouseButton::Right))
                        return false;
                    StopLooking();
                    return true;
                });
        }
        dispatcher.Dispatch<KeyPressedEvent>([&](KeyPressedEvent& key) {
            if (key.IsRepeat())
                return false;
            if (IsScripted() && key.GetKeyCode() != static_cast<int>(LuxKey::Escape))
                return false;
            switch (static_cast<LuxKey>(key.GetKeyCode())) {
            case LuxKey::Escape:
                Close();
                break;
            case LuxKey::Space:
                paused_ = !paused_;
                break;
            case LuxKey::F:
                settings_.fog.density = settings_.fog.density > 0 ? 0.f : fogDensity_;
                break;
            case LuxKey::M:
                if (!options_.cinematic)
                    return false;
                options_.seaMist = !options_.seaMist;
                break;
            case LuxKey::Home:
                StopLooking();
                ResetOrbit();
                options_.view = options_.showcase ? CameraView::Breakers : CameraView::Default;
                break;
            case LuxKey::V:
                StopLooking();
                if (options_.view == CameraView::Breakers)
                    options_.view = CameraView::Beacon;
                else if (options_.view == CameraView::Beacon)
                    options_.view = CameraView::Aerial;
                else if (options_.view == CameraView::Aerial)
                    options_.view = CameraView::Default;
                else if (options_.view == CameraView::Default)
                    options_.view = CameraView::Shore;
                else
                    options_.view = CameraView::Breakers;
                break;
            case LuxKey::P:
                if (!beachProbe_)
                    return false;
                return scene_.AddImpulse3D(beachProbe_, {0, 64, 0});
            case LuxKey::N:
                if (!options_.showcase || IsScripted() || !AudioEngine::Init())
                    return false;
                ToggleSurfAudio();
                break;
            case LuxKey::R: {
                SetLighting(!settings_.rayTracing.waterReflections);
                break;
            }
            case LuxKey::C:
                if (!GetGpuDevice().GetInfo().rayTracingCompute)
                    return false;
                settings_.radianceCascades = {settings_.radianceCascades.strength > 0 ? 0.f : .6f,
                                              5};
                break;
            default:
                return false;
            }
            return true;
        });
    }

    void OnUpdate(double dt) override {
        if (!IsScripted() && options_.view == CameraView::Breakers) {
            UpdateBreakersCamera(dt);
        } else if (!IsScripted() && GetWindow().HasFocus() &&
                   options_.view == CameraView::Default) {
            const auto [dx, dy] = Input::ConsumeMouseDelta();
            if (looking_) {
                beachYaw_ = std::remainder(beachYaw_ + dx * .0032, Tau);
                beachPitch_ = std::clamp(beachPitch_ - dy * .0032, -.65, .48);
            }
            const auto key = [](LuxKey code) { return int(Input::IsKeyPressed(code)); };
            const Vec3 forward{std::sin(beachYaw_), 0, -std::cos(beachYaw_)};
            const Vec3 side{-forward.z, 0, forward.x};
            const Vec3 walking = forward * (key(LuxKey::W) - key(LuxKey::S)) +
                                 side * (key(LuxKey::D) - key(LuxKey::A));
            beachEye_ += walking * (3.6 * dt / std::max(1., std::sqrt(walking.Dot(walking))));
            beachEye_.x = std::clamp(beachEye_.x, -24., .5);
            beachEye_.z = std::clamp(beachEye_.z, -34., 23.);
            const double height =
                (options_.showcase ? 2.15 : 1.68) +
                std::max(CoastalSeaLevel, Northlight::Bed(beachEye_.x, beachEye_.z));
            beachEye_.y = std::lerp(beachEye_.y, height, 1 - std::exp(-6 * dt));
        }
        if (!paused_ && !options_.benchmark && !IsCapturing())
            StepOcean(dt);
    }

    void UpdateBreakersCamera(double dt) {
        previousBreakersEye_ = breakersEye_;
        if (!GetWindow().HasFocus())
            return;
        if (looking_) {
            const auto [dx, dy] = Input::ConsumeMouseDelta();
            breakersYaw_ = std::remainder(breakersYaw_ + dx * .0032, Tau);
            breakersPitch_ = std::clamp(breakersPitch_ - dy * .0032, -1.45, 1.45);
        }
        const auto key = [](LuxKey code) { return int(Input::IsKeyPressed(code)); };
        const Vec3 forward{std::sin(breakersYaw_), 0, -std::cos(breakersYaw_)};
        const Vec3 side{-forward.z, 0, forward.x};
        const Vec3 movement = forward * (key(LuxKey::W) - key(LuxKey::S)) +
                              side * (key(LuxKey::D) - key(LuxKey::A)) +
                              Vec3{0, double(key(LuxKey::E) - key(LuxKey::Q)), 0};
        const bool slow = key(LuxKey::LeftCtrl) || key(LuxKey::RightCtrl);
        const bool fast = key(LuxKey::LeftShift) || key(LuxKey::RightShift);
        const double speed = slow ? 1.2 : fast ? 12. : 4.5;
        breakersEye_ += movement * (speed * dt / std::max(1., std::sqrt(movement.Dot(movement))));
        breakersEye_.y = std::clamp(
            breakersEye_.y,
            std::max(Northlight::Bed(breakersEye_.x, breakersEye_.z), CoastalSeaLevel) + .18, 60.);
    }

    bool IsScripted() const {
        return options_.benchmark || options_.smoke || IsCapturing();
    }

    void StepOcean(double dt) {
        time_ += dt;
        if (time_ - waveSampleTime_ >= 1.0 / 30.0 - 1e-8) {
            const auto start = std::chrono::steady_clock::now();
            if (!ocean_.Update(static_cast<float>(time_)))
                throw std::runtime_error("Could not sample the animated ocean");
            if (options_.benchmark)
                benchmarkFftMs_ = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - start)
                                      .count();
            waveSampleTime_ = time_;
        }
        const OceanBuoyancySettings buoyancy{.radius = BuoyRadius, .drag = 5.5};
        for (auto entity : scene_.GetEntities()) {
            const auto& position = entity.GetComponent<TransformComponent>().position;
            const auto& body = entity.GetComponent<Rigidbody3DComponent>();
            if (body.type != BodyType::Dynamic)
                continue;
            auto sample = OceanSurface(position);
            if (!sample)
                continue;
            sample->velocity.y = std::clamp(sample->velocity.y, -2.4, 2.4);
            auto impulse =
                OceanBuoyancyImpulse(*sample, position.y, body.velocity, body.mass, dt, buoyancy);
            const double liftBudget = body.mass * std::max(0., 2.7 - body.velocity.y + 9.81 * dt);
            impulse.y = std::min(impulse.y, liftBudget);
            if (!scene_.AddImpulse3D(entity.GetId(), impulse))
                throw std::runtime_error("Could not apply buoyancy");
        }
        scene_.OnUpdate(dt);
        if (beachProbe_) {
            for (auto entity : scene_.GetEntities()) {
                if (entity.GetId() != beachProbe_)
                    continue;
                const auto& position = entity.GetComponent<TransformComponent>().position;
                const auto& body = entity.GetComponent<Rigidbody3DComponent>();
                const auto surface = OceanSurface(position);
                const auto sample = surface ? std::optional{LakesideOcean::CoastalWaveBodySample{
                                                  position, body.velocity, *surface}}
                                            : std::nullopt;
                if (const auto impact = beachContact_.Update(sample, BuoyRadius, dt)) {
                    if (beachImpacts_++ == 0) {
                        firstBeachImpact_ = time_ - dt + impact->timeOffset;
                        firstBeachImpactSpeed_ = impact->speed;
                    }
                    const unsigned drops = 2 + static_cast<unsigned>(impact->strength * 8);
                    for (unsigned i = 0; i < drops; ++i) {
                        const double angle = Tau * (i + SurfRandom()) / drops;
                        const Vec3 radial{std::cos(angle), 0, std::sin(angle)};
                        auto& drop = surfDrops_[nextDrop_++ % surfDrops_.size()];
                        drop = {impact->position + impact->normal * .06 + radial * .14,
                                impact->normal * (.8 + .42 * impact->speed) +
                                    radial * (.4 + 1.5 * impact->strength * SurfRandom()),
                                0,
                                .54 + .32 * SurfRandom(),
                                .045 + .09 * SurfRandom(),
                                .76};
                    }
                    auto& foam = foamPatches_[nextFoam_++ % foamPatches_.size()];
                    foam = {impact->position,
                            {-.25, 0, .13},
                            0,
                            1.6,
                            .21 + .46 * impact->strength,
                            Tau * SurfRandom(),
                            .5 + .4 * impact->strength};
                }
                break;
            }
        }
        StepSurfEffects(dt);
    }

    OceanSample BreakerAtSurface(Vec3 point) const {
        const float height = coastalBreakerHeight_;
        if (height <= 0 || point.x < -14 - 1.1 * height || point.x > 16 || std::abs(point.z) >= 31)
            return {};
        double left = point.x;
        double right = point.x + 1.1 * height;
        const auto residual = [&](double x) {
            return x + SampleCoastalSpillingBreakerHorizontal({x, point.z}, time_, height) -
                   point.x;
        };
        if (std::abs(residual(left)) < 1e-5)
            return SampleCoastalSpillingBreaker({left, point.z}, time_, height);
        for (int step = 0; step < 10; ++step) {
            const double middle = (left + right) * .5;
            if (residual(middle) < 0)
                left = middle;
            else
                right = middle;
        }
        return SampleCoastalSpillingBreaker({(left + right) * .5, point.z}, time_, height);
    }

    std::optional<OceanSample> OceanSurface(Vec3 point) const {
        const auto breaker = BreakerAtSurface(point);
        auto wave = ocean_.SampleAtSurface(
            {point.x - breaker.displacement.x + HalfPatch, point.z + HalfPatch});
        if (wave) {
            wave->displacement.y += wave->velocity.y * (time_ - waveSampleTime_);
            wave->displacement.y += CoastalSeaLevel;
            wave->displacement += breaker.displacement;
            wave->velocity += breaker.velocity;
            wave->normal = (wave->normal + breaker.normal - Vec3{0, 1, 0}).Normalized();
            wave->foam = std::max(wave->foam, breaker.foam);
            if (wave->displacement.y <= Northlight::Bed(point.x, point.z))
                return std::nullopt;
        }
        return wave;
    }

    static void MakeSurfTexture(GpuDevice& gpu, GpuTexture& texture, bool surfaceFoam) {
        constexpr uint32 size = 128;
        const uint32 width = surfaceFoam ? size : 2 * size;
        const auto bubbles = surfaceFoam ? MakeBubbleCoverage(size) : std::vector<uint8>{};
        std::vector<uint8> pixels(size * width * 4);
        for (uint32 y = 0; y < size; ++y)
            for (uint32 x = 0; x < width; ++x) {
                const double u = (2. * (x % size) + 1) / size - 1, v = (2. * y + 1) / size - 1;
                const double body = WaterTextureNoise(u, v, 8, 8, 7091);
                const double flecks = WaterTextureNoise(u + v, v - u, 32, 32, 3157);
                const size_t i = (size_t(y) * width + x) * 4;
                const bool mist = x >= size;
                const double edge = std::max(0., 1 - u * u - v * v);
                double grains = .45 + .55 * std::clamp(body + .3 * flecks, 0., 1.);
                if (surfaceFoam)
                    grains = bubbles[i / 4] / 255. * (.62 + .38 * body);
                else if (mist)
                    grains = std::clamp((body - .26) * 1.55 + .18 * flecks, 0., 1.) *
                             std::clamp((flecks - .16) * 1.7, 0., 1.);
                pixels[i] = pixels[i + 1] = pixels[i + 2] = 255;
                pixels[i + 3] =
                    static_cast<uint8>(255 * edge * (mist ? std::sqrt(edge) : edge) * grains);
            }
        if (!texture.Initialize(&gpu, width, size, pixels.data(), TextureFilter::Linear,
                                TextureColorSpace::Linear, {.mipmaps = true}))
            throw std::runtime_error("Could not create the surf effects texture");
    }

    void MakeSurfEffects(GpuDevice& gpu) {
        MakeSurfTexture(gpu, sprayTexture_, false);
        MakeSurfTexture(gpu, surfaceFoamTexture_, true);
        std::vector<uint32> indices;
        const auto upload = [&](FrameBufferedMesh& mesh, std::span<const Vertex3D> vertices) {
            indices.clear();
            for (uint32 i = 0; i < vertices.size(); i += 4)
                indices.insert(indices.end(), {i, i + 1, i + 2, i + 2, i + 1, i + 3});
            return mesh.Initialize(gpu, vertices, indices);
        };
        if (!upload(spray_, sprayVertices_) || !upload(surfaceFoam_, surfaceFoamVertices_))
            throw std::runtime_error("Could not upload the surf effects meshes");
    }

    double SurfRandom() {
        surfSeed_ ^= surfSeed_ << 13u;
        surfSeed_ ^= surfSeed_ >> 17u;
        surfSeed_ ^= surfSeed_ << 5u;
        return (surfSeed_ >> 8u) / 16777216.;
    }

    std::optional<Vec3> FindBreakerTip(double z) const {
        const float height = coastalBreakerHeight_;
        const auto x = CoastalSpillingCrestX(z, time_, height);
        if (!x)
            return std::nullopt;
        const auto crest = SampleCoastalSpillingBreaker({*x, z}, time_, height);
        const auto wave = ocean_.SampleAtSurface({*x + HalfPatch, z + HalfPatch});
        if (!wave)
            return std::nullopt;
        const double surface = CoastalSeaLevel + crest.displacement.y + wave->displacement.y +
                               wave->velocity.y * (time_ - waveSampleTime_);
        return Vec3{*x + crest.displacement.x, surface, z};
    }

    void EmitBeachSpill(double dt) {
        for (size_t site = 0; site < breakerSites_.size(); ++site) {
            auto& emitter = breakerSites_[site];
            const double z = -23.5 + site * 2.12 + .38 * std::sin(3.73 * site);
            const auto tip = FindBreakerTip(z);
            if (!tip || tip->y <= Northlight::Bed(tip->x, tip->z) + .05) {
                emitter.tipHeight.reset();
                continue;
            }
            const double fall = emitter.tipHeight
                                    ? std::clamp((*emitter.tipHeight - tip->y) / (1.3 * dt), 0., 1.)
                                    : 0.;
            emitter.tipHeight = tip->y;
            const double gust = .53 + .28 * std::sin(z * .65 + time_ * 3.9) +
                                .19 * std::sin(z * 1.39 - time_ * 6.1);
            const double broken = std::clamp((.23 + .77 * fall) * gust, 0., 1.);
            emitter.impact = std::max(emitter.impact * std::exp(-5.1 * dt), broken);
            emitter.foam += dt * (4.1 + 3.7 * fall);
            emitter.splash +=
                dt * (options_.cinematic ? 9.0 + 106.0 * emitter.impact : 1.2 + 6.2 * fall);
            while (emitter.foam >= 1) {
                emitter.foam -= 1;
                const Vec3 position =
                    *tip + Vec3{.08 + .36 * SurfRandom(), 0, 1.75 * (SurfRandom() - .5)};
                auto& patch = foamPatches_[nextFoam_++ % foamPatches_.size()];
                patch = {position,
                         {-.52 - .28 * SurfRandom(), 0, .52 * (SurfRandom() - .5)},
                         0,
                         1.8 + 1.35 * SurfRandom(),
                         .48 + .75 * SurfRandom(),
                         .94 * (SurfRandom() - .5),
                         .47 + .27 * SurfRandom()};
            }
            while (emitter.splash >= 1) {
                emitter.splash -= 1;
                if (options_.cinematic)
                    SpawnBeachSpray(*tip, emitter.impact);
                else
                    SpawnSurfDrop(*tip, fall > .72);
            }
        }
    }

    void SpawnBeachSpray(Vec3 crest, double impact) {
        const bool mist = SurfRandom() < .25 + .15 * impact;
        const double size = SurfRandom();
        const double gust = .80 + 1.23 * SurfRandom();
        auto& drop = surfDrops_[nextDrop_++ % surfDrops_.size()];
        drop = {crest + Vec3{-.03 - .28 * SurfRandom(), .025 + .18 * SurfRandom(),
                             1.24 * (SurfRandom() - .5)},
                {-.77 - (mist ? 1.6 : 2.8) * SurfRandom() - .76 * impact,
                 mist ? .60 + 1.6 * size + 1.53 * impact : 1.04 + 1.9 * size + 2.38 * impact,
                 gust + 1.75 * (SurfRandom() - .5)},
                0,
                mist ? .46 + .53 * SurfRandom() : .34 + .39 * SurfRandom(),
                mist ? .55 + 1.06 * size
                     : (.026 + .16 * size * size) * (options_.showcase ? .42 : 1.),
                mist ? .18 + .38 * (size + impact) : .68 + .31 * size,
                mist};
    }

    void SpawnSurfDrop(Vec3 source, bool splash) {
        const double size = SurfRandom();
        const bool plume = splash && size > .70;
        const double lift = .48;
        auto& drop = surfDrops_[nextDrop_++ % surfDrops_.size()];
        drop = {source + Vec3{-.16 - (splash ? .50 : .18) * SurfRandom(),
                              .07 + (plume ? .28 : .12) * SurfRandom(),
                              (splash ? 1.52 : .88) * (SurfRandom() - .5)},
                {-.62 - (splash ? 3.4 : 1.55) * SurfRandom(),
                 lift * (splash ? 1.85 + 4.15 * SurfRandom() : -.55 + 1.3 * SurfRandom()),
                 (splash ? 2.65 : 1.25) * (SurfRandom() - .5)},
                0,
                .63 + .55 * SurfRandom(),
                plume ? .30 + .37 * SurfRandom() : .035 + size * size * (splash ? .24 : .13),
                .48 + .5 * SurfRandom()};
    }

    void StepSurfEffects(double dt) {
        for (auto& patch : foamPatches_) {
            if (patch.age >= patch.lifetime)
                continue;
            patch.age += dt;
            patch.position += patch.velocity * dt;
            patch.velocity = patch.velocity * std::exp(-.82 * dt);
            const double backwash = std::clamp(patch.age * 1.5 - .28, 0., 1.);
            patch.velocity.x += dt * .77 * backwash;
        }
        for (auto& drop : surfDrops_) {
            if (drop.age >= drop.lifetime)
                continue;
            drop.age += dt;
            if (drop.mist) {
                drop.velocity.y = std::max(-.27, drop.velocity.y - 1.9 * dt);
                drop.position += drop.velocity * dt;
                continue;
            }
            drop.velocity.y -= 9.81 * dt;
            drop.position += drop.velocity * dt;
            if (drop.velocity.y < 0 &&
                drop.position.y < Northlight::Bed(drop.position.x, drop.position.z)) {
                drop.age = drop.lifetime;
                continue;
            }
            if (drop.velocity.y >= 0 ||
                drop.position.y > CoastalSeaLevel + coastalBreakerHeight_ * 1.6)
                continue;
            const auto surface = OceanSurface(drop.position);
            if (!surface || drop.position.y > surface->displacement.y)
                continue;

            auto& patch = foamPatches_[nextFoam_++ % foamPatches_.size()];
            const Vec3 contact{drop.position.x, surface->displacement.y, drop.position.z};
            const Vec3 drift{
                std::clamp(drop.velocity.x * .22 + surface->velocity.x * .28, -2.1, 2.1), 0,
                std::clamp(drop.velocity.z * .22 + surface->velocity.z * .28, -2.1, 2.1)};
            patch = {contact,
                     drift,
                     0,
                     1.65 + 1.7 * SurfRandom(),
                     .135 + .28 * SurfRandom(),
                     Tau * SurfRandom(),
                     drop.opacity};
            drop.age = drop.lifetime;
        }
        sprayStep_ += dt;
        if (sprayStep_ >= 1. / 30. - 1e-8) {
            EmitBeachSpill(sprayStep_);
            sprayStep_ = 0.;
        }
    }

    unsigned SubmitSeaMist() {
        struct Cloud {
            double weight = 0;
            Vec3 position{}, secondMoment{};
        };

        std::array<Cloud, 8> clouds{};
        for (const auto& drop : surfDrops_) {
            if (!drop.mist || drop.age >= drop.lifetime)
                continue;
            const double age = drop.age / drop.lifetime;
            const double radius = drop.radius * (1 + age * 1.64);
            const double area =
                drop.opacity * std::min(1., drop.age * 12.) * (1 - age) * radius * radius;
            const auto p = drop.position;
            const double band = std::clamp((p.z + 25.) / 7., 0., 7.);
            const auto first = static_cast<size_t>(band);
            const double fraction = band - first;
            const auto deposit = [&](size_t index, double weight) {
                auto& cloud = clouds[index];
                cloud.weight += weight;
                cloud.position += p * weight;
                const double variance = radius * radius * .16;
                cloud.secondMoment +=
                    Vec3{p.x * p.x + variance, p.y * p.y + variance, p.z * p.z + variance} * weight;
            };
            deposit(first, area * (1 - fraction));
            if (fraction > 0)
                deposit(first + 1, area * fraction);
        }
        unsigned submitted = 0;
        for (const auto& cloud : clouds) {
            if (cloud.weight < .001)
                continue;
            const auto center = cloud.position * (1. / cloud.weight);
            const auto moment = cloud.secondMoment * (1. / cloud.weight);
            const Vec3 radii{2.4 * std::sqrt(std::max(.09, moment.x - center.x * center.x)),
                             2.4 * std::sqrt(std::max(.06, moment.y - center.y * center.y)),
                             2.4 * std::sqrt(std::max(.16, moment.z - center.z * center.z))};
            const auto extinction =
                std::min(.23, .19 * cloud.weight / (radii.x * radii.y * radii.z)) *
                (options_.showcase ? .42 : 1.);
            if (renderer_.DrawFogVolume({{center.x, center.y, center.z},
                                         1.f,
                                         static_cast<float>(extinction),
                                         radii,
                                         std::array{.96, .98, 1.}}))
                ++submitted;
        }
        return submitted;
    }

    void DrawSurfEffects(const PerspectiveCamera& camera, double renderTime) {
        const auto tick =
            std::floor(renderTime * (options_.cinematic && !options_.showcase ? 60 : 30) + 1e-6);
        const auto face = (camera.GetPosition() - camera.GetTarget()).Normalized();
        if (tick != sprayTick_ ||
            ((paused_ || !options_.showcase) && face.Dot(sprayFacing_) < .999)) {
            const auto& view = camera.GetViewMatrix().elements;
            const Vec3 right{view[0], view[4], view[8]};
            const Vec3 up{view[1], view[5], view[9]};
            constexpr std::array<Vec2, 4> corners{{{0, 0}, {0, 1}, {1, 0}, {1, 1}}};
            for (size_t i = 0; i < surfDrops_.size(); ++i) {
                const auto& drop = surfDrops_[i];
                const bool alive = drop.age < drop.lifetime;
                const double amount = alive ? drop.age / drop.lifetime : 1;
                const double scale = drop.radius * (1 + amount * (drop.mist ? 1.64 : .7));
                const double fadeIn = std::min(1., drop.age * (drop.mist ? 12. : 37.));
                double nearFade = 1.;
                if (options_.cinematic) {
                    const double depth = (camera.GetPosition() - drop.position).Dot(face);
                    nearFade = std::clamp((depth - .35) / (drop.mist ? 2.0 : .62), 0., 1.);
                    if (options_.showcase && !drop.mist)
                        nearFade *= std::clamp((depth - 1.) / 2., 0., 1.);
                }
                const double spriteFraction = drop.mist && options_.cinematic ? .52 : 1.;
                const float alpha = static_cast<float>(drop.opacity * fadeIn * (1 - amount) *
                                                       nearFade * spriteFraction);
                for (size_t c = 0; c < corners.size(); ++c) {
                    const auto uv = corners[c];
                    const auto p = alive ? drop.position + right * (scale * (uv.x - .5)) +
                                               up * ((drop.mist ? .88 : 1.5) * scale * (uv.y - .5))
                                         : Vec3{};
                    const Vec2 atlasUv{(drop.mist ? .5 : 0.) + (1. + 126. * uv.x) / 256., uv.y};
                    sprayVertices_[i * 4 + c] = {p, face, atlasUv, {.94f, .97f, 1, alpha}};
                }
            }
            for (size_t i = 0; i < foamPatches_.size(); ++i) {
                const auto& patch = foamPatches_[i];
                const bool alive = patch.age < patch.lifetime;
                const double amount = alive ? patch.age / patch.lifetime : 1;
                const auto wave = alive ? OceanSurface(patch.position) : std::nullopt;
                const Vec3 normal = wave ? wave->normal : Vec3{0, 1, 0};
                const double layFlat = std::clamp((normal.y - .25) * 2.2, 0., 1.);
                const double alpha =
                    .54 * patch.opacity * (1 - amount) * std::min(patch.age * 15, 1.) * layFlat;
                const double size = patch.radius * (.75 + 1.35 * amount);
                const Vec3 along{std::cos(patch.angle), 0, std::sin(patch.angle)};
                const Vec3 across{-along.z, 0, along.x};
                for (size_t c = 0; c < corners.size(); ++c) {
                    const auto uv = corners[c];
                    const Vec3 offset =
                        along * (size * (uv.x - .5)) + across * (size * .62 * (uv.y - .5));
                    auto p = alive ? patch.position + offset : Vec3{};
                    if (wave)
                        p.y = wave->displacement.y + .016 -
                              offset.Dot(normal) / std::max(.48, normal.y);
                    const double wet =
                        wave ? std::clamp((p.y - Northlight::Bed(p.x, p.z) - .014) / .07, 0., 1.)
                             : 0.;
                    surfaceFoamVertices_[i * 4 + c] = {
                        p, normal, uv, {.83f, .90f, .96f, static_cast<float>(alpha * wet)}};
                }
            }
            if (spray_.Stage(sprayVertices_) && surfaceFoam_.Stage(surfaceFoamVertices_)) {
                spray_.Publish();
                surfaceFoam_.Publish();
                sprayTick_ = tick;
                sprayFacing_ = face;
            } else if (!GetGpuDevice().IsReady()) {
                throw std::runtime_error("Could not update the surf effects");
            }
        }
        Material3D mist;
        mist.alphaMode = MaterialAlphaMode::Blend;
        mist.roughness = 1;
        renderer_.DrawMeshWithTextures(surfaceFoam_.Current(), Mat4::Identity(), mist,
                                       {.baseColor = &surfaceFoamTexture_});
        Material3D spray = mist;
        if (options_.cinematic)
            spray.emissive = {.19, .23, .27};
        renderer_.DrawMeshWithTextures(spray_.Current(), Mat4::Identity(), spray,
                                       {.baseColor = &sprayTexture_});
    }

    Vec3 BuoySignalColor(uint32 entity) const {
        return entity == beachProbe_ ? Vec3{1, .48, .12} : Vec3{.22, .85, .64};
    }

    void OnRender(float) override {
        auto& gpu = GetGpuDevice();
        if (options_.benchmark)
            benchmarkRenderBegin_ = SDL_GetTicksNS();
        if (options_.benchmark && benchmarkFrames_) {
            benchmarkFftMs_ = 0;
            const auto start = std::chrono::steady_clock::now();
            StepOcean(GetFixedUpdateStep());
            benchmarkSimulationMs_ =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count();
        }
        const double blend = IsScripted() || paused_ ? 1. : GetRenderInterpolationAlpha();
        const double renderTime = std::max(0., time_ - (1 - blend) * GetFixedUpdateStep());
        settings_.weatherTime = renderTime;
        const auto beforeOcean = gpu.GetFrameStats().computeDispatches;
        if (!water_.UpdateOcean(static_cast<float>(renderTime)))
            throw std::runtime_error("GPU FFT dispatch failed: " + gpu.GetLastError());
        if (gpu.GetFrameStats().computeDispatches == beforeOcean + 3)
            ++waveUpdates_;
        uint32 width = 0, height = 0;
        GetWindow().GetFramebufferSize(width, height);
        if (options_.benchmark) {
            if (!benchmarkWidth_ && width && height) {
                benchmarkWidth_ = width;
                benchmarkHeight_ = height;
            } else if (width && height &&
                       (width != benchmarkWidth_ || height != benchmarkHeight_)) {
                throw std::runtime_error("Framebuffer size changed during the benchmark");
            }
        }
        const double sceneFov = options_.cinematic ? 51 : 58;
        const double fov = options_.view == CameraView::Aerial     ? 47
                           : options_.view == CameraView::Breakers ? 43
                                                                   : sceneFov;
        PerspectiveCamera camera(ToRadians(fov), double(std::max(1u, width)) / std::max(1u, height),
                                 .08, CoastHorizon);
        camera.SetHistoryId(1 + static_cast<uint64>(options_.view));
        if (options_.view == CameraView::Beacon) {
            const double a = .47 + .48 * std::sin(renderTime * .12);
            const Vec3 offset{43 * std::sin(a), 7 + 2.1 * std::sin(.19 * renderTime),
                              43 * std::cos(a)};
            camera.SetPosition(Northlight::Tower + offset);
            camera.SetTarget(Northlight::Tower + Vec3{6, 1.4, -3});
        } else if (options_.view == CameraView::Aerial) {
            constexpr double z = 12;
            const double x = Northlight::Shoreline(z) + 1.4;
            camera.SetUp({0, 0, 1});
            camera.SetPosition({x, 37, z});
            camera.SetTarget({x, CoastalSeaLevel, z});
        } else if (options_.view == CameraView::Breakers) {
            const bool scripted = IsScripted();
            Vec3 eye = scripted ? (options_.shallowInspection ? ShallowsEye : BreakersEye)
                                : previousBreakersEye_ + (breakersEye_ - previousBreakersEye_) *
                                                             GetRenderInterpolationAlpha();
            if (options_.benchmark && !options_.shallowInspection)
                eye += Vec3{1.2 * std::sin(.55 * time_), .22 * std::sin(.38 * time_),
                            3 * (std::cos(.35 * time_) - 1)};
            if (const auto surface = OceanSurface(eye))
                eye.y = std::max(eye.y, surface->displacement.y + (scripted ? .38 : .18));
            camera.SetPosition(eye);
            const double cosPitch = std::cos(breakersPitch_);
            camera.SetTarget(
                scripted ? (options_.shallowInspection ? ShallowsTarget : BreakersTarget)
                         : eye + Vec3{std::sin(breakersYaw_) * cosPitch, std::sin(breakersPitch_),
                                      -std::cos(breakersYaw_) * cosPitch});
        } else if (options_.view == CameraView::Shore) {
            camera.SetPosition({-9.15, 2.1, 9.5});
            camera.SetTarget({11, 1.4, -28});
        } else if (options_.view == CameraView::Waterline) {
            Vec3 eye = options_.cinematic ? Vec3{-12.2, 1.36, 10.1} : Vec3{-7.2, .79, 5.0};
            if (const auto surface = OceanSurface(eye))
                eye.y = std::max(eye.y, surface->displacement.y + .24);
            camera.SetPosition(eye);
            camera.SetTarget(options_.cinematic ? Vec3{11, eye.y - .34, -21}
                                                : Vec3{18, eye.y - .23, -18});
        } else {
            camera.SetPosition(beachEye_);
            const double yaw = beachYaw_ + (options_.benchmark ? .07 * std::sin(time_) : 0);
            camera.SetTarget(beachEye_ + Vec3{std::sin(yaw) * std::cos(beachPitch_),
                                              std::sin(beachPitch_),
                                              -std::cos(yaw) * std::cos(beachPitch_)});
        }
        if (!gpu.Clear(.22f, .31f, .40f, 1))
            throw std::runtime_error("Could not clear the coastal frame: " + gpu.GetLastError());
        const CoastalWaterFrame coastalWater{static_cast<float>(std::fmod(renderTime, 256.)),
                                             coastalBreakerHeight_, 1.f};
        const auto entities = scene_.GetEntities();
        std::array<PointLight, 4> signals{};
        size_t signalCount = 0;
        signals[signalCount++] = Northlight::Beacon(renderTime);
        if (options_.showcase)
            for (auto entity : entities) {
                if (entity.GetComponent<Rigidbody3DComponent>().type != BodyType::Dynamic ||
                    signalCount == signals.size())
                    continue;
                const auto& p = entity.GetComponent<TransformComponent>().position;
                const auto wave = OceanSurface(p);
                const Vec3 up = wave ? wave->normal.Normalized() : Vec3{0, 1, 0};
                signals[signalCount++] = {p + up * .47, BuoySignalColor(entity.GetId()), 6.5f, 6.f};
            }
        renderer_.BeginScene(camera,
                             SceneRenderView(settings_, options_.cinematic ? .96f : .9f,
                                             std::span(signals).first(signalCount), coastalWater));
        mistVolumes_ = options_.cinematic && options_.seaMist && settings_.fog.density > 0
                           ? SubmitSeaMist()
                           : 0;
        const auto shoreStart = options_.benchmark ? SDL_GetTicksNS() : 0;
        cape_.Draw(renderer_, renderTime);
        if (options_.benchmark)
            benchmarkShoreMs_ = double(SDL_GetTicksNS() - shoreStart) / 1e6;
        for (auto entity : entities) {
            if (entity.GetComponent<Rigidbody3DComponent>().type != BodyType::Dynamic)
                continue;
            const auto& p = entity.GetComponent<TransformComponent>().position;
            const auto wave = OceanSurface(p);
            cape_.DrawBuoy(renderer_, p, wave ? wave->normal : Vec3{0, 1, 0},
                           BuoySignalColor(entity.GetId()));
        }
        auto water = WaterSurface::MakeMaterial();
        Vec3 waterCenter;
        const auto snap = [](double value) { return std::floor(value / Patch + .5) * Patch; };
        waterCenter = {snap(camera.GetPosition().x), CoastalSeaLevel, snap(camera.GetPosition().z)};
        water.albedoColor = {.035f, .365f, .345f, .93f};
        water.water->absorption = {.53f, .101f, .088f};
        water.roughness = .085f;
        water.normalScale = .29f;
        water.specularAntialiasing = true;
        if (options_.cinematic) {
            water.albedoColor = {.026f, .214f, .289f, .95f};
            water.water->absorption = {.48, .103, .087};
            water.roughness = .077f;
            water.normalScale = .36f;
        }
        if (options_.showcase) {
            water.albedoColor = {.015f, .30f, .37f, .94f};
            water.water->absorption = {.61, .132, .087};
            water.roughness = .09f;
            water.normalScale = .47f;
        }
        auto distant = water;
        distant.roughness = .10f;
        renderer_.DrawMesh(horizon_, Mat4::Translate(waterCenter), distant);
        water.doubleSided = true;
        for (int row = FirstWaterRow; row <= LastCoastalWaterRow; ++row)
            for (int column = -1; column <= 1; ++column)
                renderer_.DrawMeshWithTextures(
                    water_, Mat4::Translate(waterCenter + Vec3{column * Patch, 0, row * Patch}),
                    water, {.normal = &capillary_});
        DrawSurfEffects(camera, renderTime);
        const auto sceneSubmitStart = options_.benchmark ? SDL_GetTicksNS() : 0;
        renderer_.EndScene();
        if (options_.benchmark) {
            benchmarkRenderEnd_ = SDL_GetTicksNS();
            benchmarkSceneSubmitMs_ = double(benchmarkRenderEnd_ - sceneSubmitStart) / 1e6;
        }
        const auto stats = gpu.GetFrameStats();
        if (IsCapturing() && SceneReady(stats)) {
            const unsigned stableFrames = options_.cinematic ? 24 : 10;
            if (settings_.temporalAntialiasing && beachStableFrames_ < stableFrames &&
                ((!stats.temporalHistoryPasses && !stats.dlssPasses) ||
                 ++beachStableFrames_ < stableFrames))
                return;
            if (!gpu.RequestFrameCapture())
                throw std::runtime_error("Could not request a coastal capture");
            captureRequested_ = true;
        }
    }

    bool SceneReady(const GpuFrameStats& stats) const {
        return stats.waterReflectionPasses == 1 && renderer_.IsEnvironmentReady() &&
               (!options_.cinematic || renderer_.IsWaterReflectionReady()) &&
               !renderer_.HasPendingMaterialTextures();
    }

    void OnFramePresented() override {
        const uint64 now = SDL_GetTicksNS();
        if (!IsScripted()) {
            PaceFrame(now);
            return;
        }
        if (options_.benchmark && !frames_ && !benchmarkFrames_) {
            const auto firstFrame = std::chrono::steady_clock::now();
            std::cout << "first_present_ms="
                      << std::chrono::duration<double, std::milli>(firstFrame - start_).count()
                      << '\n';
            start_ = firstFrame;
        }
        auto& gpu = GetGpuDevice();
        const auto stats = gpu.GetFrameStats();
        const bool ready = SceneReady(stats);
        if (options_.benchmark && ready) {
            RecordBenchmark(stats, now);
            PaceFrame(now);
            return;
        }
        ++frames_;
        const bool smokeReady =
            options_.smoke && frames_ >= 5 && waveUpdates_ >= 2 && ready && beachImpacts_ > 0;
        if (captureRequested_ || smokeReady) {
            if (stats.volumetricFogPasses != 1 || gpu.GetCounters().validationErrors)
                throw std::runtime_error("Northlight frame did not render the expected passes");
            if (stats.rayTracedPasses != unsigned(options_.rayTracing && gpu.GetInfo().rayTracing))
                throw std::runtime_error(
                    "Northlight water ray tracing did not match the requested mode");
            if (!renderer_.GetLastAssetError().empty())
                throw std::runtime_error("Northlight asset error: " +
                                         renderer_.GetLastAssetError());
            if (settings_.dlss && !stats.dlssPasses)
                throw std::runtime_error("DLSS was requested but did not render this frame");
            if (!settings_.dlss && stats.dlssPasses)
                throw std::runtime_error("The native showcase rendered a DLSS pass");
            if (captureRequested_) {
                if (!options_.sequence.empty()) {
                    char filename[24];
                    std::snprintf(filename, sizeof(filename), "%04u.ppm", sequenceFrame_);
                    LuxSamples::WritePpmCapture(gpu, options_.sequence / filename);
                    captureRequested_ = false;
                    if (++sequenceFrame_ < options_.sequenceLength) {
                        StepOcean(1.0 / 60.0);
                        return;
                    }
                } else {
                    LuxSamples::WritePpmCapture(gpu, options_.capture);
                }
                std::cout << gpu.GetInfo().deviceName << " | Northlight tick " << options_.tick
                          << " | virtual shadow pages " << stats.virtualShadowPages
                          << " | ray-traced passes " << stats.rayTracedPasses << " | AS builds "
                          << stats.accelerationStructureBuilds << " | temporal resolve "
                          << stats.temporalResolvePasses << " history "
                          << stats.temporalHistoryPasses << " | DLSS passes " << stats.dlssPasses
                          << " | DLSS render size " << stats.dlssRenderWidth << 'x'
                          << stats.dlssRenderHeight << " | water history "
                          << stats.waterTemporalHistoryPasses << " | beach 1"
                          << " | cinematic " << options_.cinematic << " | post "
                          << options_.postProcessing << " | mist volumes " << mistVolumes_
                          << " | foam half-life "
                          << options_.foamHalfLife.value_or(options_.cinematic ? 1.35 : 0.)
                          << " | wave impacts " << beachImpacts_;
                if (options_.showcase)
                    std::cout << " | showcase 1 | fog passes " << stats.volumetricFogPasses
                              << " | draw calls " << stats.drawCalls << " | ReSTIR "
                              << stats.restirPasses << " history " << stats.temporalRestirPasses
                              << " | denoiser " << stats.rayDenoiserPasses << " | GI "
                              << stats.rayDiffuseResolvePasses << " GI history "
                              << stats.rayDiffuseHistoryPasses << " | cascades "
                              << stats.radianceCascadePasses << " | ray fog "
                              << stats.rayVolumetricFogPasses << " | water motion "
                              << stats.waterMotionDraws << " | squall " << options_.squall;
                std::cout << '\n';
            } else {
                std::cout << gpu.GetInfo().deviceName << " | beach smoke | wave impacts "
                          << beachImpacts_ << " | ray-traced passes " << stats.rayTracedPasses
                          << " | first impact s " << firstBeachImpact_ << " | relative impact m/s "
                          << firstBeachImpactSpeed_ << " | collision height error m "
                          << beachColliderError_ << " | validation errors "
                          << gpu.GetCounters().validationErrors << '\n';
            }
            runFinished_ = true;
            Close();
        } else if (std::chrono::steady_clock::now() - start_ >
                   std::chrono::seconds(options_.cinematic ? 80 : 20)) {
            throw std::runtime_error(
                "Northlight validation timed out after " + std::to_string(frames_) +
                " frames and " + std::to_string(waveUpdates_) + " FFT updates (environment " +
                (renderer_.IsEnvironmentReady() ? "ready" : "pending") +
                ", reflection environment " +
                (renderer_.IsWaterReflectionReady() ? "ready" : "pending") + ", materials " +
                (renderer_.HasPendingMaterialTextures() ? "pending" : "ready") +
                ", water reflection passes " + std::to_string(stats.waterReflectionPasses) +
                ", TAA history " + std::to_string(stats.temporalHistoryPasses) + ", DLSS passes " +
                std::to_string(stats.dlssPasses) + ", dispatches " +
                std::to_string(stats.computeDispatches) + ", ray passes " +
                std::to_string(stats.rayTracedPasses) + "): " + renderer_.GetLastAssetError());
        }
    }

    void RecordBenchmark(const GpuFrameStats& stats, uint64 presented) {
        constexpr unsigned WarmupFrames = 120, Samples = 240;
        auto& gpu = GetGpuDevice();
        if (gpu.GetCounters().validationErrors || !renderer_.GetLastAssetError().empty() ||
            stats.volumetricFogPasses != 1 ||
            stats.rayTracedPasses != unsigned(options_.rayTracing && gpu.GetInfo().rayTracing))
            throw std::runtime_error("Northlight benchmark did not render the expected frame");
        if (settings_.dlss && !stats.dlssPasses)
            throw std::runtime_error("DLSS was requested but did not render the benchmark frame");
        if (!settings_.dlss && stats.dlssPasses)
            throw std::runtime_error("The native benchmark rendered a DLSS pass");
        if (++benchmarkFrames_ < WarmupFrames)
            return;
        if (stats.gpuTimingFrame > lastTimingFrame_) {
            lastTimingFrame_ = stats.gpuTimingFrame;
            if (stats.gpuTimeMs > 0) {
                if (frameTimes_.empty())
                    firstTimingSample_ = std::chrono::steady_clock::now();
                else
                    presentTimes_.push_back(double(presented - lastPresented_) / 1e6);
                lastPresented_ = presented;
                frameTimes_.push_back(stats.gpuTimeMs);
                shadowTimes_.push_back(stats.gpuShadowTimeMs);
                simulationTimes_.push_back(benchmarkSimulationMs_);
                uploadWaitTimes_.push_back(stats.uploadWaitMs);
                gpuWaitTimes_.push_back(stats.cpuWaitMs);
                renderCpuTimes_.push_back(double(benchmarkRenderEnd_ - benchmarkRenderBegin_) /
                                          1e6);
                submitAndPresentTimes_.push_back(double(presented - benchmarkRenderEnd_) / 1e6);
                shoreCpuTimes_.push_back(benchmarkShoreMs_);
                sceneSubmitTimes_.push_back(benchmarkSceneSubmitMs_);
                if (benchmarkFftMs_ > 0)
                    fftTimes_.push_back(benchmarkFftMs_);
            }
        }
        if (frameTimes_.size() == Samples) {
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - firstTimingSample_)
                    .count();
            std::sort(frameTimes_.begin(), frameTimes_.end());
            std::sort(shadowTimes_.begin(), shadowTimes_.end());
            std::sort(presentTimes_.begin(), presentTimes_.end());
            const auto p95 = [](std::vector<double>& times) {
                if (times.empty())
                    return 0.;
                std::sort(times.begin(), times.end());
                return times[static_cast<size_t>(std::ceil(times.size() * .95)) - 1];
            };
            uint32 width = 0, height = 0;
            GetWindow().GetFramebufferSize(width, height);
            std::cout << "Northlight " << gpu.GetInfo().deviceName << " | " << width << 'x'
                      << height << " | " << Samples << " GPU frames | " << (Samples - 1) / seconds
                      << " frames/s | GPU frame ms p50 " << frameTimes_[Samples / 2 - 1] << " p95 "
                      << frameTimes_[Samples * 95 / 100 - 1] << " | shadow ms p50 "
                      << shadowTimes_[Samples / 2 - 1] << " p95 "
                      << shadowTimes_[Samples * 95 / 100 - 1] << " | virtual shadow pages "
                      << stats.virtualShadowPages << '/' << stats.requestedShadowPages
                      << " | draws " << stats.drawCalls << " | ray-traced passes "
                      << stats.rayTracedPasses << " | AS builds "
                      << stats.accelerationStructureBuilds << " | temporal resolve "
                      << stats.temporalResolvePasses << " history " << stats.temporalHistoryPasses
                      << " | DLSS passes " << stats.dlssPasses << " | DLSS render size "
                      << stats.dlssRenderWidth << 'x' << stats.dlssRenderHeight
                      << " | water history " << stats.waterTemporalHistoryPasses << " | cinematic "
                      << options_.cinematic << " | mist volumes " << mistVolumes_
                      << " | present ms p95 " << presentTimes_[presentTimes_.size() * 95 / 100 - 1]
                      << " p99 " << presentTimes_[presentTimes_.size() * 99 / 100 - 1]
                      << " | CPU simulation ms p95 " << p95(simulationTimes_)
                      << " | CPU FFT update ms p95 " << p95(fftTimes_) << " | upload wait ms p95 "
                      << p95(uploadWaitTimes_) << " | CPU GPU wait ms p95 " << p95(gpuWaitTimes_)
                      << " | CPU render ms p95 " << p95(renderCpuTimes_) << " | shore CPU ms p95 "
                      << p95(shoreCpuTimes_) << " | scene recording ms p95 "
                      << p95(sceneSubmitTimes_) << " | submit and present ms p95 "
                      << p95(submitAndPresentTimes_) << " | beach 1"
                      << " | ocean grid " << options_.oceanGrid << " | wave impacts "
                      << beachImpacts_ << '\n';
            runFinished_ = true;
            Close();
        } else if (std::chrono::steady_clock::now() - start_ >
                   std::chrono::seconds(options_.cinematic ? 120 : 60)) {
            throw std::runtime_error("Northlight GPU timestamp benchmark timed out");
        }
    }

    void OnShutdown() override {
        StopLooking();
        renderer_.Shutdown();
        cape_.Release();
        capillary_.Release();
        spray_.Release();
        sprayTexture_.Release();
        surfaceFoam_.Release();
        surfaceFoamTexture_.Release();
        horizon_.Release();
        water_.Release();
    }

    Options options_;
    bool paused_ = false, captureRequested_ = false, runFinished_ = false, looking_ = false;
    unsigned frames_ = 0, waveUpdates_ = 0, benchmarkFrames_ = 0;
    uint32 benchmarkWidth_ = 0, benchmarkHeight_ = 0;
    uint64 lastTimingFrame_ = 0, lastPresented_ = 0, framePeriod_ = 0, frameDeadline_ = 0;
    std::vector<double> frameTimes_, shadowTimes_, presentTimes_;
    std::vector<double> simulationTimes_, uploadWaitTimes_, fftTimes_;
    std::vector<double> gpuWaitTimes_, renderCpuTimes_, submitAndPresentTimes_;
    std::vector<double> shoreCpuTimes_, sceneSubmitTimes_;
    uint64 benchmarkRenderBegin_ = 0, benchmarkRenderEnd_ = 0;
    double benchmarkSimulationMs_ = 0, benchmarkFftMs_ = 0;
    double benchmarkShoreMs_ = 0, benchmarkSceneSubmitMs_ = 0;
    double time_ = 0, waveSampleTime_ = 0;
    static constexpr float coastalBreakerHeight_ = 1.48f;
    std::chrono::steady_clock::time_point start_, firstTimingSample_;
    Render3DSettings settings_;
    Renderer3D::Context renderer_;
    Scene scene_;
    OceanSpectrum ocean_;
    Northlight::Cape cape_;
    LakesideOcean::CoastalWaveContact beachContact_;
    uint32 beachProbe_ = 0, beachImpacts_ = 0;
    uint32 beachStableFrames_ = 0;
    Vec3 beachEye_;
    Vec3 breakersEye_, previousBreakersEye_;
    double breakersYaw_ = 0, breakersPitch_ = 0;
    double firstBeachImpact_ = 0, firstBeachImpactSpeed_ = 0, beachColliderError_ = 0;
    double beachYaw_ = 0, beachPitch_ = 0;

    struct SurfDrop {
        Vec3 position, velocity;
        double age = 0, lifetime = 0, radius = 0, opacity = 0;
        bool mist = false;
    };

    struct FoamPatch {
        Vec3 position, velocity;
        double age = 0, lifetime = 0, radius = 0, angle = 0, opacity = 0;
    };

    struct BreakerSite {
        std::optional<double> tipHeight;
        double impact = 0, splash = 0, foam = 0;
    };

    static constexpr size_t SprayCapacity = 1024, FoamCapacity = 144;
    std::array<SurfDrop, SprayCapacity> surfDrops_{};
    unsigned mistVolumes_ = 0;
    std::array<FoamPatch, FoamCapacity> foamPatches_{};
    std::array<BreakerSite, 23> breakerSites_{};
    std::array<Vertex3D, SprayCapacity * 4> sprayVertices_{};
    std::array<Vertex3D, FoamCapacity * 4> surfaceFoamVertices_{};
    size_t nextDrop_ = 0, nextFoam_ = 0;
    uint32 surfSeed_ = 0xe15a38b7u;
    double sprayStep_ = 0.;
    double sprayTick_ = -1;
    Vec3 sprayFacing_;
    FrameBufferedMesh spray_, surfaceFoam_;
    float fogDensity_ = 0;
    unsigned sequenceFrame_ = 0;
    Mesh3D water_, horizon_;
    GpuTexture capillary_, sprayTexture_, surfaceFoamTexture_;
};

int Run(int argc, char** argv) {
    constexpr auto usage =
        "SampleLakesideOcean [--smoke-test | --benchmark | --benchmark-paced | "
        "--capture PATH.ppm | --sequence DIRECTORY [--frames COUNT]] "
        "[--tick 0..600] [--view default|shore|waterline|breakers|shallows|aerial|beacon] "
        "[--weather sunset|squall] "
        "[--rt on|off] [--taa on|off] [--dlss on|off|quality] [--post on|off] "
        "[--uncapped] [--fixed-window] [--sea-mist on|off] "
        "[--foam-half-life SECONDS] "
        "[--beach | --cinematic | --showcase] [--ocean-grid 128|256] [--size WIDTHxHEIGHT]\n";
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage
                  << "WASD: move. Right drag: look. Q/E: altitude. Home: reset camera. "
                     "V: cycle coast and beacon cameras. Space: pause. F: fog. R: water rays. "
                     "C: radiance cascades. P: launch the beach buoy. "
                     "N: showcase surf audio. Escape: quit.\n";
        return 0;
    }
    const auto invalidOptions = [usage] {
        std::cerr << usage;
        return 2;
    };
    Options options;
    bool explicitView = false, explicitSize = false, explicitPreset = false;
    for (int index = 1; index < argc; ++index) {
        const std::string_view name(argv[index]);
        if (name == "--fixed-window") {
            options.fixedWindow = true;
            continue;
        }
        if (name == "--uncapped") {
            options.uncapped = true;
            continue;
        }
        if (name == "--beach" || name == "--cinematic" || name == "--showcase") {
            explicitPreset = true;
            options.cinematic |= name != "--beach";
            options.showcase |= name == "--showcase";
            continue;
        }
        if (name == "--smoke-test" || name == "--benchmark" || name == "--benchmark-paced") {
            options.smoke |= name == "--smoke-test";
            options.benchmark |= name != "--smoke-test";
            options.pacedBenchmark |= name == "--benchmark-paced";
            continue;
        }
        if (index + 1 == argc)
            return invalidOptions();
        const std::string_view value(argv[++index]);
        if (name == "--tick") {
            const auto [end, error] =
                std::from_chars(value.data(), value.data() + value.size(), options.tick);
            if (error != std::errc{} || end != value.data() + value.size() || options.tick > 600)
                return invalidOptions();
        } else if (name == "--frames") {
            const auto [end, error] =
                std::from_chars(value.data(), value.data() + value.size(), options.sequenceLength);
            if (error != std::errc{} || end != value.data() + value.size() ||
                options.sequenceLength == 0 || options.sequenceLength > 600)
                return invalidOptions();
        } else if (name == "--foam-half-life") {
            double number = 0;
            std::istringstream input{std::string(value)};
            input.imbue(std::locale::classic());
            input >> std::noskipws >> number;
            if (value.empty() || value.front() == '+' ||
                value.find_first_not_of("0123456789.eE+-") != std::string_view::npos ||
                input.fail() || !input.eof() || !std::isfinite(number))
                return invalidOptions();
            if (number < 0 || number > 60)
                return invalidOptions();
            options.foamHalfLife = number;
        } else if (name == "--view") {
            explicitView = true;
            options.shallowInspection = value == "shallows";
            if (value == "default")
                options.view = CameraView::Default;
            else if (value == "shore")
                options.view = CameraView::Shore;
            else if (value == "waterline")
                options.view = CameraView::Waterline;
            else if (value == "breakers" || value == "shallows")
                options.view = CameraView::Breakers;
            else if (value == "aerial")
                options.view = CameraView::Aerial;
            else if (value == "beacon")
                options.view = CameraView::Beacon;
            else
                return invalidOptions();
        } else if (name == "--capture") {
            options.capture = PathFromUtf8(value);
            if (options.capture.extension() != ".ppm")
                return invalidOptions();
        } else if (name == "--sequence") {
            options.sequence = PathFromUtf8(value);
            if (options.sequence.empty())
                return invalidOptions();
        } else if (name == "--weather" && (value == "sunset" || value == "squall")) {
            options.squall = value == "squall";
        } else if (name == "--size") {
            const auto split = value.find('x');
            const auto dimension = [](std::string_view text, uint32& size, uint32 maximum) {
                const auto [end, error] =
                    std::from_chars(text.data(), text.data() + text.size(), size);
                return error == std::errc{} && end == text.data() + text.size() && size >= 320 &&
                       size <= maximum;
            };
            if (split == std::string_view::npos ||
                !dimension(value.substr(0, split), options.width, 7680) ||
                !dimension(value.substr(split + 1), options.height, 4320))
                return invalidOptions();
            explicitSize = true;
        } else if (name == "--ocean-grid" && (value == "128" || value == "256")) {
            options.oceanGrid = value == "128" ? 128 : 256;
        } else if (name == "--rt" && (value == "on" || value == "off")) {
            options.rayTracing = value == "on";
        } else if (name == "--taa" && (value == "on" || value == "off")) {
            options.temporalAntialiasing = value == "on";
        } else if (name == "--dlss" && (value == "on" || value == "off" || value == "quality")) {
            options.dlss = value != "off";
            options.dlssQuality = value == "quality";
        } else if (name == "--post" && (value == "on" || value == "off")) {
            options.postProcessing = value == "on";
        } else if (name == "--sea-mist" && (value == "on" || value == "off")) {
            options.seaMist = value == "on";
        } else {
            return invalidOptions();
        }
    }
    if (options.uncapped && options.pacedBenchmark)
        return invalidOptions();
    if (unsigned(options.smoke) + unsigned(options.benchmark) + unsigned(!options.capture.empty()) +
            unsigned(!options.sequence.empty()) >
        1)
        return invalidOptions();
    if (!explicitPreset)
        options.cinematic = options.showcase = true;
    if (!explicitView && options.showcase)
        options.view = CameraView::Breakers;
    if (options.smoke && !explicitSize) {
        options.width = 640;
        options.height = 360;
    } else if (options.view == CameraView::Aerial && !explicitSize) {
        options.width = 1080;
        options.height = 1920;
    } else if (options.showcase && !explicitSize) {
        options.width = 1920;
        options.height = 1080;
    }
    if (options.sequence.empty() && options.sequenceLength != 180)
        return invalidOptions();
    if (!options.sequence.empty()) {
        std::filesystem::create_directories(options.sequence);
        if (!std::filesystem::is_empty(options.sequence)) {
            std::cerr << "Sequence output requires an empty directory.\n";
            return 2;
        }
    }
    NorthlightDemo app(std::move(options));
    return app.Initialize() ? app.Run() : 1;
}
} // namespace

LUX_ENGINE_MAIN(Run)
