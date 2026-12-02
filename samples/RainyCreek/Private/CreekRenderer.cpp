#include <LuxEngine/Assets/AssetManager.hpp>
#include <RainyCreek/CreekGeometry.hpp>
#include <RainyCreek/CreekRenderer.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace RainyCreek {
namespace {
namespace le = LuxEngine;
constexpr std::array<le::Vec2, 2> LampLocations{{{-2.4f, 1.3f}, {2.6f, -5.5f}}};
constexpr size_t WaterPhases = 60;

void Upload(le::Mesh3D& output, le::GpuDevice& device, const CpuMesh& input) {
    if (!output.Upload(&device, input.vertices, input.indices))
        throw std::runtime_error("Rainy Creek GPU 메시를 만들지 못했습니다.");
}

void UploadLanternEmission(le::GpuTexture& texture, le::GpuDevice& device) {
    constexpr le::uint32 size = 64;
    std::array<le::uint8, size * size * 4> pixels{};
    for (le::uint32 y = 0; y < size; ++y) {
        for (le::uint32 x = 0; x < size; ++x) {
            const double u = (2.0 * x + 1.0) / size - 1.0;
            const double v = (2.0 * y + 1.0) / size - .86;
            const double glass = .08 + .53 * std::exp(-2.2 * u * u - 1.9 * v * v);
            const double filament = .23 * std::exp(-23.0 * u * u - 4.5 * v * v);
            const double frame =
                std::clamp((1.0 - std::max(std::abs(u), std::abs(v - .14))) * 7.0, .65, 1.0);
            const auto value =
                static_cast<le::uint8>(std::lround(255.0 * (glass + filament) * frame));
            const auto offset = 4 * (static_cast<size_t>(y) * size + x);
            pixels[offset] = pixels[offset + 1] = pixels[offset + 2] = value;
            pixels[offset + 3] = 255;
        }
    }
    auto sampling = le::Material3D{}.textureSampling;
    sampling.addressMode = le::TextureAddressMode::Clamp;
    if (!texture.Initialize(&device, size, size, pixels.data(), le::TextureFilter::Linear,
                            le::TextureColorSpace::Linear, sampling))
        throw std::runtime_error("Rainy Creek 가로등 발광 텍스처를 업로드하지 못했습니다.");
}

le::Mat4 ModelTransform(const Instance& instance, const Model& model, float wind) {
    const auto extent = model.maximum - model.minimum;
    const float dimension =
        instance.vegetation ? extent.y : std::max({extent.x, extent.y, extent.z});
    const float scale = instance.size / std::max(dimension, .001f);
    const le::Vec3 origin{(model.minimum.x + model.maximum.x) * .5f, model.minimum.y,
                          (model.minimum.z + model.maximum.z) * .5f};
    return le::Mat4::Translate(instance.position) * le::Mat4::RotateY(instance.yaw) *
           le::Mat4::RotateZ(wind) * le::Mat4::Scale({scale, scale, scale}) *
           le::Mat4::Translate(origin * -1.f);
}
} // namespace

CreekRenderer::CreekRenderer() = default;
CreekRenderer::~CreekRenderer() = default;

void CreekRenderer::LoadGround(le::GpuDevice& device) {
    int width = 0, height = 0;
    std::vector<le::uint8> pixels;
    if (!le::AssetManager::DecodeTextureCpu(ToUtf8(catalog_.ground), width, height, pixels))
        throw std::runtime_error("Rainy Creek 지면 텍스처를 읽지 못했습니다.");
    auto sampling = le::Material3D{}.textureSampling;
    if (!ground_.Initialize(&device, static_cast<le::uint32>(width),
                            static_cast<le::uint32>(height), pixels.data(),
                            le::TextureFilter::Linear, le::TextureColorSpace::Srgb, sampling))
        throw std::runtime_error("Rainy Creek 지면 텍스처를 업로드하지 못했습니다.");

    const auto normals = BuildGroundNormals(pixels, width, height);
    sampling.normalMap = true;
    if (normals.pixels.empty() ||
        !groundNormals_.Initialize(&device, normals.width, normals.height, normals.pixels.data(),
                                   le::TextureFilter::Linear, le::TextureColorSpace::Linear,
                                   sampling))
        throw std::runtime_error("Rainy Creek 지면 노멀 맵을 업로드하지 못했습니다.");
}

CreekRenderer::Part CreekRenderer::LoadPart(le::GpuDevice& device, const ModelPart& part,
                                            bool optimized) {
    le::RawMeshData raw;
    if (!le::AssetManager::LoadMesh(ToUtf8(part.mesh), raw))
        throw std::runtime_error("Rainy Creek 메시를 읽지 못했습니다.");
    std::vector<le::Vertex3D> vertices;
    vertices.reserve(raw.vertices.size() / 3);
    for (size_t i = 0; i < raw.vertices.size() / 3; ++i)
        vertices.push_back({{raw.vertices[i * 3], raw.vertices[i * 3 + 1], raw.vertices[i * 3 + 2]},
                            {raw.normals[i * 3], raw.normals[i * 3 + 1], raw.normals[i * 3 + 2]},
                            {raw.texCoords[i * 2], raw.texCoords[i * 2 + 1]}});
    Part result;
    if (!result.mesh.Upload(&device, vertices, raw.indices))
        throw std::runtime_error("Rainy Creek 모델을 업로드하지 못했습니다.");
    result.material.baseColorTexture = ToUtf8(part.albedo);
    result.material.roughness = part.roughness;
    result.material.alphaMode =
        part.alphaMask ? le::MaterialAlphaMode::Mask : le::MaterialAlphaMode::Opaque;
    result.material.alphaCutoff =
        part.alphaMask ? std::min(.29f, part.alphaCutoff) : part.alphaCutoff;
    if (optimized) {
        const float cutoff = part.alphaMask ? result.material.alphaCutoff : 0.f;
        auto [entry, inserted] = modelTextures_.try_emplace({part.albedo, cutoff});
        auto& texture = entry->second;
        if (inserted) {
            int width = 0, height = 0;
            std::vector<le::uint8> pixels;
            if (!le::AssetManager::DecodeTextureCpu(result.material.baseColorTexture, width, height,
                                                    pixels) ||
                !texture.Initialize(&device, static_cast<le::uint32>(width),
                                    static_cast<le::uint32>(height), pixels.data(),
                                    le::TextureFilter::Linear, le::TextureColorSpace::Srgb,
                                    result.material.textureSampling, cutoff))
                throw std::runtime_error("Rainy Creek 모델 텍스처를 준비하지 못했습니다: " +
                                         result.material.baseColorTexture);
        }
        result.texture = &texture;
    }
    return result;
}

void CreekRenderer::Initialize(le::GpuDevice& device, Catalog catalog, bool optimized,
                               bool preloadWater) {
    catalog_ = std::move(catalog);
    context_.Init(&device);
    for (const auto& [id, model] : catalog_.models) {
        auto& output = models_[id];
        for (const auto& part : model.parts)
            output.near.push_back(LoadPart(device, part, optimized));
        for (const auto& part : model.highParts)
            output.high.push_back(LoadPart(device, part, optimized));
        for (const auto& part : model.farParts)
            output.far.push_back(LoadPart(device, part, optimized));
    }
    LoadGround(device);
    Upload(terrain_, device, BuildTerrain());
    Upload(lampPost_, device, BuildLampPost());
    Upload(lampGlass_, device, BuildLampGlass());
    UploadLanternEmission(lampGlassEmission_, device);
    Upload(bridge_, device, BuildFootbridge());
    Upload(forest_, device, BuildForestBackdrop());
    water_ = BuildWater();
    detailedWater_ = BuildWater(true);
    if (optimized && preloadWater) {
        waterFrames_.resize(WaterPhases);
        for (size_t phase = 0; phase < waterFrames_.size(); ++phase) {
            if (!detailedWater_.SetTime(static_cast<double>(phase) / WaterPhases) ||
                !waterFrames_[phase].Upload(&device, detailedWater_.GetVertices(),
                                            detailedWater_.GetIndices())) {
                waterFrames_.clear();
                break;
            }
        }
    }
    if (!water_.SyncGpu(device))
        throw std::runtime_error("Rainy Creek 수면을 업로드하지 못했습니다.");
    for (unsigned i = 0; i < rain_.size(); ++i) {
        Upload(rain_[i], device, BuildRain(i, static_cast<unsigned>(rain_.size())));
        Upload(continuousRain_[i], device,
               BuildContinuousRain(i, static_cast<unsigned>(continuousRain_.size())));
    }
    le::AssetManager::Clear();
}

const le::Mesh3D& CreekRenderer::UpdateWater(le::GpuDevice& device, double time, bool enhanced,
                                             bool cachedWater) {
    auto& surface = enhanced ? detailedWater_ : water_;
    if (enhanced && cachedWater && !waterFrames_.empty()) {
        const auto phase = static_cast<size_t>(std::lround(std::fmod(time, 1.0) * WaterPhases));
        return waterFrames_[phase % WaterPhases];
    }
    if (!surface.SetTime(time) || !surface.SyncGpu(device))
        throw std::runtime_error("Rainy Creek 수면 정점을 갱신하지 못했습니다.");
    return surface.GetMesh();
}

void CreekRenderer::Draw(le::GpuDevice& device, const CreekState& state,
                         const le::PerspectiveCamera& camera, double renderTime,
                         const CreekRenderOptions& quality) {
    const auto& options = state.GetSettings();
    const bool enhanced = quality.enhanced;
    le::Render3DSettings settings;
    settings.showSkybox = true;
    settings.environmentPath =
        ToUtf8(options.lighting == Lighting::Day ? catalog_.day : catalog_.dusk);
    settings.environmentIntensity = options.lighting == Lighting::Night ? .065f : .32f;
    settings.environmentRotation = .5f;
    settings.sun.direction = le::Vec3{-.6f, -1.f, -.35f}.Normalized();
    settings.sun.color = {.48f, .63f, .86f};
    settings.sun.intensity = .24f;
    if (options.lighting == Lighting::Dusk) {
        settings.sun.color = {.95f, .64f, .40f};
        settings.sun.intensity = .65f;
    } else if (options.lighting == Lighting::Day) {
        settings.sun.color = {1.f, .96f, .85f};
        settings.sun.intensity = 2.4f;
        settings.environmentIntensity = 1.4f;
    }
    settings.shadows = options.shadows;
    settings.shadowRange = enhanced ? 36 : 44;
    settings.shadowResolution = enhanced ? 4096 : 2048;
    if (enhanced) {
        settings.environmentColor = {.18, .23, .31};
        if (options.lighting == Lighting::Night) {
            settings.environmentIntensity = .12f;
            settings.sun.color = {.51, .66, 1.0};
            settings.sun.intensity = .48f;
        } else if (options.lighting == Lighting::Dusk) {
            settings.environmentIntensity = .46f;
            settings.sun.direction = le::Vec3{-.48, -.55, -.68}.Normalized();
            settings.sun.color = {1, .79, .58};
            settings.sun.intensity = .78f;
        }
        settings.screenSpaceAntialiasing = true;
        settings.temporalAntialiasing = true;
        settings.bloom = {true, .22f, 1.15f, quality.multiscaleBloom};
        settings.fog.color = {.67, .79, .96};
        settings.fog.density = options.lighting == Lighting::Day ? .022f : .052f;
        settings.fog.heightFalloff = .19f;
        settings.fog.baseHeight = .1;
        settings.fog.maxDistance = 55;
        settings.fog.anisotropy = .35f;
        if (options.water)
            settings.waterReflection = {settings.environmentPath, 28.f,
                                        options.lighting == Lighting::Day ? 1.5f : 1.8f, 128};
        settings.rayTracing.waterReflections = device.GetInfo().rayTracing;
        settings.rayTracing.maxDistance = 32;
        settings.rayTracing.maxBounces = 1;
    }
    std::array<le::PointLight, 2> lamps;
    for (size_t i = 0; i < lamps.size(); ++i) {
        const auto p = LampLocations[i];
        const float intensity = enhanced ? (i == 0 ? 15.f : 12.f) : 8.f;
        lamps[i] = {{p.x, TerrainHeight(p.x, p.y) + 2.22f, p.y},
                    {1.f, .48f, .16f},
                    options.lamps ? intensity : 0.f,
                    enhanced ? 5.25f : 9.f};
    }
    const auto* surface =
        options.water ? &UpdateWater(device, renderTime, enhanced, quality.cachedWater) : nullptr;
    context_.BeginScene(camera, settings, options.exposure, lamps);
    le::Material3D ground;
    ground.roughness = enhanced ? .49f : .78f;
    ground.specularAntialiasing = enhanced && quality.specularAntialiasing;
    if (enhanced)
        ground.albedoColor = {.48f, .73f, .64f, 1};
    context_.DrawMeshWithTextures(
        terrain_, le::Mat4::Identity(), ground,
        {.baseColor = &ground_, .normal = enhanced ? &groundNormals_ : nullptr});
    le::Material3D forest;
    forest.alphaMode = le::MaterialAlphaMode::Opaque;
    forest.roughness = .91f;
    context_.DrawMesh(forest_, le::Mat4::Identity(), forest);
    const float time = static_cast<float>(std::fmod(renderTime, 3600.0));
    const auto& instances = state.Instances();
    for (size_t index = 0; index < instances.size(); ++index) {
        const auto& instance = instances[index];
        const auto& model = catalog_.models.at(instance.model);
        const auto& gpu = models_.at(instance.model);
        const auto delta = instance.position - camera.GetPosition();
        const float distanceSquared = delta.Dot(delta);
        const auto* parts = &gpu.near;
        if ((!options.lod || distanceSquared < 8 * 8) && !gpu.high.empty())
            parts = &gpu.high;
        else if (options.lod && distanceSquared > 14 * 14 && !gpu.far.empty())
            parts = &gpu.far;
        const float wind =
            options.wind && instance.vegetation
                ? (enhanced ? .022f : .012f) *
                      std::sin(time * 1.3f + instance.position.x * .7f + instance.position.z * .4f)
                : 0;
        const auto transform = ModelTransform(instance, model, wind);
        for (const auto& part : *parts) {
            const auto submit = [&](const le::Material3D& material) {
                if (enhanced && part.texture)
                    context_.DrawMeshInstance(part.mesh, transform, material, index + 1,
                                              {.baseColor = part.texture});
                else if (enhanced)
                    context_.DrawMeshInstance(part.mesh, transform, material, index + 1);
                else if (part.texture)
                    context_.DrawMesh(part.mesh, transform, material, part.texture);
                else
                    context_.DrawMesh(part.mesh, transform, material);
            };
            if (enhanced && instance.model.starts_with("rock_")) {
                auto wet = part.material;
                wet.roughness = .43f;
                wet.specularAntialiasing = quality.specularAntialiasing;
                submit(wet);
            } else {
                submit(part.material);
            }
        }
    }
    le::Material3D oak;
    oak.baseColorTexture = ToUtf8(catalog_.models.at("trunk").parts.front().albedo);
    oak.roughness = enhanced ? .46f : .79f;
    oak.specularAntialiasing = enhanced && quality.specularAntialiasing;
    auto* oakTexture = models_.at("trunk").near.front().texture;
    if (oakTexture)
        context_.DrawMesh(bridge_, le::Mat4::Identity(), oak, oakTexture);
    else
        context_.DrawMesh(bridge_, le::Mat4::Identity(), oak);
    le::Material3D iron;
    iron.albedoColor = {.055f, .065f, .06f, 1};
    iron.metallic = .75f;
    iron.roughness = .32f;
    le::Material3D glass;
    glass.albedoColor = options.lamps ? le::Vec4{1.f, .72f, .3f, 1} : le::Vec4{.18f, .17f, .12f, 1};
    glass.roughness = .15f;
    if (enhanced && options.lamps) {
        glass.albedoColor = {.64f, .39f, .15f, 1};
        glass.emissive = {6.4, 2.44, .61};
        glass.textureSampling.addressMode = le::TextureAddressMode::Clamp;
    }
    for (const auto p : LampLocations) {
        const auto transform = le::Mat4::Translate({p.x, TerrainHeight(p.x, p.y), p.y});
        context_.DrawMesh(lampPost_, transform, iron);
        context_.DrawMeshWithTextures(
            lampGlass_, transform, glass,
            {.emissive = enhanced && options.lamps ? &lampGlassEmission_ : nullptr});
    }
    if (surface) {
        auto water = le::WaterSurface::MakeMaterial();
        if (enhanced) {
            water.albedoColor = {.021f, .083f, .133f, 1};
            water.roughness = .052f;
            water.water->absorption = {2.4, 1.08, .57};
        }
        context_.DrawMesh(*surface, le::Mat4::Identity(), water);
    }
    if (options.rain) {
        le::Material3D rain;
        rain.albedoColor = {.32f, .42f, .51f, 1};
        rain.roughness = .35f;
        if (enhanced) {
            rain.alphaMode = le::MaterialAlphaMode::Blend;
            rain.albedoColor = {.51f, .62f, .78f, .26f};
            rain.emissive = {.075, .105, .165};
        }
        const double phaseTime = std::fmod(renderTime, 1.0) * rain_.size();
        const auto phase = static_cast<size_t>(phaseTime);
        if (enhanced) {
            const double fall = RainFallHeight * (phaseTime - phase) / rain_.size();
            context_.DrawMesh(continuousRain_[phase % continuousRain_.size()],
                              le::Mat4::Translate({0, -fall, 0}), rain);
        } else {
            context_.DrawMesh(rain_[phase % rain_.size()], le::Mat4::Identity(), rain);
        }
    }
    context_.EndScene();
    renderedLighting_ = options.lighting;
}

bool CreekRenderer::EnvironmentReady(Lighting lighting, bool requireWaterReflection) const {
    return renderedLighting_ == lighting && context_.IsEnvironmentReady() &&
           (!requireWaterReflection || context_.IsWaterReflectionReady());
}

le::Renderer3D::Statistics CreekRenderer::Statistics() const {
    return context_.GetStats();
}

void CreekRenderer::Shutdown() {
    renderedLighting_.reset();
    context_.Shutdown();
    terrain_.Release();
    lampPost_.Release();
    lampGlass_.Release();
    lampGlassEmission_.Release();
    bridge_.Release();
    forest_.Release();
    water_.ReleaseGpu();
    detailedWater_.ReleaseGpu();
    waterFrames_.clear();
    for (auto& mesh : rain_)
        mesh.Release();
    for (auto& mesh : continuousRain_)
        mesh.Release();
    groundNormals_.Release();
    ground_.Release();
    models_.clear();
    modelTextures_.clear();
}

} // namespace RainyCreek
