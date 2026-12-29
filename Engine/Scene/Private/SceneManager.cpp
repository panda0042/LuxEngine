#include "SceneComponentData.hpp"
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/PrefabLibrary.hpp>
#include <LuxEngine/Scene/SceneManager.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace LuxEngine {
namespace {
namespace fs = std::filesystem;

class SceneWorkers {
public:
    ~SceneWorkers() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_all();
        for (auto& thread : threads_)
            thread.join();
    }

    bool TrySubmit(std::function<void()> task) {
        std::lock_guard lock(mutex_);
        if (tasks_.size() >= 64)
            return false;
        if (threads_.size() < 4 && idle_ <= tasks_.size())
            threads_.emplace_back([this] { Run(); });
        tasks_.push_back(std::move(task));
        ready_.notify_one();
        return true;
    }

private:
    void Run() {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock lock(mutex_);
                ++idle_;
                ready_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
                --idle_;
                if (tasks_.empty())
                    return;
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            task();
        }
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    bool stopping_ = false;
    size_t idle_ = 0;
    std::deque<std::function<void()>> tasks_;
    std::vector<std::thread> threads_;
};

SceneWorkers& Workers() {
    static SceneWorkers workers;
    return workers;
}

constexpr std::uintmax_t MaxFileBytes = 64 * 1024 * 1024;
constexpr std::uintmax_t MaxLoadBytes = 128 * 1024 * 1024;
constexpr size_t MaxCacheBytes = 64 * 1024 * 1024;
constexpr size_t MaxReferences = 128;
constexpr size_t MaxDepth = 16;
constexpr size_t MaxStreamRegionsPerUpdate = 4;
constexpr size_t TargetStreamEntitiesPerUpdate = 512;
constexpr unsigned MaxConcurrentLoads = 8;
constexpr size_t MaxPendingStreamRegions = 8;
constexpr uint32 MaxEntities = 100000;
void ValidateInheritance(Scene& scene);

std::string Utf8(const fs::path& path) {
    const auto value = path.generic_u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

fs::path Path(const std::string& value) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size()));
}

fs::path Canonical(const fs::path& path, const fs::path& owner = {}) {
    if (path.empty() || path.native().find(fs::path::value_type{}) != fs::path::string_type::npos)
        throw std::runtime_error("씬 경로가 비어 있습니다.");
    std::error_code error;
    const auto joined = path.is_absolute() ? path : owner.parent_path() / path;
    const auto absolute = fs::absolute(joined, error);
    if (error)
        throw std::runtime_error("씬 경로를 확인할 수 없습니다: " + Utf8(path));
    const auto canonical = fs::weakly_canonical(absolute, error);
    if (error)
        throw std::runtime_error("씬 경로를 확인할 수 없습니다: " + Utf8(path));
    return canonical.lexically_normal();
}

bool SamePath(const fs::path& first, const fs::path& second) {
    if (first == second)
        return true;
    std::error_code error;
    return fs::equivalent(first, second, error) && !error;
}

std::unique_ptr<Scene> CloneAuthoredScene(Scene& source) {
    std::string data;
    if (!source.SerializeToString(data))
        throw std::runtime_error("씬 상태를 복사할 수 없습니다: " +
                                 source.GetLastSerializationError());
    auto result = std::make_unique<Scene>();
    if (!result->DeserializeFromString(data))
        throw std::runtime_error("씬 상태를 복원할 수 없습니다: " +
                                 result->GetLastSerializationError());
    result->SetSourcePath(source.GetSourcePath());
    return result;
}

std::vector<uint32> ReferenceRoots(Scene& scene) {
    auto result = scene.GetComponentEntityIds<SceneReferenceComponent>();
    if (result.empty())
        return result;
    if (result.size() > MaxReferences)
        throw std::runtime_error("씬 참조 수가 128개를 넘었습니다.");
    std::unordered_map<uint32, size_t> depths{{0, 0}};
    for (const auto id : result) {
        std::vector<uint32> chain;
        auto cursor = id;
        while (!depths.contains(cursor)) {
            if (!scene.IsAlive(cursor) || chain.size() >= MaxEntities)
                throw std::runtime_error("씬 참조의 부모 계층이 올바르지 않습니다.");
            chain.push_back(cursor);
            cursor = scene.GetParent(cursor);
        }
        auto depth = depths.at(cursor);
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
            depths[*it] = ++depth;
    }
    std::stable_sort(result.begin(), result.end(),
                     [&](uint32 a, uint32 b) { return depths.at(a) < depths.at(b); });
    return result;
}

bool IsDescendant(Scene& scene, uint32 id, uint32 root) {
    for (size_t depth = 0; id != 0 && depth <= MaxEntities; ++depth) {
        if (id == root)
            return true;
        id = scene.GetParent(id);
    }
    return false;
}

bool HasReferenceAncestor(Scene& scene, uint32 id) {
    for (auto parent = scene.GetParent(id); parent != 0; parent = scene.GetParent(parent))
        if (scene.HasComponent<SceneReferenceComponent>(parent))
            return true;
    return false;
}

void ValidateInheritance(Scene& scene) {
    unsigned bases = 0;
    for (const auto root : ReferenceRoots(scene))
        if (scene.GetComponent<SceneReferenceComponent>(root).mode ==
                SceneReferenceMode::Inherited &&
            !HasReferenceAncestor(scene, root) && ++bases > 1)
            throw std::runtime_error("씬 전체에 적용되는 상속 기준은 하나만 지정할 수 있습니다.");
}

void PruneMaps(Scene& scene) {
    for (auto entity : scene.GetEntities()) {
        if (auto* reference = entity.TryGetComponent<SceneReferenceComponent>())
            std::erase_if(reference->entityMap,
                          [&](const auto& entry) { return !scene.IsAlive(entry.second); });
        if (const auto* source = entity.TryGetComponent<InstanceSourceComponent>();
            source && !scene.IsAlive(source->instanceRoot))
            entity.RemoveComponent<InstanceSourceComponent>();
    }
}

using IdMap = std::unordered_map<uint32, uint32>;
using IdentityMap = std::unordered_map<uint64, uint64>;

IdMap ReadMap(const SceneReferenceComponent& reference) {
    return {reference.entityMap.begin(), reference.entityMap.end()};
}

void WriteMap(SceneReferenceComponent& reference, const IdMap& mapping) {
    reference.entityMap.assign(mapping.begin(), mapping.end());
    std::sort(reference.entityMap.begin(), reference.entityMap.end());
}

void RemapReference(SceneReferenceComponent& reference, const IdMap& mapping) {
    std::vector<std::pair<uint32, uint32>> next;
    for (const auto& [source, local] : reference.entityMap)
        if (const auto found = mapping.find(local); found != mapping.end())
            next.emplace_back(source, found->second);
    reference.entityMap = std::move(next);
}

SceneSettings InheritedSettings(const SceneSettings& current, const SceneSettings& previous,
                                const SceneSettings& source) {
    auto result = current;
    const auto inherit = [](auto& local, const auto& oldValue, const auto& newValue) {
        if (local == oldValue)
            local = newValue;
    };
    const auto inheritVec3 = [&](auto& local, const auto& oldValue, const auto& newValue) {
        inherit(local.x, oldValue.x, newValue.x);
        inherit(local.y, oldValue.y, newValue.y);
        inherit(local.z, oldValue.z, newValue.z);
    };
    inheritVec3(result.clearColor, previous.clearColor, source.clearColor);
    inherit(result.clearColor.w, previous.clearColor.w, source.clearColor.w);
    inherit(result.exposure, previous.exposure, source.exposure);
    inherit(result.gravity.x, previous.gravity.x, source.gravity.x);
    inherit(result.gravity.y, previous.gravity.y, source.gravity.y);
    inheritVec3(result.gravity3D, previous.gravity3D, source.gravity3D);
    inherit(result.fixedStep, previous.fixedStep, source.fixedStep);
    inherit(result.overrideGravity, previous.overrideGravity, source.overrideGravity);
    inherit(result.physicsSubsteps, previous.physicsSubsteps, source.physicsSubsteps);
    inherit(result.physicsWorkers, previous.physicsWorkers, source.physicsWorkers);
    inherit(result.physicsSleeping, previous.physicsSleeping, source.physicsSleeping);

    auto& render = result.render3D;
    const auto& oldRender = previous.render3D;
    const auto& newRender = source.render3D;
    inherit(render.mode, oldRender.mode, newRender.mode);
    if (render.sun.direction.x == oldRender.sun.direction.x &&
        render.sun.direction.y == oldRender.sun.direction.y &&
        render.sun.direction.z == oldRender.sun.direction.z)
        render.sun.direction = newRender.sun.direction;
    inheritVec3(render.sun.color, oldRender.sun.color, newRender.sun.color);
    inherit(render.sun.intensity, oldRender.sun.intensity, newRender.sun.intensity);
    inherit(render.localLights, oldRender.localLights, newRender.localLights);
    inheritVec3(render.environmentColor, oldRender.environmentColor, newRender.environmentColor);
    inherit(render.environmentIntensity, oldRender.environmentIntensity,
            newRender.environmentIntensity);
    inherit(render.environmentRotation, oldRender.environmentRotation,
            newRender.environmentRotation);
    inherit(render.environmentPath, oldRender.environmentPath, newRender.environmentPath);
    inherit(render.imageBasedLighting, oldRender.imageBasedLighting, newRender.imageBasedLighting);
    inherit(render.showSkybox, oldRender.showSkybox, newRender.showSkybox);
    inherit(render.toneMapping, oldRender.toneMapping, newRender.toneMapping);
    inherit(render.screenSpaceAntialiasing, oldRender.screenSpaceAntialiasing,
            newRender.screenSpaceAntialiasing);
    inherit(render.temporalAntialiasing, oldRender.temporalAntialiasing,
            newRender.temporalAntialiasing);
    inherit(render.dlss, oldRender.dlss, newRender.dlss);
    inherit(render.dlssQuality, oldRender.dlssQuality, newRender.dlssQuality);
    inherit(render.dlssPreset, oldRender.dlssPreset, newRender.dlssPreset);
    inherit(render.temporalDebugView, oldRender.temporalDebugView, newRender.temporalDebugView);
    inherit(render.temporalSharpness, oldRender.temporalSharpness, newRender.temporalSharpness);
    inherit(render.motionBlurShutter, oldRender.motionBlurShutter, newRender.motionBlurShutter);
    inherit(render.gtaoRadius, oldRender.gtaoRadius, newRender.gtaoRadius);
    inherit(render.contactShadowDistance, oldRender.contactShadowDistance,
            newRender.contactShadowDistance);
    inherit(render.shadowLightAngularRadius, oldRender.shadowLightAngularRadius,
            newRender.shadowLightAngularRadius);
    inherit(render.hierarchicalReflections, oldRender.hierarchicalReflections,
            newRender.hierarchicalReflections);
    inherit(render.bloomIntensity, oldRender.bloomIntensity, newRender.bloomIntensity);
    inherit(render.bloomThreshold, oldRender.bloomThreshold, newRender.bloomThreshold);
    inherit(render.physicallyBasedBloom, oldRender.physicallyBasedBloom,
            newRender.physicallyBasedBloom);
    inherit(render.localExposure, oldRender.localExposure, newRender.localExposure);
    inherit(render.metering.lowPercentile, oldRender.metering.lowPercentile,
            newRender.metering.lowPercentile);
    inherit(render.metering.highPercentile, oldRender.metering.highPercentile,
            newRender.metering.highPercentile);
    inherit(render.metering.minEV, oldRender.metering.minEV, newRender.metering.minEV);
    inherit(render.metering.maxEV, oldRender.metering.maxEV, newRender.metering.maxEV);
    inherit(render.metering.brightenSpeed, oldRender.metering.brightenSpeed,
            newRender.metering.brightenSpeed);
    inherit(render.metering.darkenSpeed, oldRender.metering.darkenSpeed,
            newRender.metering.darkenSpeed);
    inherit(render.metering.compensationEV, oldRender.metering.compensationEV,
            newRender.metering.compensationEV);
    inherit(render.colorGrade.temperatureK, oldRender.colorGrade.temperatureK,
            newRender.colorGrade.temperatureK);
    inherit(render.colorGrade.tint, oldRender.colorGrade.tint, newRender.colorGrade.tint);
    inherit(render.colorGrade.saturation, oldRender.colorGrade.saturation,
            newRender.colorGrade.saturation);
    inherit(render.colorGrade.vibrance, oldRender.colorGrade.vibrance,
            newRender.colorGrade.vibrance);
    inherit(render.colorGrade.contrast, oldRender.colorGrade.contrast,
            newRender.colorGrade.contrast);
    inherit(render.colorGrade.lift, oldRender.colorGrade.lift, newRender.colorGrade.lift);
    inherit(render.colorGrade.gamma, oldRender.colorGrade.gamma, newRender.colorGrade.gamma);
    inherit(render.colorGrade.gain, oldRender.colorGrade.gain, newRender.colorGrade.gain);
    inherit(render.colorGrade.shadows, oldRender.colorGrade.shadows, newRender.colorGrade.shadows);
    inherit(render.colorGrade.midtones, oldRender.colorGrade.midtones,
            newRender.colorGrade.midtones);
    inherit(render.colorGrade.highlights, oldRender.colorGrade.highlights,
            newRender.colorGrade.highlights);
    inherit(render.bloomRadius, oldRender.bloomRadius, newRender.bloomRadius);
    inherit(render.bloomScatter, oldRender.bloomScatter, newRender.bloomScatter);
    inherit(render.textureLodBias, oldRender.textureLodBias, newRender.textureLodBias);
    inherit(render.postDebugView, oldRender.postDebugView, newRender.postDebugView);
    inherit(render.postVolumes, oldRender.postVolumes, newRender.postVolumes);
    inherit(render.physicalCamera.autofocusSpeed, oldRender.physicalCamera.autofocusSpeed,
            newRender.physicalCamera.autofocusSpeed);
    inherit(render.physicalCamera.exposure, oldRender.physicalCamera.exposure,
            newRender.physicalCamera.exposure);
    inherit(render.physicalCamera.depthOfField, oldRender.physicalCamera.depthOfField,
            newRender.physicalCamera.depthOfField);
    inherit(render.physicalCamera.iso, oldRender.physicalCamera.iso, newRender.physicalCamera.iso);
    inherit(render.physicalCamera.shutterSeconds, oldRender.physicalCamera.shutterSeconds,
            newRender.physicalCamera.shutterSeconds);
    inherit(render.physicalCamera.motionBlur, oldRender.physicalCamera.motionBlur,
            newRender.physicalCamera.motionBlur);
    inherit(render.physicalCamera.fNumber, oldRender.physicalCamera.fNumber,
            newRender.physicalCamera.fNumber);
    inherit(render.physicalCamera.sensorHeightMm, oldRender.physicalCamera.sensorHeightMm,
            newRender.physicalCamera.sensorHeightMm);
    inherit(render.physicalCamera.luminanceScale, oldRender.physicalCamera.luminanceScale,
            newRender.physicalCamera.luminanceScale);
    inherit(render.apertureBlades, oldRender.apertureBlades, newRender.apertureBlades);
    inherit(render.autoExposure, oldRender.autoExposure, newRender.autoExposure);
    inherit(render.depthOfFieldRadius, oldRender.depthOfFieldRadius, newRender.depthOfFieldRadius);
    inherit(render.focusDistance, oldRender.focusDistance, newRender.focusDistance);
    inherit(render.bloomFireflySuppression, oldRender.bloomFireflySuppression,
            newRender.bloomFireflySuppression);
    inherit(render.colorGradingMix, oldRender.colorGradingMix, newRender.colorGradingMix);
    inherit(render.secondaryColorGradingLut, oldRender.secondaryColorGradingLut,
            newRender.secondaryColorGradingLut);
    inherit(render.colorGradingLut, oldRender.colorGradingLut, newRender.colorGradingLut);
    inherit(render.colorGradingStrength, oldRender.colorGradingStrength,
            newRender.colorGradingStrength);
    inherit(render.dynamicSkyLighting, oldRender.dynamicSkyLighting, newRender.dynamicSkyLighting);
    inherit(render.cloudShadowStrength, oldRender.cloudShadowStrength,
            newRender.cloudShadowStrength);
    inherit(render.dynamicAtmosphere, oldRender.dynamicAtmosphere, newRender.dynamicAtmosphere);
    inherit(render.atmosphereSolarIrradiance, oldRender.atmosphereSolarIrradiance,
            newRender.atmosphereSolarIrradiance);
    inherit(render.aerosolDensity, oldRender.aerosolDensity, newRender.aerosolDensity);
    inherit(render.vignette, oldRender.vignette, newRender.vignette);
    inherit(render.filmGrain, oldRender.filmGrain, newRender.filmGrain);
    inherit(render.chromaticAberration, oldRender.chromaticAberration,
            newRender.chromaticAberration);
    inherit(render.lensDistortion, oldRender.lensDistortion, newRender.lensDistortion);
    inherit(render.lensFlareStrength, oldRender.lensFlareStrength, newRender.lensFlareStrength);
    inherit(render.cloudCoverage, oldRender.cloudCoverage, newRender.cloudCoverage);
    inherit(render.foliageInteractions, oldRender.foliageInteractions,
            newRender.foliageInteractions);
    inherit(render.rainfall, oldRender.rainfall, newRender.rainfall);
    inherit(render.surfaceWetness, oldRender.surfaceWetness, newRender.surfaceWetness);
    inherit(render.weatherTime, oldRender.weatherTime, newRender.weatherTime);
    inherit(render.windVelocity.x, oldRender.windVelocity.x, newRender.windVelocity.x);
    inherit(render.windVelocity.y, oldRender.windVelocity.y, newRender.windVelocity.y);
    inherit(render.shadows, oldRender.shadows, newRender.shadows);
    inherit(render.gpuFrustumCulling, oldRender.gpuFrustumCulling, newRender.gpuFrustumCulling);
    inherit(render.virtualShadows, oldRender.virtualShadows, newRender.virtualShadows);
    inherit(render.cascadedShadows, oldRender.cascadedShadows, newRender.cascadedShadows);
    inherit(render.shadowResolution, oldRender.shadowResolution, newRender.shadowResolution);
    inherit(render.shadowRange, oldRender.shadowRange, newRender.shadowRange);
    inherit(render.shadowDepthBias, oldRender.shadowDepthBias, newRender.shadowDepthBias);
    inherit(render.shadowNormalBias, oldRender.shadowNormalBias, newRender.shadowNormalBias);
    auto& rays = render.rayTracing;
    const auto& oldRays = oldRender.rayTracing;
    const auto& newRays = newRender.rayTracing;
    inherit(rays.temporalRestir, oldRays.temporalRestir, newRays.temporalRestir);
    inherit(rays.denoiser, oldRays.denoiser, newRays.denoiser);
    inherit(rays.shadows, oldRays.shadows, newRays.shadows);
    inherit(rays.reflections, oldRays.reflections, newRays.reflections);
    inherit(rays.refractions, oldRays.refractions, newRays.refractions);
    inherit(rays.indirectDiffuse, oldRays.indirectDiffuse, newRays.indirectDiffuse);
    inherit(rays.maxBounces, oldRays.maxBounces, newRays.maxBounces);
    inherit(rays.maxDistance, oldRays.maxDistance, newRays.maxDistance);
    inherit(rays.indirectStrength, oldRays.indirectStrength, newRays.indirectStrength);
    inherit(rays.restirDirect, oldRays.restirDirect, newRays.restirDirect);
    inherit(rays.restirIndirect, oldRays.restirIndirect, newRays.restirIndirect);
    inherit(rays.waterReflections, oldRays.waterReflections, newRays.waterReflections);
    inherit(rays.inheritWaterReflections, oldRays.inheritWaterReflections,
            newRays.inheritWaterReflections);
    auto& water = render.waterReflection;
    inherit(water.environmentPath, oldRender.waterReflection.environmentPath,
            newRender.waterReflection.environmentPath);
    inherit(water.rotation, oldRender.waterReflection.rotation, newRender.waterReflection.rotation);
    inherit(water.intensity, oldRender.waterReflection.intensity,
            newRender.waterReflection.intensity);
    inherit(water.faceSize, oldRender.waterReflection.faceSize, newRender.waterReflection.faceSize);
    inherit(water.temporalAntialiasing, oldRender.waterReflection.temporalAntialiasing,
            newRender.waterReflection.temporalAntialiasing);
    inherit(render.radianceCascades.strength, oldRender.radianceCascades.strength,
            newRender.radianceCascades.strength);
    inherit(render.radianceCascades.spacing, oldRender.radianceCascades.spacing,
            newRender.radianceCascades.spacing);
    auto& fog = render.fog;
    const auto& oldFog = oldRender.fog;
    const auto& newFog = newRender.fog;
    inheritVec3(fog.color, oldFog.color, newFog.color);
    inherit(fog.density, oldFog.density, newFog.density);
    inherit(fog.maxDistance, oldFog.maxDistance, newFog.maxDistance);
    inherit(fog.heightFalloff, oldFog.heightFalloff, newFog.heightFalloff);
    inherit(fog.baseHeight, oldFog.baseHeight, newFog.baseHeight);
    inherit(fog.anisotropy, oldFog.anisotropy, newFog.anisotropy);
    inherit(fog.rayTracedShadows, oldFog.rayTracedShadows, newFog.rayTracedShadows);
    inherit(fog.densityVariation, oldFog.densityVariation, newFog.densityVariation);
    inherit(fog.multipleScattering, oldFog.multipleScattering, newFog.multipleScattering);
    inherit(fog.historyWeight, oldFog.historyWeight, newFog.historyWeight);
    inherit(fog.volumes, oldFog.volumes, newFog.volumes);
    return result;
}

bool SameEntity(Scene& current, uint32 local, Scene& previous, uint32 source, const IdMap& map,
                const IdMap& localReferences, const IdMap& sourceReferences, uint32 container) {
    if (!current.IsAlive(local) || !previous.IsAlive(source))
        return false;
    const auto oldParent = previous.GetParent(source);
    const auto found = map.find(oldParent);
    const auto expectedParent = oldParent == 0 ? container : found == map.end() ? 0 : found->second;
    const auto* oldHierarchy = previous.TryGetComponent<HierarchyComponent>(source);
    const auto* localHierarchy = current.TryGetComponent<HierarchyComponent>(local);
    return current.GetParent(local) == expectedParent &&
           (oldHierarchy && oldHierarchy->group) == (localHierarchy && localHierarchy->group) &&
           SameAuthoredComponents(current, local, previous, source, localReferences,
                                  sourceReferences);
}

void RewritePaths(Scene& scene, const fs::path& owner, const fs::path* destination, size_t depth);

void RewriteEntityPaths(Entity entity, const fs::path& owner, const fs::path* destination,
                        size_t depth) {
    auto rebaseAnimationAsset = [&](std::string& resource) {
        if (resource.empty())
            return;
        const auto absolute = Canonical(Path(resource), owner);
        const auto relative =
            destination ? absolute.lexically_relative(destination->parent_path()) : fs::path{};
        resource = Utf8(destination && !relative.empty() ? relative : absolute);
    };
    if (auto* animation = entity.TryGetComponent<AnimationComponent>()) {
        rebaseAnimationAsset(animation->assetPath);
        rebaseAnimationAsset(animation->clip.modelPath);
        rebaseAnimationAsset(animation->clip.spriteSheet);
        animation->loadedPath.clear();
        animation->asset.reset();
    }
    if (auto* animation = entity.TryGetComponent<AnimatorComponent>()) {
        rebaseAnimationAsset(animation->controllerPath);
        animation->loadedPath.clear();
        animation->player.reset();
    }
    if (auto* sprite = entity.TryGetComponent<SpriteRendererComponent>())
        rebaseAnimationAsset(sprite->texturePath);
    if (auto* animation = entity.TryGetComponent<ModelAnimationComponent>())
        rebaseAnimationAsset(animation->modelPath);
    if (auto* mesh = entity.TryGetComponent<MeshRendererComponent>()) {
        rebaseAnimationAsset(mesh->meshPath);
        for (auto* resource : LuxEngine::MaterialTexturePaths(mesh->material))
            rebaseAnimationAsset(*resource);
    }
    auto* reference = entity.TryGetComponent<SceneReferenceComponent>();
    if (!reference)
        return;
    const auto absolute = Canonical(Path(reference->path), owner);
    if (destination) {
        if (SamePath(absolute, *destination))
            throw std::runtime_error("씬 자신을 참조하는 경로에 저장할 수 없습니다.");
        std::error_code error;
        const auto relative = fs::relative(absolute, destination->parent_path(), error);
        reference->path = !error && !relative.empty() ? Utf8(relative) : Utf8(absolute);
    } else
        reference->path = Utf8(absolute);
    for (std::string* snapshot : {&reference->baseline, &reference->suspended}) {
        if (snapshot->empty())
            continue;
        Scene nested;
        if (!nested.DeserializeFromString(*snapshot))
            throw std::runtime_error("씬 참조 스냅샷 형식이 올바르지 않습니다.");
        RewritePaths(nested, owner, destination, depth + 1);
        if (!nested.SerializeToString(*snapshot))
            throw std::runtime_error("씬 참조 경로를 저장할 수 없습니다.");
    }
}

// Persisted metadata can contain previous source and unloaded-subtree snapshots. Their reference
// paths use the same owning-file context as the outer scene, including after project relocation.
void RewritePaths(Scene& scene, const fs::path& owner, const fs::path* destination,
                  size_t depth = 0) {
    if (depth > MaxDepth)
        throw std::runtime_error("씬 참조 스냅샷의 중첩 한도를 넘었습니다.");
    auto settings = scene.GetSettings();
    bool changed = false;
    for (auto* path :
         {&settings.render3D.environmentPath, &settings.render3D.waterReflection.environmentPath,
          &settings.render3D.colorGradingLut, &settings.render3D.secondaryColorGradingLut}) {
        if (path->empty())
            continue;
        const auto absolute = Canonical(Path(*path), owner);
        const auto relative =
            destination ? absolute.lexically_relative(destination->parent_path()) : fs::path{};
        *path = Utf8(destination && !relative.empty() ? relative : absolute);
        changed = true;
    }
    if (changed && !scene.SetSettings(settings))
        throw std::runtime_error("Invalid rebased environment path");
    for (auto entity : scene.GetEntities())
        RewriteEntityPaths(entity, owner, destination, depth);
}

struct Stamp {
    fs::path path;
    fs::file_time_type writeTime{};
    std::uintmax_t bytes = 0;
};

Stamp FileStamp(const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(path, error) || error)
        throw std::runtime_error("씬 파일을 찾을 수 없습니다: " + Utf8(path));
    Stamp result{path};
    result.bytes = fs::file_size(path, error);
    if (error || result.bytes > MaxFileBytes)
        throw std::runtime_error("씬 파일이 읽기 한도 64 MiB를 넘었거나 읽을 수 없습니다.");
    result.writeTime = fs::last_write_time(path, error);
    if (error)
        throw std::runtime_error("씬 파일 변경 시각을 확인할 수 없습니다.");
    return result;
}

bool Matches(const Stamp& expected) {
    try {
        const auto actual = FileStamp(expected.path);
        return actual.bytes == expected.bytes && actual.writeTime == expected.writeTime;
    } catch (...) {
        return false;
    }
}

struct LoadContext {
    std::vector<fs::path> stack;
    std::vector<Stamp> dependencies;
    std::uintmax_t bytes = 0;
    size_t references = 0;
    bool force = false;
    std::optional<uint64> cacheGeneration;
};

LoadContext ContextFor(Scene& scene, bool force = true) {
    LoadContext context;
    context.force = force;
    if (!scene.GetSourcePath().empty())
        context.stack.push_back(Canonical(Path(scene.GetSourcePath())));
    return context;
}

void CheckSaveDependencies(Scene& scene, const fs::path& owner, std::vector<fs::path>& stack,
                           std::uintmax_t& bytes, size_t& references,
                           std::set<std::string>& validated) {
    for (const auto root : ReferenceRoots(scene)) {
        const auto path =
            Canonical(Path(scene.GetComponent<SceneReferenceComponent>(root).path), owner);
        for (const auto& ancestor : stack)
            if (SamePath(path, ancestor))
                throw std::runtime_error(
                    "씬 참조에 순환 관계가 생기는 경로에는 저장할 수 없습니다.");
        const auto key = Utf8(path);
        if (validated.contains(key))
            continue;
        if (++references > MaxReferences || stack.size() >= MaxDepth)
            throw std::runtime_error("씬 저장 종속성의 중첩 또는 참조 수 한도를 넘었습니다.");
        const auto stamp = FileStamp(path);
        bytes += stamp.bytes;
        if (bytes > MaxLoadBytes)
            throw std::runtime_error("씬 저장 종속성의 합계 읽기 한도 128 MiB를 넘었습니다.");
        Scene dependency;
        if (!dependency.Deserialize(Utf8(path)))
            throw std::runtime_error("참조된 씬 파일을 읽을 수 없습니다: " + Utf8(path));
        stack.push_back(path);
        CheckSaveDependencies(dependency, path, stack, bytes, references, validated);
        stack.pop_back();
        validated.insert(key);
    }
}
} // namespace

void SceneManager::RebaseImportedEntityPaths(Scene& target, uint32 entity,
                                             const std::string& sourcePath) {
    const auto owner = sourcePath.empty() ? fs::path{} : Canonical(Path(sourcePath));
    RewriteEntityPaths(Entity(entity, &target), owner, nullptr, 0);
}

std::unique_ptr<Scene> SceneManager::CloneForComposition(Scene& source) {
    return source.CloneRuntimeState();
}

void SceneManager::CommitComposition(Scene& target, Scene& staged) {
    if (staged.GetEntityCount() > MaxEntities)
        throw std::runtime_error("합성 씬의 엔티티 수가 100000개를 넘었습니다.");
    ValidateInheritance(staged);
    if (!target.ApplyState(staged, true))
        throw std::runtime_error("합성 씬 상태를 적용할 수 없습니다.");
}

struct SceneManager::StreamLoad {
    SceneLoadResult source;
    std::shared_ptr<Scene> prepared;
    std::string baseline, suspended;
};

struct SceneManager::StreamRegion {
    uint32 root;
    StreamLoad load;
};

struct SceneManager::State {
    struct CacheEntry {
        std::string data;
        std::vector<Stamp> dependencies;
        uint64 used = 0;
        Ref<PreparedRenderAssets> assets;
    };

    struct StreamJob {
        Scene* owner = nullptr;
        std::weak_ptr<void> lifetime;
        uint32 root = 0;
        std::string path;
        std::future<StreamLoad> future;
        std::optional<StreamLoad> ready;
    };

    struct FailedStream {
        Scene* owner = nullptr;
        std::weak_ptr<void> lifetime;
        uint32 root = 0;
        std::string path;
        std::chrono::steady_clock::time_point retry;
        bool unloading = false;
    };

    mutable std::mutex mutex;
    std::map<std::string, CacheEntry> rawCache, preloadCache;
    uint64 sequence = 0, generation = 0;
    size_t cacheBytes = 0;
    std::atomic<unsigned> activeJobs{0};
    // Streaming state is accessed only by the caller's scene-update thread.
    std::vector<StreamJob> streams;
    std::vector<FailedStream> failedStreams;
    SceneStreamingStats streamingStats;
    std::weak_ptr<void> observerLifetime;
    Vec3 lastObserver;

    template <class Task> std::optional<SceneLoadResult> Submit(Task&& task) {
        if (activeJobs.fetch_add(1) >= MaxConcurrentLoads) {
            --activeJobs;
            return SceneLoadResult{nullptr, "동시에 로드할 수 있는 씬은 8개입니다.", true};
        }
        try {
            if (Workers().TrySubmit(std::forward<Task>(task)))
                return std::nullopt;
        } catch (const std::exception& failure) {
            --activeJobs;
            return SceneLoadResult{nullptr, failure.what()};
        }
        --activeJobs;
        return SceneLoadResult{nullptr, "씬 로드 대기열이 가득 찼습니다.", true};
    }

    bool ReserveStreamSlot(const Scene& target) {
        if (streams.size() < MaxPendingStreamRegions)
            return true;
        if (std::any_of(streams.begin(), streams.end(),
                        [&](const auto& job) { return job.owner == &target; }))
            return false;
        const auto idle = std::find_if(streams.rbegin(), streams.rend(), [](const auto& job) {
            return job.ready ||
                   job.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        });
        if (idle == streams.rend())
            return false;
        streams.erase(std::prev(idle.base()));
        return true;
    }

    void Store(std::map<std::string, CacheEntry>& cache, const std::string& key, std::string data,
               std::vector<Stamp> dependencies, uint64 expectedGeneration,
               Ref<PreparedRenderAssets> assets = {}) {
        std::lock_guard lock(mutex);
        if (generation != expectedGeneration || data.size() > MaxCacheBytes)
            return;
        if (const auto found = cache.find(key); found != cache.end()) {
            cacheBytes -= found->second.data.size();
            cache.erase(found);
        }
        cacheBytes += data.size();
        cache[key] = {std::move(data), std::move(dependencies), ++sequence, std::move(assets)};
        while (cacheBytes > MaxCacheBytes || rawCache.size() + preloadCache.size() > 32) {
            auto* oldestCache = &rawCache;
            auto oldest = rawCache.end();
            for (auto* candidate : {&rawCache, &preloadCache})
                for (auto it = candidate->begin(); it != candidate->end(); ++it)
                    if (oldest == oldestCache->end() || it->second.used < oldest->second.used) {
                        oldestCache = candidate;
                        oldest = it;
                    }
            if (oldest == oldestCache->end())
                break;
            cacheBytes -= oldest->second.data.size();
            oldestCache->erase(oldest);
        }
    }

    std::string Read(const fs::path& path, LoadContext& context) {
        const auto stamp = FileStamp(path);
        context.bytes += stamp.bytes;
        if (context.bytes > MaxLoadBytes)
            throw std::runtime_error("씬 종속성의 합계 읽기 한도 128 MiB를 넘었습니다.");
        context.dependencies.push_back(stamp);
        const auto key = Utf8(path);
        uint64 currentGeneration = 0;
        {
            std::lock_guard lock(mutex);
            if (!context.cacheGeneration)
                context.cacheGeneration = generation;
            currentGeneration = *context.cacheGeneration;
            const auto found = rawCache.find(key);
            if (!context.force && found != rawCache.end() &&
                found->second.dependencies.front().writeTime == stamp.writeTime &&
                found->second.dependencies.front().bytes == stamp.bytes) {
                found->second.used = ++sequence;
                return found->second.data;
            }
        }
        std::ifstream file(path, std::ios::binary);
        if (!file)
            throw std::runtime_error("씬 파일을 읽을 수 없습니다: " + key);
        std::string data(static_cast<size_t>(stamp.bytes), '\0');
        if (!data.empty())
            file.read(data.data(), static_cast<std::streamsize>(data.size()));
        if (!file || file.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("씬 파일을 읽는 동안 파일이 변경되었습니다.");
        if (Matches(stamp))
            Store(rawCache, key, data, {stamp}, currentGeneration);
        return data;
    }

    std::shared_ptr<Scene> LoadResolved(const fs::path& requested, LoadContext& context,
                                        const fs::path& spriteAssetRoot = {},
                                        std::string* validated = nullptr,
                                        const std::string* candidate = nullptr);
    void RefreshOne(Scene& target, uint32 root, Scene& source, bool reset = false);
    SceneLoadResult LoadTop(const fs::path& requested, bool preload,
                            std::optional<uint64> submittedGeneration = std::nullopt);
};

void SceneManager::RebaseSuspended(Scene& target, SceneReferenceComponent& reference, uint32 root,
                                   const IdMap& anchors, IdentityMap* identities, uint32 outer,
                                   size_t depth) {
    if (reference.suspended.empty())
        return;
    Scene saved;
    if (depth > MaxDepth || !saved.DeserializeFromString(reference.suspended) ||
        !saved.HasComponent<SceneReferenceComponent>(root))
        throw std::runtime_error("언로드된 씬 상태를 복원할 수 없습니다.");

    std::unordered_set<uint32> savedAnchors;
    for (auto anchor = root; anchor; anchor = saved.GetParent(anchor))
        savedAnchors.insert(anchor);
    IdMap mapping;
    for (auto entity : saved.GetEntities()) {
        const auto id = entity.GetId();
        if (savedAnchors.contains(id) && anchors.contains(id)) {
            mapping.emplace(id, anchors.at(id));
        } else {
            if (target.nextEntityId_ == std::numeric_limits<uint32>::max())
                throw std::overflow_error("Entity IDs exhausted");
            mapping.emplace(id, target.nextEntityId_++);
        }
    }

    const auto remapIdentity = [&](uint64 identity) {
        if (!identities || !identity)
            return identity;
        auto [found, added] = identities->try_emplace(identity);
        if (added)
            found->second = Scene::NewReferenceIdentity();
        return found->second;
    };
    Scene rebased;
    rebased.SetSettings(saved.GetSettings());
    if (outer) {
        rebased.entities_.insert(outer);
        SceneReferenceComponent owner;
        const auto& current = target.GetComponent<SceneReferenceComponent>(outer);
        owner.path = current.path;
        owner.mode = current.mode;
        WriteMap(owner, mapping);
        rebased.AddComponent<SceneReferenceComponent>(outer, std::move(owner));
    }
    for (const auto& [old, local] : mapping) {
        rebased.entities_.insert(local);
        if (!rebased.CopyEntityComponents(saved, old, local))
            throw std::runtime_error("언로드된 씬 엔티티를 복사할 수 없습니다.");
        const auto parent = saved.GetParent(old);
        auto hierarchy = saved.TryGetComponent<HierarchyComponent>(old);
        if (hierarchy || outer)
            rebased.AddComponent<HierarchyComponent>(
                local, HierarchyComponent{parent ? mapping.at(parent) : outer,
                                          hierarchy && hierarchy->group});
        if (const auto* origin = saved.TryGetComponent<InstanceSourceComponent>(old))
            rebased.AddComponent<InstanceSourceComponent>(
                local,
                InstanceSourceComponent{mapping.at(origin->instanceRoot), origin->sourceEntity});
        else if (outer)
            rebased.AddComponent<InstanceSourceComponent>(local,
                                                          InstanceSourceComponent{outer, old});
        if (const auto found = saved.referenceIdentities_.find(old);
            found != saved.referenceIdentities_.end() &&
            !rebased.SetReferenceIdentity(local, remapIdentity(found->second)))
            throw std::runtime_error("씬 스트리밍 참조 ID가 중복되었습니다.");
        if (auto* script = rebased.TryGetComponent<ScriptComponent>(local))
            for (auto& [name, value] : script->fields)
                if (auto* link = std::get_if<ScriptEntityReference>(&value)) {
                    const auto found = mapping.find(link->id);
                    const auto anchor = anchors.find(link->id);
                    link->id = found != mapping.end()    ? found->second
                               : anchor != anchors.end() ? anchor->second
                                                         : 0;
                    link->identity = remapIdentity(link->identity);
                }
        if (auto* nested = rebased.TryGetComponent<SceneReferenceComponent>(local)) {
            RemapReference(*nested, mapping);
            if (!savedAnchors.contains(old))
                RebaseSuspended(target, *nested, old, mapping, identities, outer, depth + 1);
        }
    }
    if (!rebased.SerializeToString(reference.suspended))
        throw std::runtime_error("언로드된 씬 상태를 옮길 수 없습니다.");
}

void SceneManager::State::RefreshOne(Scene& target, uint32 root, Scene& source, bool reset) {
    if (!target.HasComponent<SceneReferenceComponent>(root))
        throw std::runtime_error("씬 참조 루트를 찾을 수 없습니다.");
    if (!target.GetComponent<SceneReferenceComponent>(root).loaded)
        RestoreSubtree(target, root);
    auto reference = target.GetComponent<SceneReferenceComponent>(root);
    const auto oldMap = ReadMap(reference);
    if (reset) {
        std::unordered_set<uint32> retained;
        for (const auto& [sourceId, localId] : oldMap)
            if (source.IsAlive(sourceId) && target.IsAlive(localId) &&
                IsDescendant(target, localId, root))
                retained.insert(localId);
        std::vector<uint32> removed;
        for (const auto entity : target.GetEntities())
            if (entity.GetId() != root && IsDescendant(target, entity.GetId(), root) &&
                !retained.contains(entity.GetId()))
                removed.push_back(entity.GetId());
        for (const auto localId : retained)
            if (!target.SetParent(localId, root, false))
                throw std::runtime_error("프리팹 계층을 초기화할 수 없습니다.");
        for (const auto localId : removed)
            if (target.IsAlive(localId))
                target.DestroyEntity(Entity(localId, &target));
    }
    Scene previous;
    const bool hasBaseline = !reference.baseline.empty();
    if (hasBaseline && !previous.DeserializeFromString(reference.baseline))
        throw std::runtime_error("씬 상속의 이전 기준 상태를 읽을 수 없습니다.");
    IdMap localReferences, sourceReferences;
    for (const auto& [sourceId, localId] : oldMap) {
        localReferences[localId] = sourceId;
        sourceReferences[sourceId] = sourceId;
    }
    std::unordered_map<uint32, bool> untouched;
    std::unordered_set<uint32> protectedReferences;
    std::unordered_set<uint32> suspendedSourceRoots;
    for (const auto& [sourceId, localId] : oldMap) {
        if (!target.IsAlive(localId) || !previous.IsAlive(sourceId))
            continue;
        const bool same = SameEntity(target, localId, previous, sourceId, oldMap, localReferences,
                                     sourceReferences, root);
        untouched[sourceId] = same;
        const auto* nested = target.TryGetComponent<SceneReferenceComponent>(localId);
        if (nested && (!nested->loaded || !same))
            protectedReferences.insert(sourceId);
        const auto* sourceNested = source.TryGetComponent<SceneReferenceComponent>(sourceId);
        if (nested && sourceNested && !sourceNested->loaded)
            suspendedSourceRoots.insert(localId);
    }
    // Deletions are overrides: an entity that existed in the old source but no longer has a
    // mapping was deliberately removed locally. New descendants of such a parent stay removed.
    std::unordered_set<uint32> skipped;
    for (auto entity : source.GetEntities()) {
        const auto id = entity.GetId();
        for (auto parent = id; parent != 0; parent = source.GetParent(parent)) {
            if (!reset && ((previous.IsAlive(parent) && !oldMap.contains(parent)) ||
                           (parent != id && protectedReferences.contains(parent)))) {
                skipped.insert(id);
                break;
            }
        }
    }
    std::unordered_set<uint32> removeLocals;
    for (const auto& [sourceId, localId] : oldMap)
        if (!source.IsAlive(sourceId) && target.IsAlive(localId) && untouched[sourceId])
            removeLocals.insert(localId);
    if (!removeLocals.empty()) {
        for (const auto child : target.GetComponentEntityIds<HierarchyComponent>()) {
            auto parent = target.GetParent(child);
            if (!removeLocals.contains(parent) || removeLocals.contains(child))
                continue;
            do {
                parent = target.GetParent(parent);
            } while (removeLocals.contains(parent));
            if (!target.SetParent(child, parent, true))
                throw std::runtime_error(
                    "상속된 부모를 제거하는 동안 자식 상태를 보존할 수 없습니다.");
        }
        target.DestroySubtrees({removeLocals.begin(), removeLocals.end()});
    }
    const auto belongsToSuspendedSource = [&](uint32 localId) {
        for (auto parent = target.GetParent(localId); parent; parent = target.GetParent(parent))
            if (suspendedSourceRoots.contains(parent))
                return true;
        return false;
    };
    IdMap mapping;
    for (const auto& [sourceId, localId] : oldMap)
        if (target.IsAlive(localId) &&
            (source.IsAlive(sourceId) ||
             (!reset && !previous.IsAlive(sourceId) && belongsToSuspendedSource(localId))))
            mapping[sourceId] = localId;
        else if (target.IsAlive(localId)) {
            if (const auto* provenance = target.TryGetComponent<InstanceSourceComponent>(localId);
                provenance && provenance->instanceRoot == root)
                target.RemoveComponent<InstanceSourceComponent>(localId);
        }
    for (auto entity : source.GetEntities())
        if (!mapping.contains(entity.GetId()) && !skipped.contains(entity.GetId()))
            mapping[entity.GetId()] = target.CreateEntity().GetId();

    IdentityMap identities;
    for (const auto& [sourceId, localId] : mapping) {
        const auto origin = source.referenceIdentities_.find(sourceId);
        const auto local = target.referenceIdentities_.find(localId);
        if (origin != source.referenceIdentities_.end() &&
            local != target.referenceIdentities_.end())
            identities.emplace(origin->second, local->second);
    }
    std::vector<uint32> copied;
    std::unordered_map<std::string, Ref<AnimatorController>> refreshedControllers;
    std::unordered_map<std::string, Ref<AnimationClip>> refreshedClips;
    for (auto entity : source.GetEntities()) {
        const auto sourceId = entity.GetId();
        if (skipped.contains(sourceId) || !mapping.contains(sourceId))
            continue;
        const bool added = !oldMap.contains(sourceId);
        const auto localId = mapping.at(sourceId);
        const bool preservePlayback = !reset && !added;
        if (preservePlayback) {
            if (auto* animation = target.TryGetComponent<AnimationComponent>(localId);
                animation && animation->asset && !animation->assetPath.empty()) {
                const auto path = target.ResolveAssetPath(animation->assetPath);
                auto [fresh, inserted] = refreshedClips.try_emplace(Utf8(Path(path)));
                if (inserted) {
                    std::string error;
                    fresh->second = AnimationClip::Load(path, error);
                }
                if (path != animation->loadedPath || !fresh->second ||
                    !animation->asset->Matches(*fresh->second)) {
                    animation->asset.reset();
                    animation->loadedPath.clear();
                    animation->pendingEvents.clear();
                }
            }
            if (auto* animator = target.TryGetComponent<AnimatorComponent>(localId);
                animator && animator->player) {
                const auto path = target.ResolveAssetPath(animator->controllerPath);
                auto [controller, inserted] = refreshedControllers.try_emplace(path);
                if (inserted) {
                    std::string error;
                    controller->second = AnimatorController::Load(path, error);
                }
                if (path != animator->loadedPath || !controller->second ||
                    !animator->player->MatchesController(*controller->second, refreshedClips)) {
                    animator->player.reset();
                    animator->loadedPath.clear();
                    animator->pendingEvents.clear();
                }
            }
            if (!untouched[sourceId])
                continue;
            const auto* oldScript = previous.TryGetComponent<ScriptComponent>(sourceId);
            const auto* localScript = target.TryGetComponent<ScriptComponent>(localId);
            if (oldScript && localScript)
                for (const auto& [name, value] : oldScript->fields) {
                    const auto* oldLink = std::get_if<ScriptEntityReference>(&value);
                    const auto field = localScript->fields.find(name);
                    if (!oldLink || !oldLink->identity || field == localScript->fields.end())
                        continue;
                    if (const auto* localLink = std::get_if<ScriptEntityReference>(&field->second);
                        localLink && localLink->identity)
                        identities.try_emplace(oldLink->identity, localLink->identity);
                }
        }
        const auto* sourceNested = source.TryGetComponent<SceneReferenceComponent>(sourceId);
        std::optional<SceneReferenceComponent> retainedReference;
        if (const auto* nested = target.TryGetComponent<SceneReferenceComponent>(localId);
            nested && sourceNested && !reset && (!nested->loaded || !sourceNested->loaded))
            retainedReference = *nested;
        if (!target.CopyEntityComponents(source, sourceId, localId, preservePlayback))
            throw std::runtime_error("참조된 씬의 엔티티를 복사할 수 없습니다.");
        if (retainedReference) {
            auto& nested = target.GetComponent<SceneReferenceComponent>(localId);
            nested.loaded = retainedReference->loaded;
            nested.baseline = std::move(retainedReference->baseline);
            nested.suspended = std::move(retainedReference->suspended);
            nested.entityMap = std::move(retainedReference->entityMap);
        } else if (auto* nested = target.TryGetComponent<SceneReferenceComponent>(localId)) {
            RemapReference(*nested, mapping);
            RebaseSuspended(target, *nested, sourceId, mapping, &identities, root);
        }
        const auto parent = source.GetParent(sourceId);
        const auto* sourceHierarchy = source.TryGetComponent<HierarchyComponent>(sourceId);
        auto* hierarchy = target.TryGetComponent<HierarchyComponent>(localId);
        if (!hierarchy)
            hierarchy = &target.AddComponent<HierarchyComponent>(localId);
        hierarchy->parent = parent != 0 && mapping.contains(parent) ? mapping.at(parent) : root;
        hierarchy->group = sourceHierarchy && sourceHierarchy->group;
        auto* provenance = target.TryGetComponent<InstanceSourceComponent>(localId);
        if (!provenance)
            provenance = &target.AddComponent<InstanceSourceComponent>(localId);
        const auto* sourceProvenance = source.TryGetComponent<InstanceSourceComponent>(sourceId);
        if (sourceProvenance && mapping.contains(sourceProvenance->instanceRoot))
            *provenance = {mapping.at(sourceProvenance->instanceRoot),
                           sourceProvenance->sourceEntity};
        else
            *provenance = {root, sourceId};
        copied.push_back(localId);
    }
    for (const auto& [sourceId, localId] : mapping) {
        const auto origin = source.referenceIdentities_.find(sourceId);
        if (origin == source.referenceIdentities_.end())
            continue;
        const auto identity = identities.find(origin->second);
        if (identity != identities.end() && !target.referenceIdentities_.contains(localId) &&
            !target.SetReferenceIdentity(localId, identity->second))
            throw std::runtime_error("씬 스트리밍 참조 ID가 중복되었습니다.");
    }
    for (const auto localId : copied)
        if (auto* script = target.TryGetComponent<ScriptComponent>(localId))
            for (auto& [name, value] : script->fields)
                if (auto* link = std::get_if<ScriptEntityReference>(&value)) {
                    auto sourceTarget = source.ResolveScriptEntityReference(*link);
                    if (!sourceTarget && link->identity && !source.IsAlive(link->id))
                        sourceTarget = link->id;
                    const auto found = mapping.find(sourceTarget);
                    const auto identity = identities.find(link->identity);
                    *link = {found == mapping.end() ? 0 : found->second,
                             identity == identities.end() ? 0 : identity->second};
                }
    if (reference.mode == SceneReferenceMode::Inherited && !HasReferenceAncestor(target, root))
        if (!target.SetSettings(hasBaseline ? InheritedSettings(target.GetSettings(),
                                                                previous.GetSettings(),
                                                                source.GetSettings())
                                            : source.GetSettings()))
            throw std::runtime_error("원본 씬과 로컬 씬의 설정을 함께 적용할 수 없습니다: " +
                                     reference.path);
    if (!source.SerializeToString(reference.baseline))
        throw std::runtime_error("참조된 씬의 기준 상태를 저장할 수 없습니다.");
    reference.loaded = true;
    reference.suspended.clear();
    std::erase_if(mapping, [&](const auto& item) {
        return !target.IsAlive(item.second) || !IsDescendant(target, item.second, root);
    });
    WriteMap(reference, mapping);
    target.GetComponent<SceneReferenceComponent>(root) = std::move(reference);
    PruneMaps(target);
}

std::shared_ptr<Scene> SceneManager::State::LoadResolved(const fs::path& requested,
                                                         LoadContext& context,
                                                         const fs::path& spriteAssetRoot,
                                                         std::string* validated,
                                                         const std::string* candidate) {
    const auto path = Canonical(requested);
    if (context.stack.size() >= MaxDepth)
        throw std::runtime_error("씬 참조의 중첩 한도 16단계를 넘었습니다.");
    for (const auto& ancestor : context.stack)
        if (SamePath(ancestor, path))
            throw std::runtime_error("씬 참조에 순환 관계가 있습니다: " + Utf8(path));
    context.stack.push_back(path);
    try {
        auto result = std::make_shared<Scene>();
        const auto decode = [&](const std::string& data) {
            return result->DeserializeWithSource(data, Utf8(path), Utf8(spriteAssetRoot));
        };
        if (!(candidate ? decode(*candidate) : decode(Read(path, context))))
            throw std::runtime_error("씬 파일 형식이 올바르지 않습니다: " + Utf8(path) + " " +
                                     result->GetLastSerializationError());
        if (PrefabLibrary::IsPrefabPath(path) && result->GetChildren(0).size() != 1)
            throw std::runtime_error("프리팹은 최상위 오브젝트 하나를 포함해야 합니다.");
        result->SetSourcePath(Utf8(path));
        if (!spriteAssetRoot.empty()) {
            for (auto entity : result->GetEntities()) {
                auto* sprite = entity.TryGetComponent<SpriteRendererComponent>();
                if (sprite && !sprite->texturePath.empty() &&
                    Path(sprite->texturePath).is_relative())
                    sprite->texturePath =
                        Utf8(Canonical(spriteAssetRoot / Path(sprite->texturePath)));
            }
        }
        RewritePaths(*result, path, nullptr);
        ValidateInheritance(*result);
        for (const auto root : ReferenceRoots(*result)) {
            if (!result->IsAlive(root))
                continue;
            const auto reference = result->GetComponent<SceneReferenceComponent>(root);
            if (HasReferenceAncestor(*result, root) || !reference.loaded)
                continue;
            if (++context.references > MaxReferences)
                throw std::runtime_error("씬 참조 수가 128개를 넘었습니다.");
            const auto source = LoadResolved(Path(reference.path), context);
            RefreshOne(*result, root, *source);
        }
        std::string verify;
        if (result->GetEntityCount() > MaxEntities || !result->SerializeToString(verify))
            throw std::runtime_error("합성 씬이 저장 가능한 크기 한도를 넘었습니다.");
        if (validated)
            *validated = std::move(verify);
        context.stack.pop_back();
        return result;
    } catch (...) {
        context.stack.pop_back();
        throw;
    }
}

SceneLoadResult SceneManager::State::LoadTop(const fs::path& requested, bool preload,
                                             std::optional<uint64> submittedGeneration) {
    try {
        uint64 currentGeneration = 0;
        {
            std::lock_guard lock(mutex);
            currentGeneration = submittedGeneration.value_or(generation);
        }
        const auto path = Canonical(requested);
        const auto key = Utf8(path);
        if (!preload) {
            CacheEntry candidate;
            {
                std::lock_guard lock(mutex);
                if (const auto found = preloadCache.find(key); found != preloadCache.end()) {
                    candidate = found->second;
                    found->second.used = ++sequence;
                }
            }
            if (!candidate.data.empty() && std::all_of(candidate.dependencies.begin(),
                                                       candidate.dependencies.end(), Matches)) {
                auto scene = std::make_shared<Scene>();
                if (scene->DeserializeFromString(candidate.data)) {
                    scene->SetSourcePath(key);
                    if (candidate.assets)
                        scene->preparedAssets_[0] = std::move(candidate.assets);
                    else if (submittedGeneration)
                        scene->PrepareRenderAssets();
                    return {std::move(scene), {}};
                }
            }
        }
        LoadContext context;
        context.force = preload;
        context.cacheGeneration = currentGeneration;
        std::string snapshot;
        auto scene = LoadResolved(path, context, {}, preload ? &snapshot : nullptr);
        if (submittedGeneration)
            scene->PrepareRenderAssets();
        if (preload) {
            auto assets = scene->preparedAssets_.find(0);
            Store(preloadCache, key, std::move(snapshot), std::move(context.dependencies),
                  currentGeneration,
                  assets == scene->preparedAssets_.end() ? nullptr : assets->second);
        }
        return {std::move(scene), {}};
    } catch (const std::exception& error) {
        return {nullptr, error.what()};
    } catch (...) {
        return {nullptr, "씬 로드 중 알 수 없는 오류가 발생했습니다."};
    }
}

SceneManager::SceneManager() : state_(std::make_shared<State>()) {}

SceneManager::~SceneManager() = default;

SceneLoadResult SceneManager::Load(const fs::path& path) {
    return state_->LoadTop(path, false);
}

SceneLoadResult SceneManager::LoadWithSpriteAssetRoot(const fs::path& path,
                                                      const fs::path& assetRoot) {
    try {
        const auto directory = Canonical(assetRoot);
        if (!fs::is_directory(directory))
            return {nullptr, "스프라이트 에셋 폴더를 찾을 수 없습니다: " + Utf8(directory)};
        LoadContext context;
        return {state_->LoadResolved(path, context, directory), {}};
    } catch (const std::exception& error) {
        return {nullptr, error.what()};
    }
}

std::shared_ptr<Scene> SceneManager::Load(const fs::path& path, std::string& error) {
    auto result = Load(path);
    error = std::move(result.error);
    return std::move(result.scene);
}

std::future<SceneLoadResult> SceneManager::LoadAsync(const fs::path& path) {
    return LoadAsyncImpl(path, false);
}

std::future<SceneLoadResult> SceneManager::PreloadAsync(const fs::path& path) {
    return LoadAsyncImpl(path, true);
}

std::future<SceneLoadResult> SceneManager::LoadAsyncImpl(const fs::path& path, bool preload) {
    auto promise = std::make_shared<std::promise<SceneLoadResult>>();
    auto future = promise->get_future();
    fs::path submitted;
    try {
        if (path.native().find(fs::path::value_type{}) != fs::path::string_type::npos)
            throw std::runtime_error("씬 경로에 NUL 문자를 사용할 수 없습니다.");
        submitted = fs::absolute(path).lexically_normal();
    } catch (const std::exception& error) {
        promise->set_value({nullptr, error.what()});
        return future;
    }
    const auto state = state_;
    uint64 submittedGeneration = 0;
    {
        std::lock_guard lock(state->mutex);
        submittedGeneration = state->generation;
    }
    auto rejected = state->Submit(
        [state, submitted = std::move(submitted), promise, submittedGeneration, preload] {
            auto result = state->LoadTop(submitted, preload, submittedGeneration);
            --state->activeJobs;
            promise->set_value(std::move(result));
        });
    if (rejected)
        promise->set_value(std::move(*rejected));
    return future;
}

std::future<SceneManager::StreamLoad>
SceneManager::LoadStreamAsync(fs::path path, uint32 root,
                              const SceneReferenceComponent& reference) {
    auto promise = std::make_shared<std::promise<StreamLoad>>();
    auto future = promise->get_future();
    const auto state = state_;
    uint64 generation;
    {
        std::lock_guard lock(state->mutex);
        generation = state->generation;
    }
    StreamLoad result;
    if (reference.mode != SceneReferenceMode::Inherited && !reference.suspended.empty() &&
        !reference.baseline.empty()) {
        result.baseline = reference.baseline;
        result.suspended = reference.suspended;
    }
    auto rejected = state->Submit([state, promise, path = std::move(path), root, generation,
                                   result = std::move(result)]() mutable {
        try {
            result.source = state->LoadTop(path, false, generation);
            std::string current;
            if (result.source && !result.baseline.empty() &&
                result.source.scene->SerializeToString(current) && current == result.baseline) {
                auto prepared = std::make_shared<Scene>();
                if (prepared->DeserializeFromString(result.suspended) && prepared->IsAlive(root))
                    result.prepared = std::move(prepared);
            }
            if (!result.prepared) {
                result.baseline.clear();
                result.suspended.clear();
            }
        } catch (...) {
            result.prepared.reset();
        }
        --state->activeJobs;
        promise->set_value(std::move(result));
    });
    if (rejected) {
        StreamLoad failure;
        failure.source = std::move(*rejected);
        promise->set_value(std::move(failure));
    }
    return future;
}

bool SceneManager::Preload(const fs::path& path, std::string& error) {
    const auto result = state_->LoadTop(path, true);
    error = result.error;
    return static_cast<bool>(result);
}

bool SceneManager::IsPreloaded(const fs::path& path) const {
    try {
        const auto key = Utf8(Canonical(path));
        std::vector<Stamp> dependencies;
        {
            std::lock_guard lock(state_->mutex);
            const auto found = state_->preloadCache.find(key);
            if (found == state_->preloadCache.end())
                return false;
            dependencies = found->second.dependencies;
        }
        return std::all_of(dependencies.begin(), dependencies.end(), Matches);
    } catch (...) {
        return false;
    }
}

bool SceneManager::Unload(const fs::path& path) {
    try {
        const auto canonical = Canonical(path);
        std::lock_guard lock(state_->mutex);
        ++state_->generation;
        bool removed = false;
        for (auto* cache : {&state_->rawCache, &state_->preloadCache})
            for (auto it = cache->begin(); it != cache->end();) {
                const bool contains =
                    it->first == Utf8(canonical) ||
                    std::any_of(it->second.dependencies.begin(), it->second.dependencies.end(),
                                [&](const auto& dependency) {
                                    return SamePath(dependency.path, canonical);
                                });
                if (contains) {
                    state_->cacheBytes -= it->second.data.size();
                    it = cache->erase(it);
                    removed = true;
                } else
                    ++it;
            }
        return removed;
    } catch (...) {
        return false;
    }
}

void SceneManager::ClearCache() {
    std::lock_guard lock(state_->mutex);
    ++state_->generation;
    state_->cacheBytes = 0;
    state_->rawCache.clear();
    state_->preloadCache.clear();
}

uint32 SceneManager::AddSceneInstance(Scene& target, const fs::path& path, SceneReferenceMode mode,
                                      std::string& error, uint32 parent) {
    error.clear();
    try {
        if (mode != SceneReferenceMode::Nested && mode != SceneReferenceMode::Inherited &&
            mode != SceneReferenceMode::Additive)
            throw std::runtime_error("씬 참조 방식이 올바르지 않습니다.");
        if (parent != 0 && !target.IsAlive(parent))
            throw std::runtime_error("씬 인스턴스의 부모를 찾을 수 없습니다.");
        if (mode == SceneReferenceMode::Inherited) {
            if (parent != 0)
                throw std::runtime_error("상속 씬의 기준은 최상위에 배치해야 합니다.");
            for (const auto root : ReferenceRoots(target))
                if (!HasReferenceAncestor(target, root) &&
                    target.GetComponent<SceneReferenceComponent>(root).mode == mode)
                    throw std::runtime_error("상속 씬의 기준은 하나만 지정할 수 있습니다.");
        }
        auto context = ContextFor(target);
        {
            std::lock_guard lock(state_->mutex);
            context.cacheGeneration = state_->generation;
        }
        const auto sourcePath = Canonical(path, Path(target.GetSourcePath()));
        auto source = state_->LoadResolved(sourcePath, context);
        auto staged = CloneForComposition(target);
        const auto root = staged->CreateEntity(Utf8(sourcePath.stem())).GetId();
        auto& hierarchy = staged->AddComponent<HierarchyComponent>(root);
        hierarchy.group = true;
        hierarchy.parent = parent;
        SceneReferenceComponent reference;
        reference.path = Utf8(sourcePath);
        reference.mode = mode;
        staged->AddComponent<SceneReferenceComponent>(root, std::move(reference));
        state_->RefreshOne(*staged, root, *source);
        CommitComposition(target, *staged);
        return root;
    } catch (const std::exception& failure) {
        error = failure.what();
        return 0;
    }
}

bool SceneManager::RefreshInstances(Scene& target, std::string& error) {
    error.clear();
    try {
        const auto roots = ReferenceRoots(target);
        if (std::none_of(roots.begin(), roots.end(), [&](uint32 root) {
                return target.GetComponent<SceneReferenceComponent>(root).loaded;
            }))
            return true;
        auto context = ContextFor(target);
        {
            std::lock_guard lock(state_->mutex);
            context.cacheGeneration = state_->generation;
        }
        auto staged = CloneForComposition(target);
        for (const auto root : ReferenceRoots(*staged)) {
            if (!staged->IsAlive(root))
                continue;
            const auto reference = staged->GetComponent<SceneReferenceComponent>(root);
            if (!reference.loaded)
                continue;
            if (++context.references > MaxReferences)
                throw std::runtime_error("씬 참조 수가 128개를 넘었습니다.");
            auto source = state_->LoadResolved(
                Canonical(Path(reference.path), Path(target.GetSourcePath())), context);
            state_->RefreshOne(*staged, root, *source);
        }
        CommitComposition(target, *staged);
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool SceneManager::RefreshInstance(Scene& target, uint32 root, std::string& error) {
    error.clear();
    try {
        const auto* reference = target.TryGetComponent<SceneReferenceComponent>(root);
        if (!reference)
            throw std::runtime_error("씬 참조 루트를 선택해 주세요.");
        auto context = ContextFor(target);
        {
            std::lock_guard lock(state_->mutex);
            context.cacheGeneration = state_->generation;
        }
        const auto path = Canonical(Path(reference->path), Path(target.GetSourcePath()));
        auto source = state_->LoadResolved(path, context);
        auto staged = CloneForComposition(target);
        state_->RefreshOne(*staged, root, *source);
        CommitComposition(target, *staged);
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool SceneManager::RevertInstance(Scene& target, uint32 root, std::string& error) {
    error.clear();
    try {
        const auto* reference = target.TryGetComponent<SceneReferenceComponent>(root);
        if (!reference)
            throw std::runtime_error("씬 참조 루트를 선택해 주세요.");
        auto context = ContextFor(target);
        {
            std::lock_guard lock(state_->mutex);
            context.cacheGeneration = state_->generation;
        }
        const auto path = Canonical(Path(reference->path), Path(target.GetSourcePath()));
        auto source = state_->LoadResolved(path, context);
        auto staged = CloneForComposition(target);
        state_->RefreshOne(*staged, root, *source, true);
        CommitComposition(target, *staged);
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

void SceneManager::RestoreSubtree(Scene& target, uint32 root, Scene* prepared) {
    auto reference = target.GetComponent<SceneReferenceComponent>(root);
    if (reference.suspended.empty())
        return;
    Scene decoded;
    if (!prepared && !decoded.DeserializeFromString(reference.suspended))
        throw std::runtime_error("언로드된 씬 상태를 복원할 수 없습니다.");
    auto& snapshot = prepared ? *prepared : decoded;
    if (!snapshot.IsAlive(root))
        throw std::runtime_error("언로드된 씬 상태를 복원할 수 없습니다.");
    const auto mapping = target.ImportEntitiesInternal(snapshot, {root}, 0, false, true);
    if (mapping.empty())
        throw std::runtime_error("언로드된 씬 상태를 복원할 수 없습니다.");
    const auto newRoot = mapping.at(root);
    const auto restoredReference = target.GetComponent<SceneReferenceComponent>(newRoot);
    auto rebasedAnchors = mapping;
    rebasedAnchors[root] = root;
    for (auto parent = target.GetParent(root); parent; parent = target.GetParent(parent))
        rebasedAnchors.emplace(parent, parent);
    for (const auto& [old, local] : mapping) {
        if (old == root)
            continue;
        if (auto* nested = target.TryGetComponent<SceneReferenceComponent>(local))
            RebaseSuspended(target, *nested, old, rebasedAnchors, nullptr);
        if (const auto identity = snapshot.referenceIdentities_.find(old);
            identity != snapshot.referenceIdentities_.end() &&
            !target.SetReferenceIdentity(local, identity->second))
            throw std::runtime_error("씬 스트리밍 참조 ID가 중복되었습니다.");
        const auto* saved = snapshot.TryGetComponent<ScriptComponent>(old);
        if (!saved)
            continue;
        auto& script = target.GetComponent<ScriptComponent>(local);
        for (const auto& [name, value] : saved->fields) {
            const auto* link = std::get_if<ScriptEntityReference>(&value);
            if (!link || (!link->identity && link->id != root))
                continue;
            const auto mapped = mapping.find(link->id);
            script.fields.at(name) =
                ScriptEntityReference{link->id == root          ? root
                                      : mapped == mapping.end() ? link->id
                                                                : mapped->second,
                                      link->identity};
        }
    }
    // These already-validated subtrees keep their local transforms. SetParent would detach their
    // provenance while they temporarily leave the imported placeholder; publish the complete
    // hierarchy and mapping together instead.
    for (const auto child : target.GetChildren(newRoot))
        target.GetComponent<HierarchyComponent>(child).parent = root;
    for (const auto& [old, local] : mapping) {
        if (old == root)
            continue;
        if (const auto* saved = snapshot.TryGetComponent<InstanceSourceComponent>(old);
            saved && rebasedAnchors.contains(saved->instanceRoot) &&
            IsDescendant(target, local, rebasedAnchors.at(saved->instanceRoot))) {
            auto* origin = target.TryGetComponent<InstanceSourceComponent>(local);
            if (!origin)
                origin = &target.AddComponent<InstanceSourceComponent>(local);
            *origin = {rebasedAnchors.at(saved->instanceRoot), saved->sourceEntity};
        }
    }
    // An inner streamed instance also belongs to its outer instance's mapping. Restore those
    // associations after new local IDs have been allocated, preserving nested reload behavior.
    for (auto entity : snapshot.GetEntities()) {
        if (mapping.contains(entity.GetId()))
            continue;
        const auto* saved = entity.TryGetComponent<SceneReferenceComponent>();
        auto* ancestor = target.TryGetComponent<SceneReferenceComponent>(entity.GetId());
        if (!saved || !ancestor || !IsDescendant(target, root, entity.GetId()))
            continue;
        auto ancestorMap = ReadMap(*ancestor);
        for (const auto& [source, oldLocal] : saved->entityMap)
            if (const auto found = mapping.find(oldLocal); found != mapping.end())
                ancestorMap.try_emplace(source, oldLocal == root ? root : found->second);
        WriteMap(*ancestor, ancestorMap);
    }
    target.DestroyEntity(Entity(newRoot, &target));
    reference.entityMap = restoredReference.entityMap;
    reference.suspended.clear();
    reference.loaded = true;
    target.GetComponent<SceneReferenceComponent>(root) = std::move(reference);
    PruneMaps(target);
}

void SceneManager::UnloadSubtree(Scene& target, uint32 root, bool isolated) {
    auto& reference = target.GetComponent<SceneReferenceComponent>(root);
    if (!reference.loaded)
        return;
    std::string suspended;
    if (isolated) {
        reference.suspended.clear();
        if (!target.SerializeToString(suspended))
            throw std::runtime_error("언로드할 씬의 상태를 보관할 수 없습니다.");
    } else {
        Scene snapshot;
        std::unordered_set<uint32> anchors;
        target.StageRegion(snapshot, {root}, anchors);
        snapshot.GetComponent<SceneReferenceComponent>(root).suspended.clear();
        if (!snapshot.SerializeToString(suspended))
            throw std::runtime_error("언로드할 씬의 상태를 보관할 수 없습니다.");
    }
    target.DestroySubtrees(target.GetChildren(root));
    reference.suspended = std::move(suspended);
    reference.loaded = false;
    reference.entityMap.clear();
}

SceneStreamingStats SceneManager::ApplyStreaming(Scene& target, const std::vector<uint32>& unloads,
                                                 const std::vector<StreamRegion>& loads) {
    auto roots = unloads;
    for (const auto& [root, load] : loads)
        roots.push_back(root);
    Scene staged;
    std::unordered_set<uint32> anchors;
    target.StageRegion(staged, roots, anchors);
    auto affected = staged.entities_;
    for (const auto id : anchors)
        affected.erase(id);
    auto references = target.PrepareRegionReferences(staged, affected);
    auto assets = target.preparedAssets_;
    SceneStreamingStats stats;
    for (const auto root : unloads)
        if (staged.IsAlive(root)) {
            UnloadSubtree(staged, root, unloads.size() == 1 && loads.empty());
            assets.erase(root);
            ++stats.unloadedRegions;
        }
    for (const auto& [root, load] : loads)
        if (staged.IsAlive(root)) {
            const auto& reference = staged.GetComponent<SceneReferenceComponent>(root);
            if (reference.mode != SceneReferenceMode::Inherited && !reference.loaded &&
                load.prepared && reference.suspended == load.suspended &&
                reference.baseline == load.baseline)
                RestoreSubtree(staged, root, load.prepared.get());
            else
                state_->RefreshOne(staged, root, *load.source.scene);
            const auto& prepared = load.source.scene->preparedAssets_;
            if (const auto batch = prepared.find(0); batch != prepared.end())
                assets[root] = batch->second;
            else
                assets.erase(root);
            ++stats.loadedRegions;
        }
    std::erase_if(assets, [&](const auto& entry) {
        return affected.contains(entry.first) && !staged.IsAlive(entry.first);
    });
    if (!target.CommitRegion(staged, anchors, affected, references))
        throw std::runtime_error("씬 스트리밍 상태를 적용할 수 없습니다.");
    target.preparedAssets_.swap(assets);
    return stats;
}

bool SceneManager::UnloadInstance(Scene& target, uint32 root, std::string& error) {
    error.clear();
    try {
        const auto* reference = target.TryGetComponent<SceneReferenceComponent>(root);
        if (!reference)
            throw std::runtime_error("씬 참조 루트를 선택해 주세요.");
        if (!reference->loaded)
            return true;
        ApplyStreaming(target, {root}, {});
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool SceneManager::ConfigureStreaming(Scene& target, uint32 root, Vec2 center, float loadRadius,
                                      float unloadRadius, std::string& error) {
    error.clear();
    try {
        if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(loadRadius) ||
            !std::isfinite(unloadRadius) || loadRadius < 0 || unloadRadius < loadRadius ||
            unloadRadius > 1000000 || (loadRadius == 0 && unloadRadius != 0))
            throw std::runtime_error(
                "스트리밍 반경은 0 이상이며 언로드 반경은 로드 반경 이상이어야 합니다.");
        if (!target.HasComponent<SceneReferenceComponent>(root))
            throw std::runtime_error("씬 참조 루트를 선택해 주세요.");
        auto& reference = target.GetComponent<SceneReferenceComponent>(root);
        reference.streamCenter = center;
        reference.streamCenterZ.reset();
        reference.streamLoadRadius = loadRadius;
        reference.streamUnloadRadius = unloadRadius;
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool SceneManager::ConfigureStreaming3D(Scene& target, uint32 root, Vec3 center, float loadRadius,
                                        float unloadRadius, std::string& error) {
    if (!std::isfinite(center.z)) {
        error = "스트리밍 중심의 Z 좌표가 올바르지 않습니다.";
        return false;
    }
    if (!ConfigureStreaming(target, root, {center.x, center.y}, loadRadius, unloadRadius, error))
        return false;
    target.GetComponent<SceneReferenceComponent>(root).streamCenterZ = center.z;
    return true;
}

bool SceneManager::UpdateStreaming(Scene& target, Vec2 observer, std::string& error,
                                   bool* changed) {
    return UpdateStreamingImpl(target, {observer.x, observer.y, 0}, false, {}, error, changed);
}

bool SceneManager::UpdateStreaming3D(Scene& target, Vec3 observer, std::string& error,
                                     bool* changed, Vec3 lookAhead) {
    return UpdateStreamingImpl(target, observer, true, lookAhead, error, changed);
}

bool SceneManager::UpdateStreamingImpl(Scene& target, Vec3 observer, bool spatial, Vec3 lookAhead,
                                       std::string& error, bool* changed) {
    error.clear();
    auto& stats = state_->streamingStats;
    stats = {};
    if (changed)
        *changed = false;
    try {
        const auto finite = [](Vec3 v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        if (!finite(observer) || !finite(observer + lookAhead))
            throw std::runtime_error("스트리밍 관찰 좌표가 올바르지 않습니다.");
        if (spatial) {
            const auto& lifetime = target.lifetime_;
            if (lookAhead.Dot(lookAhead) == 0 && state_->observerLifetime.lock() == lifetime) {
                const auto movement = observer - state_->lastObserver;
                const auto length = std::hypot(movement.x, movement.y, movement.z);
                if (length > 0 && length < 100)
                    lookAhead = movement * std::min(2.0, 25 / length);
            }
            state_->observerLifetime = lifetime;
            state_->lastObserver = observer;
        }
        const auto predicted = observer + lookAhead;
        std::erase_if(state_->streams, [&](const auto& job) {
            return job.lifetime.expired() ||
                   (job.owner == &target &&
                    !target.HasComponent<SceneReferenceComponent>(job.root));
        });
        std::erase_if(state_->failedStreams, [&](const auto& failure) {
            return failure.lifetime.expired() ||
                   (failure.owner == &target &&
                    !target.HasComponent<SceneReferenceComponent>(failure.root));
        });
        std::vector<uint32> unloads;
        std::vector<StreamRegion> loads;
        size_t scheduledEntities = 0;
        const auto now = std::chrono::steady_clock::now();
        const auto schedule = [&](size_t entities) {
            const auto count = unloads.size() + loads.size();
            if (count >= MaxStreamRegionsPerUpdate ||
                (count && scheduledEntities + entities > TargetStreamEntitiesPerUpdate))
                return false;
            scheduledEntities += entities;
            return true;
        };
        const auto distanceSquared = [](const SceneReferenceComponent& reference, Vec3 point) {
            const auto dx = reference.streamCenter.x - point.x;
            const auto dy = reference.streamCenter.y - point.y;
            const auto dz = reference.streamCenterZ ? *reference.streamCenterZ - point.z : 0;
            return dx * dx + dy * dy + dz * dz;
        };
        auto roots = ReferenceRoots(target);
        if (spatial)
            std::stable_sort(roots.begin(), roots.end(), [&](uint32 first, uint32 second) {
                const auto priority = [&](uint32 id) {
                    const auto& reference = target.GetComponent<SceneReferenceComponent>(id);
                    return distanceSquared(reference,
                                           reference.streamCenterZ ? predicted : observer);
                };
                return priority(first) < priority(second);
            });
        for (const auto root : roots) {
            const auto& reference = target.GetComponent<SceneReferenceComponent>(root);
            if (!spatial && reference.streamCenterZ)
                continue;
            const auto streamMatches = [&](const auto& job) {
                return job.owner == &target && job.root == root;
            };
            const double distance = distanceSquared(reference, observer);
            const bool enabled = reference.streamLoadRadius > 0;
            const auto loadRadiusSquared = reference.streamLoadRadius * reference.streamLoadRadius;
            const auto unloadRadiusSquared =
                reference.streamUnloadRadius * reference.streamUnloadRadius;
            const bool inside =
                enabled && (distance <= loadRadiusSquared ||
                            (reference.streamCenterZ && distance <= unloadRadiusSquared &&
                             distanceSquared(reference, predicted) <= loadRadiusSquared));
            const bool outside = enabled && distance > unloadRadiusSquared;
            if (!enabled || (!reference.loaded && !inside)) {
                std::erase_if(state_->streams, streamMatches);
                std::erase_if(state_->failedStreams, streamMatches);
                continue;
            }
            if (reference.loaded) {
                std::erase_if(state_->streams, streamMatches);
                const auto failed = std::find_if(state_->failedStreams.begin(),
                                                 state_->failedStreams.end(), streamMatches);
                const bool retryLater = outside && failed != state_->failedStreams.end() &&
                                        failed->unloading && failed->path == reference.path &&
                                        now < failed->retry;
                if (!retryLater)
                    std::erase_if(state_->failedStreams, streamMatches);
                if (outside && !retryLater && schedule(reference.entityMap.size()))
                    unloads.push_back(root);
                continue;
            }
            fs::path path;
            try {
                path = Canonical(Path(reference.path), Path(target.GetSourcePath()));
            } catch (const std::exception& failure) {
                std::erase_if(state_->streams, streamMatches);
                if (error.empty())
                    error = failure.what();
                continue;
            }
            const auto pathText = Utf8(path);
            auto pending =
                std::find_if(state_->streams.begin(), state_->streams.end(), streamMatches);
            if (pending != state_->streams.end() && pending->path != pathText) {
                state_->streams.erase(pending);
                pending = state_->streams.end();
            }
            if (pending == state_->streams.end()) {
                const auto failed = std::find_if(state_->failedStreams.begin(),
                                                 state_->failedStreams.end(), streamMatches);
                if (failed != state_->failedStreams.end() && !failed->unloading &&
                    failed->path == pathText && now < failed->retry)
                    continue;
                std::erase_if(state_->failedStreams, streamMatches);
                if (state_->activeJobs.load() >= MaxConcurrentLoads ||
                    !state_->ReserveStreamSlot(target))
                    continue;
                state_->streams.push_back({&target,
                                           target.lifetime_,
                                           root,
                                           pathText,
                                           LoadStreamAsync(path, root, reference),
                                           {}});
                continue;
            }
            const auto defer = [&](const std::string& reason) {
                state_->failedStreams.push_back(
                    {&target, target.lifetime_, root, pathText, now + std::chrono::seconds(3)});
                if (error.empty())
                    error = reason;
            };
            if (!pending->ready) {
                if (pending->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                    continue;
                try {
                    auto loaded = pending->future.get();
                    if (!loaded.source) {
                        if (!loaded.source.retryable)
                            defer(loaded.source.error);
                        state_->streams.erase(pending);
                        continue;
                    }
                    if (!target.GetSourcePath().empty()) {
                        const auto origin = Canonical(Path(target.GetSourcePath()));
                        const auto dependencies = ReferenceRoots(*loaded.source.scene);
                        const bool cyclic =
                            SamePath(origin, path) ||
                            std::any_of(dependencies.begin(), dependencies.end(), [&](uint32 id) {
                                return SamePath(
                                    origin,
                                    Canonical(Path(loaded.source.scene
                                                       ->GetComponent<SceneReferenceComponent>(id)
                                                       .path)));
                            });
                        if (cyclic)
                            throw std::runtime_error("씬 스트리밍 참조에 순환 관계가 있습니다.");
                    }
                    pending->ready = std::move(loaded);
                } catch (const std::exception& failure) {
                    state_->streams.erase(pending);
                    defer(failure.what());
                    continue;
                }
            }
            if (!schedule(pending->ready->source.scene->GetEntityCount()))
                continue;
            loads.push_back({root, std::move(*pending->ready)});
            state_->streams.erase(pending);
        }
        if (loads.empty() && unloads.empty())
            return error.empty();
        const auto startApply = std::chrono::steady_clock::now();
        try {
            stats = ApplyStreaming(target, unloads, loads);
            if (changed)
                *changed = true;
        } catch (const std::exception&) {
            const auto applyOne = [&](uint32 root, const StreamLoad* source) {
                if (!target.HasComponent<SceneReferenceComponent>(root))
                    return;
                try {
                    const auto applied = source ? ApplyStreaming(target, {}, {{root, *source}})
                                                : ApplyStreaming(target, {root}, {});
                    stats.loadedRegions += applied.loadedRegions;
                    stats.unloadedRegions += applied.unloadedRegions;
                    if (changed)
                        *changed = true;
                } catch (const std::exception& failure) {
                    if (error.empty())
                        error = failure.what();
                    const auto& reference = target.GetComponent<SceneReferenceComponent>(root);
                    state_->failedStreams.push_back(
                        {&target, target.lifetime_, root,
                         source ? source->source.scene->GetSourcePath() : reference.path,
                         now + std::chrono::seconds(3), !source});
                }
            };
            for (const auto root : unloads)
                applyOne(root, nullptr);
            for (const auto& [root, source] : loads)
                applyOne(root, &source);
        }
        stats.applyTimeMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startApply)
                .count();
        return error.empty();
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

SceneStreamingStats SceneManager::GetStreamingStats() const {
    return state_->streamingStats;
}

bool SceneManager::ValidateForLoad(const fs::path& targetPath, const std::string& serialized,
                                   std::string& error) {
    error.clear();
    try {
        if (serialized.size() > MaxFileBytes)
            throw std::runtime_error("씬 파일이 읽기 한도 64 MiB를 넘었습니다.");
        LoadContext context;
        context.bytes = serialized.size();
        State{}.LoadResolved(targetPath, context, {}, nullptr, &serialized);
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool SceneManager::Save(Scene& scene, const fs::path& targetPath, const fs::path& previousPath,
                        std::string& error) {
    error.clear();
    try {
        const auto destination = Canonical(targetPath);
        const auto owner = !previousPath.empty()            ? Canonical(previousPath)
                           : !scene.GetSourcePath().empty() ? Canonical(Path(scene.GetSourcePath()))
                                                            : fs::path{};
        ValidateInheritance(scene);
        std::vector<fs::path> dependencies{destination};
        std::uintmax_t bytes = 0;
        size_t references = 0;
        std::set<std::string> validated;
        CheckSaveDependencies(scene, owner, dependencies, bytes, references, validated);
        auto diskCopy = CloneAuthoredScene(scene);
        RewritePaths(*diskCopy, owner, &destination);
        if (!diskCopy->Serialize(Utf8(destination), nullptr, SceneSaveMode::RequireLoadable)) {
            error = Scene::GetLastSaveError();
            if (error.empty())
                error = "씬 파일을 저장할 수 없습니다.";
            return false;
        }
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

SceneLoadResult::operator bool() const noexcept {
    return scene != nullptr;
}
} // namespace LuxEngine
