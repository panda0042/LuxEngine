#include "Forge/LuxForgeApi.h"
#include "LuxVirtualShadowPages.hpp"
#include "RHI/RenderBackend.hpp"
#include "RHI/TextureMipChain.hpp"
#include "ShadowProjection.hpp"
#include <LuxEngine/Assets/AssetManager.hpp>
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Core/Log.hpp>
#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cfloat>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

namespace LuxEngine {
namespace {
bool FiniteVertexColor(const Vec4& color) {
    return std::isfinite(color.x) && std::isfinite(color.y) && std::isfinite(color.z) &&
           std::isfinite(color.w);
}

bool FitsGpuVector(Vec3 value) {
    constexpr auto limit = std::numeric_limits<float>::max();
    return std::abs(value.x) <= limit && std::abs(value.y) <= limit && std::abs(value.z) <= limit;
}

bool FitsGpuUV(Vec2 value) {
    constexpr auto limit = std::numeric_limits<float>::max();
    return std::abs(value.x) <= limit && std::abs(value.y) <= limit;
}

bool ValidCoastalOptics(const CoastalWaterFrame& frame, double cameraY) {
    const auto& optics = frame.optics;
    const auto validSpectrum = [](Vec3 v) {
        return FitsGpuVector(v) && std::min({v.x, v.y, v.z}) >= 0 &&
               std::max({v.x, v.y, v.z}) <= 65504;
    };
    const double relative = *frame.shorelineLevel - cameraY;
    return FitsGpuVector({relative, relative + optics.cameraWaveHeight, optics.cameraWaveHeight}) &&
           validSpectrum(optics.extinction) && validSpectrum(optics.scatterColor) &&
           FitsGpuVector({optics.cameraSlope.x, 0, optics.cameraSlope.y});
}

const ModelMaterial* SubmeshMaterial(const ModelAsset& model, const ModelSubmesh& part) {
    return part.material >= 0 && static_cast<size_t>(part.material) < model.materials.size()
               ? &model.materials[static_cast<size_t>(part.material)]
               : nullptr;
}

template <class Draw>
bool DrawGltfParts(const Ref<ModelAsset>& model, const Mat4& transform, int32 submesh, Draw draw) {
    if (submesh >= 0 || !model || model->submeshes.empty())
        return draw(transform, std::max(0, submesh));
    bool submitted = false;
    for (size_t index = 0; index < model->submeshes.size(); ++index) {
        const auto node = model->submeshes[index].node;
        if (node < model->nodes.size())
            submitted |=
                draw(transform * model->nodes[node].worldTransform, static_cast<int32>(index));
    }
    return submitted;
}

Mat4 ViewProjection(const Mat4& projection, const Mat4& view) {
    const auto matrix = projection * view;
    if (!std::all_of(std::begin(matrix.elements), std::end(matrix.elements),
                     [](double value) { return std::isfinite(value); }))
        throw std::invalid_argument("View-projection exceeds the representable range");
    return matrix;
}

TextureSampling BaseColorSampling(const Material3D& material) {
    auto sampling = material.textureSampling;
    if (material.alphaMode == MaterialAlphaMode::Opaque &&
        sampling.mipSemantic == TextureMipSemantic::Default && !sampling.normalMap)
        sampling.mipSemantic = TextureMipSemantic::OpaqueColor;
    return sampling;
}

bool IntersectsPointShadow(const GpuPointLight& light, const Mat4& model, Vec3 lower, Vec3 upper,
                           Vec3 camera) {
    const Vec3 half = (upper - lower) * .5;
    const Vec3 center = model.TransformPoint(lower + half) - (light.position - camera);
    const auto x = model.TransformDirection({half.x, 0, 0});
    const auto y = model.TransformDirection({0, half.y, 0});
    const auto z = model.TransformDirection({0, 0, half.z});
    const Vec3 delta{
        std::max(0., std::abs(center.x) - std::abs(x.x) - std::abs(y.x) - std::abs(z.x)),
        std::max(0., std::abs(center.y) - std::abs(x.y) - std::abs(y.y) - std::abs(z.y)),
        std::max(0., std::abs(center.z) - std::abs(x.z) - std::abs(y.z) - std::abs(z.z))};
    return delta.Dot(delta) <= double(light.radius) * light.radius;
}

float AlphaMaskCutoff(const Material3D& material) {
    if (material.alphaMode != MaterialAlphaMode::Mask || material.alphaCutoff <= 0 ||
        material.albedoColor.w <= 0)
        return 0;
    const float cutoff = material.alphaCutoff / material.albedoColor.w;
    return cutoff <= 1 ? std::ceil(cutoff * 255.f) / 255.f : 0;
}

constexpr size_t MaxSceneSubmissions = 65536;
constexpr size_t MaxShadowOnlySubmissions = 16384;
constexpr std::array<Vec2, 6> CubeFaceUv{{{0, 1}, {1, 1}, {1, 0}, {0, 1}, {1, 0}, {0, 0}}};

void ExtendBounds(Vec3& minimum, Vec3& maximum, const Vec3& position) {
    minimum = {std::min(minimum.x, position.x), std::min(minimum.y, position.y),
               std::min(minimum.z, position.z)};
    maximum = {std::max(maximum.x, position.x), std::max(maximum.y, position.y),
               std::max(maximum.z, position.z)};
}

// Entry cap of the mesh and texture caches. The byte budgets do the real limiting; a
// small cap (it was 32) made scenes with more unique assets evict and re-upload every frame (#35).
constexpr size_t MaxCachedAssets = 4096;

template <typename Cache>
bool MakeCacheRoom(Cache& cache, typename Cache::iterator current, size_t& used, size_t bytes,
                   size_t budget) {
    if (bytes > budget)
        return false;
    const auto fits = [&] { return used - current->second.bytes <= budget - bytes; };
    if (fits())
        return true;
    std::vector<typename Cache::iterator> candidates;
    candidates.reserve(cache.size() - 1);
    for (auto it = cache.begin(); it != cache.end(); ++it)
        if (it != current)
            candidates.push_back(it);
    const auto newer = [](auto a, auto b) { return a->second.used > b->second.used; };
    std::make_heap(candidates.begin(), candidates.end(), newer);
    while (!fits() && !candidates.empty()) {
        std::pop_heap(candidates.begin(), candidates.end(), newer);
        auto oldest = candidates.back();
        candidates.pop_back();
        used -= oldest->second.bytes;
        cache.erase(oldest);
    }
    return fits();
}

constexpr size_t MaterialTextureAsyncPixels = 1024ull * 1024;
constexpr size_t MaxPendingMaterialTextures = 2;
constexpr size_t PendingMaterialTextureBudget = 384ull * 1024 * 1024;
constexpr size_t MaterialTextureBudget = 512ull * 1024 * 1024;

bool DecodeMaterialPixels(const std::string& file, const ModelTexture* texture, size_t channel,
                          int& width, int& height, std::vector<uint8>& pixels) {
    const bool decoded =
        texture && !texture->embedded.empty()
            ? AssetManager::DecodeTextureCpu(texture->embedded, width, height, pixels)
            : (texture || AssetManager::IsBaseColorTextureFile(file)) &&
                  AssetManager::DecodeTextureCpu(file, width, height, pixels);
    if (decoded && channel != 0)
        for (size_t i = 0; i < pixels.size(); i += 4)
            pixels[i] = pixels[i + channel];
    return decoded;
}

constexpr size_t PrefetchBudget = 256ull << 20;
std::atomic<size_t> prefetchedBytes{0};

class PrefetchReservation {
public:
    PrefetchReservation() = default;
    PrefetchReservation(const PrefetchReservation&) = delete;
    PrefetchReservation& operator=(const PrefetchReservation&) = delete;

    ~PrefetchReservation() {
        if (bytes_)
            prefetchedBytes.fetch_sub(bytes_, std::memory_order_relaxed);
    }

    bool Add(size_t bytes) {
        auto used = prefetchedBytes.load(std::memory_order_relaxed);
        while (bytes <= PrefetchBudget - used) {
            if (prefetchedBytes.compare_exchange_weak(used, used + bytes,
                                                      std::memory_order_relaxed)) {
                bytes_ += bytes;
                return true;
            }
        }
        return false;
    }

private:
    size_t bytes_ = 0;
};

std::string MaterialKey(const std::string& path, TextureSampling sampling,
                        TextureColorSpace colorSpace, float cutoff, const Ref<ModelAsset>& model,
                        int32 index, size_t channel) {
    const auto source = model ? model->sourcePath + '\0' + std::to_string(index) : path;
    return source + "\n" + std::to_string(static_cast<int>(colorSpace)) +
           std::to_string(sampling.mipmaps) +
           std::to_string(static_cast<int>(sampling.addressMode)) +
           std::to_string(sampling.anisotropic) + std::to_string(sampling.normalMap) + ":" +
           std::to_string(static_cast<int>(sampling.mipSemantic)) + ":" + std::to_string(channel) +
           ":" + std::to_string(std::bit_cast<uint32>(sampling.mipmaps ? cutoff : 0.f));
}

struct MaterialTextureRequest {
    PrefetchReservation reservation;
    Ref<const AssetManager::FileVersion> version;
    std::string file;
    Ref<ModelAsset> model;
    int32 textureIndex = -1;
    size_t channel = 0;
    TextureSampling sampling;
    TextureColorSpace colorSpace = TextureColorSpace::Linear;
    float alphaMaskCutoff = 0;
    uint64 revision = 0;
    uint64 lastFrame = 0;
    size_t reservedBytes = 0;
    int width = 0, height = 0;
    std::vector<uint8> pixels;
    std::vector<TextureMipLevel> tail;
    bool decoded = false;
    bool prepared = false;
    std::atomic<bool> ready{false};

    void Prepare() {
        const auto* source = model ? &model->textures[static_cast<size_t>(textureIndex)] : nullptr;
        if (!(decoded = DecodeMaterialPixels(file, source, channel, width, height, pixels)))
            return;
        const auto layout = Rhi::GetTextureLayout(width, height, sampling.mipmaps);
        if (!layout.mipCount || layout.bytes > reservedBytes)
            return;
        if (layout.mipCount > 1) {
            if (!Rhi::BuildTextureMipTail(width, height, pixels, colorSpace, sampling.normalMap,
                                          tail, alphaMaskCutoff, sampling.mipSemantic))
                return;
            if (sampling.mipSemantic == TextureMipSemantic::NormalVariance)
                for (size_t i = 3; i < pixels.size(); i += 4)
                    pixels[i] = 255;
        }
        prepared = true;
    }
};

class MaterialTextureWorker {
public:
    ~MaterialTextureWorker() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        for (auto& worker : threads_)
            if (worker.joinable())
                worker.join();
    }

    bool Enqueue(const Ref<MaterialTextureRequest>& request) {
        std::lock_guard lock(mutex_);
        std::erase_if(queue_, [](const auto& entry) { return entry.expired(); });
        if (queue_.size() >= 4)
            return false;
        for (auto& worker : threads_) {
            if (worker.joinable())
                continue;
            try {
                worker = std::thread([this] { Run(); });
            } catch (const std::exception&) {
                if (!threads_.front().joinable())
                    throw;
            }
            break;
        }
        queue_.push_back(request);
        wake_.notify_one();
        return true;
    }

private:
    void Run() {
        for (;;) {
            Ref<MaterialTextureRequest> request;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_)
                    return;
                request = queue_.front().lock();
                queue_.pop_front();
            }
            if (!request)
                continue;
            try {
                request->Prepare();
            } catch (const std::exception&) {
                request->prepared = false;
            }
            request->ready.store(true, std::memory_order_release);
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::deque<std::weak_ptr<MaterialTextureRequest>> queue_;
    std::array<std::thread, 2> threads_;
};

MaterialTextureWorker materialWorker;

constexpr std::array<Vec3, 8> CubePositions{{{-0.5f, -0.5f, -0.5f},
                                             {0.5f, -0.5f, -0.5f},
                                             {0.5f, 0.5f, -0.5f},
                                             {-0.5f, 0.5f, -0.5f},
                                             {-0.5f, -0.5f, 0.5f},
                                             {0.5f, -0.5f, 0.5f},
                                             {0.5f, 0.5f, 0.5f},
                                             {-0.5f, 0.5f, 0.5f}}};
constexpr std::array<uint32, 36> CubeIndices{{0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7,
                                              0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5,
                                              0, 1, 5, 0, 5, 4, 3, 7, 6, 3, 6, 2}};

bool SameOwner(const std::weak_ptr<Rhi::RenderBackend>& a,
               const std::weak_ptr<Rhi::RenderBackend>& b) {
    return !a.owner_before(b) && !b.owner_before(a);
}

thread_local Renderer3D::Context* t_ActiveContext3D = nullptr;
std::recursive_mutex s_DefaultContext3DMutex;

Renderer3D::Context& DefaultContext3D() {
    static Renderer3D::Context s_Default;
    return s_Default;
}
} // namespace

struct PreparedRenderAssets {
    PrefetchReservation reservation;
    std::unordered_map<std::string, Ref<ModelAsset>> models;
    std::mutex mutex;
    std::unordered_map<std::string, Ref<MaterialTextureRequest>> textures;

    Ref<MaterialTextureRequest> Take(const std::string& key) {
        std::lock_guard lock(mutex);
        auto entry = textures.extract(key);
        return entry.empty() ? nullptr : std::move(entry.mapped());
    }
};

struct Renderer3D::Context::Impl {
    std::vector<Ref<PreparedRenderAssets>> preloads;
    GpuDevice* device = nullptr;
    std::weak_ptr<Rhi::RenderBackend> deviceOwner;
    Mat4 viewProjection;
    Renderer3D::Statistics stats;
    size_t shadowDraws = 0;
    bool active = false;
    Vec3 camera;
    Render3DSettings settings;
    std::optional<CoastalWaterFrame> coastalWater;
    float exposure = 1;
    PerspectiveCamera sceneCamera;
    std::optional<Mat4> shadowProjection;
    std::array<Mat4, 3> innerShadowVolumes{};
    std::array<GpuPointLight, MaxPointLights> shadowPoints;
    size_t shadowPointCount = 0;
    std::unique_ptr<Rhi::Scene3DRenderer> modern;

    struct CachedMesh {
        Ref<Mesh3D> mesh;
        Ref<ModelAsset> model;
        int32 clip = -1;
        double time = std::numeric_limits<double>::quiet_NaN();
        std::weak_ptr<const ModelPose> pose;
        uint64 poseRevision = 0;
        bool usesOverride = false;
        bool requestedGpuSkinning = false;
        uint64 used = 0;
        size_t bytes = 0;
        uint64 attempted = std::numeric_limits<uint64>::max();
        std::string error;
        Vec3 minimum{-.5f, -.5f, -.5f}, maximum{.5f, .5f, .5f};
        bool hasUvs = false, uvBlocked = false;
    };

    struct CachedTexture {
        Ref<GpuTexture> texture;
        std::weak_ptr<ModelAsset> model;
        std::weak_ptr<ModelAsset> probedModel;
        Ref<const AssetManager::FileVersion> probedVersion;
        uint64 attempted = std::numeric_limits<uint64>::max();
        uint64 probedRevision = std::numeric_limits<uint64>::max();
        uint64 used = 0;
        size_t bytes = 0;
        size_t preparationBytes = 0;
        uint32 mipWidth = 0, mipHeight = 0, targetMip = 0;
        bool overBudget = false;
        std::string error;
    };

    struct SceneModel {
        Ref<ModelAsset> model;
        std::string error;
    };

    std::unordered_map<std::string, CachedTexture> textures;
    std::unordered_map<std::string, TextureAssetState> textureStates;
    uint64 textureChangeSerial = 0;
    std::unordered_map<std::string, SceneModel> sceneModels;
    std::unordered_map<std::string, Ref<MaterialTextureRequest>> pendingMaterials;
    uint64 lastMaterialUploadFrame = std::numeric_limits<uint64>::max();
    bool materialTexturesPending = false;
    // Scene draws retain GPU IDs until Render() records them. Cache eviction must not retire
    // buffers or textures that a previously submitted draw in this scene still references.
    std::vector<Ref<GpuTexture>> frameTextures;
    // Retain the vertex stream actually submitted in this context. UpdateVertices
    // uses copy-on-write, even when multiple poses are evaluated before the next render.
    std::unordered_map<uint64, Ref<GpuBuffer>> previousVertices, submittedVertices;
    std::unordered_map<std::string, std::string> warnings;
    std::string lastError;
    size_t textureBytes = 0;
    uint64 sceneStart = 0;
    size_t requestedBytes = 0;
    bool constrained = false;

    void PlanMaterialMips() {
        if (requestedBytes <= MaterialTextureBudget && !constrained)
            return;

        struct Candidate {
            std::string_view key;
            CachedTexture* cached;
            uint32 width, height, mip = 0;
            size_t bytes;
        };

        std::vector<Candidate> levels, fixed;
        for (auto& [key, cached] : textures) {
            if (cached.used <= sceneStart)
                continue;
            if (cached.mipWidth)
                levels.push_back(
                    {key, &cached, cached.mipWidth, cached.mipHeight, 0, cached.preparationBytes});
            else
                fixed.push_back(
                    {key, &cached, 0, 0, 0, std::max(cached.preparationBytes, cached.bytes)});
        }
        bool rejected = false;
        const auto admit = [&](Candidate& entry, bool fits) {
            auto& cached = *entry.cached;
            if (!fits) {
                rejected = true;
                requestedBytes -= entry.bytes;
                pendingMaterials.erase(std::string(entry.key));
            } else if (cached.overBudget) {
                materialTexturesPending = true;
            }
            cached.overBudget = !fits;
        };
        // 축소할 수 없는 맵은 제출 순서대로 예약하고, 남은 공간에 밉 체인을 맞춘다.
        std::sort(fixed.begin(), fixed.end(), [](const Candidate& a, const Candidate& b) {
            return a.cached->used < b.cached->used;
        });
        size_t available = MaterialTextureBudget;
        for (auto& entry : fixed) {
            const bool fits = entry.bytes <= available;
            admit(entry, fits);
            if (fits)
                available -= entry.bytes;
        }
        const auto smaller = [](const Candidate& a, const Candidate& b) {
            return a.bytes != b.bytes ? a.bytes < b.bytes : a.key < b.key;
        };
        auto end = levels.end();
        std::make_heap(levels.begin(), end, smaller);
        while (requestedBytes > MaterialTextureBudget && end != levels.begin()) {
            std::pop_heap(levels.begin(), end, smaller);
            auto& entry = *(end - 1);
            entry.width = std::max(1u, entry.width / 2);
            entry.height = std::max(1u, entry.height / 2);
            ++entry.mip;
            const auto next = Rhi::GetTextureLayout(entry.width, entry.height, true).bytes;
            requestedBytes -= entry.bytes - next;
            entry.bytes = next;
            if (std::max(entry.width, entry.height) > 2)
                std::push_heap(levels.begin(), end, smaller);
            else
                --end;
        }
        if (requestedBytes > MaterialTextureBudget)
            std::sort(levels.begin(), levels.end(), smaller);
        for (auto& entry : levels) {
            admit(entry, entry.bytes <= available);
            if (entry.cached->overBudget)
                continue;
            available -= entry.bytes;
            if (entry.cached->targetMip != entry.mip) {
                entry.cached->targetMip = entry.mip;
                entry.cached->attempted = std::numeric_limits<uint64>::max();
                materialTexturesPending = true;
            }
        }
        if (rejected)
            Report("materialBudget", "동시에 사용하는 재질 텍스처가 캐시 한도를 초과했습니다.");
    }

    TextureAssetState TextureState(const std::string& path) {
        if (path.empty())
            return {};
        const auto serial = AssetManager::GetTextureChangeSerial();
        if (serial != textureChangeSerial) {
            textureStates.clear();
            textureChangeSerial = serial;
        }
        if (const auto found = textureStates.find(path); found != textureStates.end())
            return found->second;
        auto state = AssetManager::GetTextureState(path);
        if (textureStates.size() < MaxCachedAssets) {
            try {
                const auto input = std::filesystem::path(
                    std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
                if (input.is_absolute())
                    textureStates.emplace(path, state);
            } catch (const std::filesystem::filesystem_error&) {
            }
        }
        return state;
    }

    Ref<ModelAsset> LoadSceneModel(const std::string& path, std::string& error) {
        if (const auto found = sceneModels.find(path); found != sceneModels.end()) {
            error = found->second.error;
            return found->second.model;
        }
        auto model = ModelAsset::Load(path, error);
        if (sceneModels.size() < MaxCachedAssets)
            sceneModels.emplace(path, SceneModel{model, error});
        return model;
    }

    void Report(const std::string& key, const std::string& message) {
        if (message.empty()) {
            warnings.erase(key);
            return;
        }
        if (lastError.empty())
            lastError = message;
        const auto previous = warnings.find(key);
        if (previous == warnings.end() || previous->second != message) {
            if (warnings.size() >= 128)
                warnings.erase(warnings.begin());
            warnings[key] = message;
            Log::Warn(message);
        }
    }

    std::unordered_map<std::string, CachedMesh> meshes;

    struct SkinSource {
        std::weak_ptr<ModelAsset> model;
        std::weak_ptr<Mesh3D> mesh;
        std::weak_ptr<GpuBuffer> indices;
    };

    std::unordered_map<const ModelSubmesh*, SkinSource> skinSources;

    Ref<Mesh3D> NewSkin(const Ref<ModelAsset>& model, const ModelSubmesh& part) {
        auto created = CreateRef<Mesh3D>();
        auto found = skinSources.find(&part);
        if (found != skinSources.end() && found->second.model.lock() == model) {
            auto source = found->second.mesh.lock();
            if (!source) {
                if (auto indices = found->second.indices.lock()) {
                    for (const auto& [key, cached] : meshes) {
                        if (cached.model == model && cached.mesh &&
                            cached.mesh->indices_ == indices) {
                            source = cached.mesh;
                            found->second.mesh = source;
                            break;
                        }
                    }
                }
            }
            if (source && source->IsValid() && source->skinBones_ == part.bones.size() &&
                source->indexCount_ == part.indices.size() &&
                source->vertices_->GetSize() == part.vertices.size() * sizeof(RenderVertex)) {
                auto vertices = CreateRef<GpuBuffer>();
                if (device->backend_->CreateSkinInstance(source->vertices_->handle_,
                                                         vertices->handle_)) {
                    vertices->owner_ = device->backend_;
                    vertices->sizeBytes_ = source->vertices_->GetSize();
                    created->vertices_ = std::move(vertices);
                    created->indices_ = source->indices_;
                    created->indexCount_ = source->indexCount_;
                    created->skinBones_ = source->skinBones_;
                    created->origin_ = source->origin_;
                    return created;
                }
            }
        }
        if (!created->UploadSkinned(device, part))
            return {};
        if (skinSources.size() >= MaxCachedAssets)
            std::erase_if(skinSources,
                          [](const auto& entry) { return entry.second.indices.expired(); });
        if (skinSources.size() < MaxCachedAssets)
            skinSources[&part] = {model, created, created->indices_};
        return created;
    }

    uint64 sequence = 0;
    size_t meshBytes = 0;
    std::vector<RenderVertex> skinStaging;
    static constexpr size_t MeshBudget = 256ull << 20;

    bool MakeMeshRoom(decltype(meshes)::iterator current, size_t bytes) {
        if (meshBytes - current->second.bytes + bytes > MeshBudget) {
            meshBytes -= skinStaging.capacity() * sizeof(RenderVertex);
            std::vector<RenderVertex>().swap(skinStaging);
        }
        return MakeCacheRoom(meshes, current, meshBytes, bytes, MeshBudget);
    }

    bool PrepareSkinStream(size_t count, size_t streamBytes, size_t replacedBytes) {
        const auto occupied = meshBytes - replacedBytes;
        if (occupied + streamBytes > MeshBudget)
            return false;
        if (count <= skinStaging.capacity())
            return true;
        const auto previous = skinStaging.capacity() * sizeof(RenderVertex);
        if (occupied - previous + streamBytes + count * sizeof(RenderVertex) > MeshBudget)
            return false;
        std::vector<RenderVertex> next(count);
        const auto growth = next.capacity() * sizeof(RenderVertex) - previous;
        if (occupied + growth + streamBytes > MeshBudget)
            return false;
        skinStaging.swap(next);
        meshBytes += growth;
        return true;
    }

    std::shared_ptr<Rhi::RenderBackend> LockValidState() {
        if (!device)
            return nullptr;
        auto locked = deviceOwner.lock();
        if (!locked || !locked->Usable()) {
            device = nullptr;
            deviceOwner.reset();
            return nullptr;
        }
        return locked;
    }
};

bool Renderer3D::Context::IsEnvironmentReady() const {
    return impl_ && impl_->modern && impl_->modern->EnvironmentReady();
}

bool Renderer3D::Context::IsWaterReflectionReady() const {
    return impl_ && impl_->modern && impl_->modern->WaterReflectionReady();
}

double Renderer3D::Context::GetEnvironmentPreparationMs() const {
    return impl_ && impl_->modern ? impl_->modern->EnvironmentPreparationMs() : 0;
}

PerspectiveCamera::PerspectiveCamera(double fovRadians, double aspect, double nearClip,
                                     double farClip)
    : PerspectiveCamera() {
    SetPerspective(fovRadians, aspect, nearClip, farClip);
}

void PerspectiveCamera::SetPerspective(double fovRadians, double aspect, double nearClip,
                                       double farClip) {
    const auto projection = Mat4::Perspective(fovRadians, aspect, nearClip, farClip);
    const auto combined = ViewProjection(projection, viewMatrix_);
    projectionMatrix_ = projection;
    viewProjectionMatrix_ = combined;
}

void PerspectiveCamera::SetView(const Vec3& position, const Vec3& target, const Vec3& up) {
    const auto view = Mat4::LookAt(position, target, up);
    const auto combined = ViewProjection(projectionMatrix_, view);
    position_ = position;
    target_ = target;
    up_ = up;
    viewMatrix_ = view;
    viewProjectionMatrix_ = combined;
}

std::optional<MeshLodSelection> SelectMeshLod(const PerspectiveCamera& camera, Vec3 center,
                                              double diameter, uint32 viewportHeight,
                                              std::span<const double> thresholds,
                                              double fadeFraction) {
    if (!viewportHeight || !std::isfinite(diameter) || diameter <= 0 ||
        !(fadeFraction >= 0 && fadeFraction < 1) ||
        thresholds.size() > std::numeric_limits<uint32>::max())
        return std::nullopt;
    double previous = std::numeric_limits<double>::infinity();
    for (double threshold : thresholds) {
        const double upper = threshold * (1 + fadeFraction);
        if (!(threshold > 0 && upper < previous))
            return std::nullopt;
        previous = threshold * (1 - fadeFraction);
    }
    const auto delta = center - camera.GetPosition();
    const auto& view = camera.GetViewMatrix().elements;
    const double depth = -delta.Dot({view[2], view[6], view[10]});
    const double scale = std::abs(camera.GetProjectionMatrix().elements[5]);
    if (!std::isfinite(depth) || !(scale > 0))
        return std::nullopt;
    const double distance = std::max(depth, .5 * std::hypot(delta.x, delta.y, delta.z));
    const double pixels =
        viewportHeight * scale * (.5 * diameter / std::max(.5 * diameter, distance));
    if (!std::isfinite(pixels))
        return std::nullopt;
    uint32 level = 0;
    for (const double threshold : thresholds) {
        const double upper = threshold * (1 + fadeFraction);
        const double lower = threshold * (1 - fadeFraction);
        if (pixels >= upper)
            break;
        if (pixels > lower) {
            const double t = (upper - pixels) / (upper - lower);
            const float blend = float(t * t * (3 - 2 * t));
            if (blend < 1)
                return MeshLodSelection{level, blend, pixels};
        }
        ++level;
    }
    return MeshLodSelection{level, 0, pixels};
}

bool Mesh3D::Upload(GpuDevice* gpu, std::span<const Vec3> positions,
                    std::span<const uint32> indices) {
    if (!gpu || positions.empty() || indices.empty() || indices.size() % 3 != 0 ||
        positions.size() > std::numeric_limits<uint32>::max() / sizeof(RenderVertex) ||
        indices.size() > std::numeric_limits<uint32>::max() / sizeof(uint32))
        return false;
    std::vector<Vertex3D> vertices;
    vertices.reserve(positions.size());
    for (const auto& position : positions)
        vertices.push_back({position, {}, {}});
    return Upload(gpu, vertices, indices);
}

bool Mesh3D::Upload(GpuDevice* gpu, std::span<const Vertex3D> vertices,
                    std::span<const uint32> indices) {
    return Upload(gpu, vertices, indices, BufferType::Vertex);
}

bool Mesh3D::UploadStreamed(GpuDevice* gpu, std::span<const Vertex3D> vertices,
                            std::span<const uint32> indices) {
    return Upload(gpu, vertices, indices, BufferType::StreamVertex);
}

bool Mesh3D::UploadTerrain(GpuDevice* gpu, std::span<const Vertex3D> vertices,
                           std::span<const uint32> indices, std::span<const float> heightOffsets,
                           float start, float end) {
    if (heightOffsets.size() != vertices.size() || !(start >= 0 && end > start) ||
        !std::isfinite(end))
        return false;
    return Upload(gpu, vertices, indices, BufferType::Vertex, heightOffsets, start, end);
}

bool Mesh3D::Upload(GpuDevice* gpu, std::span<const Vertex3D> vertices,
                    std::span<const uint32> indices, BufferType vertexType,
                    std::span<const float> heightOffsets, float start, float end) {
    if (!gpu || vertices.empty() || indices.empty() || indices.size() % 3 != 0 ||
        vertices.size() > std::numeric_limits<uint32>::max() / sizeof(RenderVertex) ||
        indices.size() > std::numeric_limits<uint32>::max() / sizeof(uint32))
        return false;
    for (uint32 index : indices)
        if (index >= vertices.size())
            return false;
    const Vec3 origin = vertices.front().position;
    Vec3 minimum, maximum;
    std::vector<RenderVertex> data;
    data.reserve(vertices.size());
    for (const auto& vertex : vertices) {
        const auto& position = vertex.position;
        const auto& normal = vertex.normal;
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z) || !FitsGpuVector(normal) || !FitsGpuUV(vertex.texCoords) ||
            !FiniteVertexColor(vertex.color) || !std::isfinite(vertex.windWeight) ||
            vertex.windWeight < 0 || vertex.windWeight > 1)
            return false;
        const auto relative = position - origin;
        if (!FitsGpuVector(relative))
            return false;
        ExtendBounds(minimum, maximum, relative);
        Vec4 extra{vertex.windWeight, 0, 1, 1};
        if (!heightOffsets.empty()) {
            const auto delta = heightOffsets[data.size()];
            const auto target = relative + Vec3{0, delta, 0};
            if (vertex.windWeight != 0 || !std::isfinite(delta) || !FitsGpuVector(target))
                return false;
            ExtendBounds(minimum, maximum, target);
            extra = {-1, delta, start, end};
        }
        data.push_back({relative, vertex.color, vertex.texCoords, normal, extra});
    }
    const auto vertexBytes = static_cast<uint32>(data.size() * sizeof(RenderVertex));
    const auto indexBytes = static_cast<uint32>(indices.size_bytes());
    auto verticesBuffer = CreateRef<GpuBuffer>();
    auto indicesBuffer = CreateRef<GpuBuffer>();
    if (!verticesBuffer->Initialize(gpu, vertexType, vertexBytes) ||
        !verticesBuffer->SetData(data.data(), vertexBytes) ||
        !indicesBuffer->Initialize(gpu, BufferType::Index, indexBytes) ||
        !indicesBuffer->SetData(indices.data(), indexBytes)) {
        return false;
    }
    std::unique_ptr<StreamCache> stream;
    if (vertexType == BufferType::StreamVertex) {
        stream = std::make_unique<StreamCache>();
        stream->vertices = std::move(data);
    }
    Release();
    stream_ = std::move(stream);
    vertices_ = std::move(verticesBuffer);
    indices_ = std::move(indicesBuffer);
    skinBones_ = 0;
    ocean_ = false;
    origin_ = origin;
    minimum_ = minimum;
    maximum_ = maximum;
    indexCount_ = static_cast<uint32>(indices.size());
    ++geometryRevision_;
    return true;
}

void Mesh3D::Release() {
    stream_.reset();
    vertices_.reset();
    indices_.reset();
    indexCount_ = 0;
    ocean_ = false;
    skinBones_ = 0;
}

bool Mesh3D::IsValid() const {
    return indexCount_ != 0 && vertices_ && indices_ && vertices_->IsValid() && indices_->IsValid();
}

bool Mesh3D::UpdateVertices(std::span<const Vertex3D> vertices) {
    std::vector<RenderVertex> scratch;
    return UpdateVertexData(
        vertices.size(), [&](size_t i) -> const Vertex3D& { return vertices[i]; },
        stream_ ? stream_->vertices : scratch);
}

template <class VertexAt>
bool Mesh3D::UpdateVertexData(size_t count, VertexAt vertexAt, std::vector<RenderVertex>& data) {
    if (ocean_ || skinBones_ || !IsValid() || !count ||
        count != vertices_->GetSize() / sizeof(RenderVertex))
        return false;
    const auto origin = vertexAt(0).position;
    Vec3 minimum, maximum;
    data.resize(count);
    for (size_t index = 0; index < count; ++index) {
        const auto& vertex = vertexAt(index);
        const auto& p = vertex.position;
        const auto& n = vertex.normal;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
            !FitsGpuVector(n) || !FitsGpuUV(vertex.texCoords) || !FiniteVertexColor(vertex.color) ||
            !std::isfinite(vertex.windWeight) || vertex.windWeight < 0 || vertex.windWeight > 1)
            return false;
        const auto relative = p - origin;
        if (!FitsGpuVector(relative))
            return false;
        ExtendBounds(minimum, maximum, relative);
        auto& dst = data[index];
        dst.position.x = float(relative.x);
        dst.position.y = float(relative.y);
        dst.position.z = float(relative.z);
        dst.normal.x = float(n.x);
        dst.normal.y = float(n.y);
        dst.normal.z = float(n.z);
        dst.uv.x = float(vertex.texCoords.x);
        dst.uv.y = float(vertex.texCoords.y);
        dst.color = vertex.color;
        dst.uvBounds = {vertex.windWeight, 0, 1, 1};
    }
    const auto size = static_cast<uint32>(data.size() * sizeof(RenderVertex));
    if (stream_) {
        auto& target = stream_->history[stream_->write];
        if (!target || target.use_count() > 1) {
            auto next = CreateRef<GpuBuffer>();
            if (!next->InitializeFromBackend(vertices_->owner_.lock(), BufferType::StreamVertex,
                                             size))
                return false;
            target = std::move(next);
        }
        if (!target->SetData(data.data(), size))
            return false;
        vertices_.swap(target);
        stream_->write = (stream_->write + 1) % uint32(stream_->history.size());
    } else if (vertices_.use_count() > 1) {
        auto next = CreateRef<GpuBuffer>();
        if (!next->InitializeFromBackend(vertices_->owner_.lock(), vertices_->GetType(), size) ||
            !next->SetData(data.data(), size))
            return false;
        vertices_ = std::move(next);
    } else if (!vertices_->SetData(data.data(), size)) {
        return false;
    }
    origin_ = origin;
    minimum_ = minimum;
    maximum_ = maximum;
    ++geometryRevision_;
    return true;
}

bool Mesh3D::UploadOcean(GpuDevice* gpu, const OceanSpectrum& spectrum) {
    if (!gpu || !gpu->IsReady())
        return false;
    OceanSpectrumSettings settings;
    std::vector<float> modes;
    Vec3 extent;
    if (!spectrum.BuildGpuSeed(settings, modes, extent))
        return false;

    const uint32 n = settings.resolution;
    const uint32 stride = n + 1;
    std::vector<uint32> indices;
    indices.reserve(n * n * 6);
    for (uint32 z = 0; z < n; ++z)
        for (uint32 x = 0; x < n; ++x) {
            const uint32 top = z * stride + x;
            const uint32 bottom = top + stride;
            indices.insert(indices.end(), {top, bottom, top + 1, top + 1, bottom, bottom + 1});
        }

    Mesh3D mesh;
    mesh.vertices_ = CreateRef<GpuBuffer>();
    mesh.indices_ = CreateRef<GpuBuffer>();
    const auto indexBytes = static_cast<uint32>(indices.size() * sizeof(uint32));
    if (!mesh.indices_->Initialize(gpu, BufferType::Index, indexBytes) ||
        !mesh.indices_->SetData(indices.data(), indexBytes))
        return false;
    if (!gpu->backend_->CreateOceanBuffer(
            n, modes, static_cast<float>(settings.patchLength),
            static_cast<float>(settings.foamThreshold), static_cast<float>(settings.foamSoftness),
            static_cast<float>(settings.foamHalfLifeSeconds), mesh.vertices_->handle_))
        return false;
    mesh.vertices_->owner_ = gpu->backend_;
    mesh.vertices_->sizeBytes_ = stride * stride * sizeof(RenderVertex);
    mesh.indexCount_ = static_cast<uint32>(indices.size());
    mesh.ocean_ = true;
    mesh.oceanResolution_ = n;
    const double halfPatch = settings.patchLength * .5;
    extent = extent * 1.001 + Vec3{halfPatch + .001, .001, halfPatch + .001};
    mesh.minimum_ = extent * -1;
    mesh.maximum_ = extent;
    *this = std::move(mesh);
    return true;
}

bool Mesh3D::ShareOceanGrid(GpuDevice* gpu, const Mesh3D& source, uint32 step) {
    const auto n = source.oceanResolution_;
    if (!gpu || !gpu->IsReady() || !source.ocean_ || !source.IsValid() ||
        !source.vertices_->BelongsTo(*gpu) || step < 2 || step > n || (step & (step - 1)) ||
        n % step)
        return false;

    std::vector<uint32> indices;
    indices.reserve(6 * (n / step) * (n / step) + 36 * n);
    const auto at = [n](uint32 x, uint32 z) { return z * (n + 1) + x; };
    for (uint32 z = 0; z < n; z += step)
        for (uint32 x = 0; x < n; x += step) {
            const auto a = at(x, z), b = at(x, z + step);
            const auto c = b + step, d = a + step;
            if (x && z && x + step < n && z + step < n) {
                indices.insert(indices.end(), {a, b, d, d, b, c});
                continue;
            }
            const auto center = at(x + step / 2, z + step / 2);
            const auto edge = [&](uint32 from, uint32 to, bool boundary) {
                const uint32 segments = boundary ? step : 1;
                for (uint32 i = 0; i < segments; ++i) {
                    const auto lerp = [&](uint32 t) {
                        return (from * (segments - t) + to * t) / segments;
                    };
                    indices.insert(indices.end(), {center, lerp(i), lerp(i + 1)});
                }
            };
            edge(a, b, x == 0);
            edge(b, c, z + step == n);
            edge(c, d, x + step == n);
            edge(d, a, z == 0);
        }
    Mesh3D mesh;
    mesh.indices_ = CreateRef<GpuBuffer>();
    const auto bytes = static_cast<uint32>(indices.size() * sizeof(uint32));
    if (!mesh.indices_->Initialize(gpu, BufferType::Index, bytes) ||
        !mesh.indices_->SetData(indices.data(), bytes))
        return false;
    mesh.vertices_ = source.vertices_;
    mesh.indexCount_ = static_cast<uint32>(indices.size());
    mesh.ocean_ = true;
    mesh.oceanResolution_ = n;
    mesh.minimum_ = source.minimum_;
    mesh.maximum_ = source.maximum_;
    *this = std::move(mesh);
    return true;
}

bool Mesh3D::UploadSkinned(GpuDevice* gpu, const ModelSubmesh& part) {
    if (!gpu || !gpu->IsReady() || !part.skinned || part.morphTargets || part.vertices.empty() ||
        part.vertices.size() > 1000000 || part.bones.empty() || part.bones.size() > 1024 ||
        part.indices.empty() || part.indices.size() % 3 ||
        part.indices.size() > UINT32_MAX / sizeof(uint32))
        return false;
    for (const auto index : part.indices)
        if (index >= part.vertices.size())
            return false;
    Mesh3D mesh;
    mesh.origin_ = part.vertices.front().position;
    std::vector<float> seed(12u * part.vertices.size());
    const size_t vertexEntries = seed.size() / 4;
    for (size_t i = 0; i < part.vertices.size(); ++i) {
        const auto& v = part.vertices[i];
        const Vec3 relative = v.position - mesh.origin_;
        if (!FitsGpuVector(relative) || !FitsGpuVector(v.normal) || v.weights.size() > 1024 ||
            !(std::abs(v.texCoords.x) <= FLT_MAX && std::abs(v.texCoords.y) <= FLT_MAX))
            return false;
        const size_t offset = seed.size() / 4 - vertexEntries;
        if (offset + (v.weights.size() + 1) / 2 + vertexEntries > (1u << 24))
            return false;
        const float attributes[12] = {float(relative.x),
                                      float(relative.y),
                                      float(relative.z),
                                      float(offset),
                                      float(v.normal.x),
                                      float(v.normal.y),
                                      float(v.normal.z),
                                      float(v.weights.size()),
                                      float(v.texCoords.x),
                                      float(v.texCoords.y),
                                      0,
                                      0};
        std::copy_n(attributes, 12, seed.begin() + 12 * i);
        for (const auto& influence : v.weights) {
            if (influence.bone >= part.bones.size() ||
                !(influence.weight >= 0 && std::isfinite(influence.weight)))
                return false;
            seed.push_back(float(influence.bone));
            seed.push_back(influence.weight);
        }
        if (v.weights.size() % 2) {
            seed.push_back(0);
            seed.push_back(0);
        }
    }
    mesh.vertices_ = CreateRef<GpuBuffer>();
    mesh.indices_ = CreateRef<GpuBuffer>();
    const uint32 indexBytes = uint32(part.indices.size() * sizeof(uint32));
    if (!mesh.indices_->Initialize(gpu, BufferType::Index, indexBytes) ||
        !mesh.indices_->SetData(part.indices.data(), indexBytes))
        return false;
    if (!gpu->backend_->CreateSkinBuffer(uint32(part.vertices.size()), uint32(part.bones.size()),
                                         seed, mesh.vertices_->handle_))
        return false;
    mesh.vertices_->owner_ = gpu->backend_;
    mesh.vertices_->sizeBytes_ = uint32(part.vertices.size() * sizeof(RenderVertex));
    mesh.indexCount_ = uint32(part.indices.size());
    mesh.skinBones_ = uint32(part.bones.size());
    mesh.minimum_ = part.boundsMin - mesh.origin_;
    mesh.maximum_ = part.boundsMax - mesh.origin_;
    *this = std::move(mesh);
    return true;
}

bool Mesh3D::UpdateSkin(std::span<const Mat4> palette, Vec3 low, Vec3 high) {
    if (!skinBones_ || skinBones_ != palette.size() || !IsValid() ||
        !FitsGpuVector(low - origin_) || !FitsGpuVector(high - origin_) || low.x > high.x ||
        low.y > high.y || low.z > high.z)
        return false;
    auto owner = vertices_->owner_.lock();
    if (!owner)
        return false;
    std::vector<float> floats;
    floats.reserve(16 * palette.size());
    for (const auto& matrix : palette) {
        const auto relative = Mat4::Translate(origin_ * -1.0) * matrix * Mat4::Translate(origin_);
        for (double c : relative.elements) {
            if (!(std::abs(c) <= FLT_MAX))
                return false;
            floats.push_back(float(c));
        }
    }
    if (!owner->UpdateSkinBuffer(vertices_->handle_, floats))
        return false;
    minimum_ = low - origin_;
    maximum_ = high - origin_;
    ++geometryRevision_;
    return true;
}

bool Mesh3D::UpdateOcean(float timeSeconds) {
    if (!ocean_ || !vertices_)
        return false;
    const auto owner = vertices_->owner_.lock();
    return owner && owner->UpdateOceanBuffer(vertices_->handle_, timeSeconds);
}

void Renderer3D::PrepareMeshAssets(Ref<PreparedRenderAssets>& assets, const std::string& path,
                                   int32 submesh, const Material3D& material) {
    if (!assets)
        assets = CreateRef<PreparedRenderAssets>();
    Ref<ModelAsset> model;
    if (!path.empty() && (submesh >= 0 || ModelAsset::IsGltfPath(path))) {
        if (const auto found = assets->models.find(path); found != assets->models.end()) {
            model = found->second;
        } else if (assets->models.size() < 64 && prefetchedBytes.load() < PrefetchBudget) {
            auto& entry = assets->models[path];
            std::string error;
            model = ModelAsset::Load(path, error);
            if (model) {
                size_t bytes = model->FbxPoseBytes() + sizeof(ModelAsset);
                for (const auto& part : model->submeshes) {
                    bytes += part.vertices.capacity() * sizeof(ModelVertex) +
                             part.indices.capacity() * sizeof(uint32);
                    for (const auto& vertex : part.vertices)
                        bytes += vertex.weights.capacity() * sizeof(ModelWeight);
                }
                for (const auto& image : model->textures)
                    bytes += image.embedded.capacity();
                if (assets->reservation.Add(bytes))
                    entry = model;
                else
                    model.reset();
            }
        }
    }
    const auto texture = [&](const std::string& file, TextureSampling sampling,
                             TextureColorSpace space, float cutoff = 0.f, int32 index = -1,
                             size_t channel = 0) {
        if (assets->textures.size() >= 32)
            return;
        const auto owner = index >= 0 ? model : Ref<ModelAsset>{};
        if (index >= 0 && (!owner || size_t(index) >= owner->textures.size()))
            return;
        const auto* image = owner ? &owner->textures[index] : nullptr;
        const auto& input = image ? image->path : file;
        const bool embedded = image && !image->embedded.empty();
        if (!embedded &&
            (input.empty() || (!image && !AssetManager::IsBaseColorTextureFile(input))))
            return;
        const auto key = MaterialKey(file, sampling, space, cutoff, owner, index, channel);
        if (assets->textures.contains(key))
            return;
        int width = 0, height = 0;
        auto version = embedded ? nullptr : AssetManager::CaptureFileVersion(input);
        const bool valid =
            embedded ? AssetManager::ProbeTextureDimensions(image->embedded, width, height)
                     : version && AssetManager::ProbeTextureDimensions(input, width, height);
        if (!valid || size_t(width) * height < MaterialTextureAsyncPixels)
            return;
        auto request = CreateRef<MaterialTextureRequest>();
        request->reservedBytes = Rhi::GetTextureLayout(width, height, sampling.mipmaps).bytes;
        if (!request->reservedBytes || !request->reservation.Add(request->reservedBytes))
            return;
        request->version = std::move(version);
        request->file = input;
        request->model = owner;
        request->textureIndex = index;
        request->channel = channel;
        request->sampling = sampling;
        request->colorSpace = space;
        request->alphaMaskCutoff = sampling.mipmaps ? std::ceil(cutoff * 255.f) / 255.f : 0;
        request->revision = input.empty() ? 0 : AssetManager::GetTextureRevision(input);
        if (materialWorker.Enqueue(request))
            assets->textures.emplace(key, std::move(request));
    };
    const auto prepare = [&](Material3D m, const ModelMaterial* imported) {
        if (imported) {
            m.albedoColor = imported->baseColor;
            m.alphaMode = imported->alphaMode == ModelAlphaMode::Mask ? MaterialAlphaMode::Mask
                          : imported->alphaMode == ModelAlphaMode::Blend
                              ? MaterialAlphaMode::Blend
                              : MaterialAlphaMode::Opaque;
            m.alphaCutoff = imported->alphaCutoff;
        }
        auto normal = m.textureSampling;
        normal.normalMap = true;
        const bool packed = m.terrainLayer && m.terrainLayer->palette;
        normal.mipSemantic = m.water || packed || (m.surface && m.surface->impostorDepth)
                                 ? TextureMipSemantic::Default
                                 : TextureMipSemantic::NormalVariance;
        auto roughness = m.textureSampling;
        roughness.mipSemantic =
            packed ? TextureMipSemantic::Default : TextureMipSemantic::PerceptualRoughness;
        const auto map = [&](const std::string& file, int32 index, TextureSampling sampling,
                             TextureColorSpace space, float cutoff = 0.f, size_t channel = 0) {
            if (!file.empty())
                texture(file, sampling, space, cutoff);
            else if (index >= 0)
                texture(path, sampling, space, cutoff, index, channel);
        };
        map(m.baseColorTexture, imported ? imported->baseColorTexture : -1, BaseColorSampling(m),
            TextureColorSpace::Srgb, AlphaMaskCutoff(m));
        map(m.normalTexture, imported ? imported->normalTexture : -1, normal,
            TextureColorSpace::Linear);
        map(m.metallicTexture, imported ? imported->metallicTexture : -1, m.textureSampling,
            TextureColorSpace::Linear, 0, 2);
        map(m.roughnessTexture, imported ? imported->roughnessTexture : -1, roughness,
            TextureColorSpace::Linear, 0, 1);
        map(m.occlusionTexture, imported ? imported->occlusionTexture : -1, m.textureSampling,
            TextureColorSpace::Linear);
        map(m.emissiveTexture, imported ? imported->emissiveTexture : -1, m.textureSampling,
            TextureColorSpace::Srgb);
        texture(m.heightTexture, m.textureSampling, TextureColorSpace::Linear);
    };
    if (model && ModelAsset::IsGltfPath(path)) {
        for (size_t i = 0; i < model->submeshes.size(); ++i)
            if (submesh < 0 || size_t(submesh) == i)
                prepare(material, SubmeshMaterial(*model, model->submeshes[i]));
    } else {
        prepare(material, nullptr);
    }
}

void Renderer3D::UsePreparedAssets(const Ref<PreparedRenderAssets>& assets) {
    auto attach = [&](Context& context) {
        if (assets && context.impl_ && context.impl_->active)
            context.impl_->preloads.push_back(assets);
    };
    if (t_ActiveContext3D)
        return attach(*t_ActiveContext3D);
    std::lock_guard lock(s_DefaultContext3DMutex);
    attach(DefaultContext3D());
}

Renderer3D::Context::Context() : impl_(std::make_unique<Impl>()) {}

Renderer3D::Context::Context(GpuDevice* gpu) : impl_(std::make_unique<Impl>()) {
    Init(gpu);
}

Renderer3D::Context::~Context() {
    Shutdown();
}

Renderer3D::Context::Context(Context&& other) noexcept = default;
Renderer3D::Context& Renderer3D::Context::operator=(Context&& other) noexcept = default;

void Renderer3D::Context::Init(GpuDevice* gpu) {
    if (!impl_)
        impl_ = std::make_unique<Impl>();
    const std::weak_ptr<Rhi::RenderBackend> nextOwner =
        gpu ? std::weak_ptr<Rhi::RenderBackend>(gpu->backend_)
            : std::weak_ptr<Rhi::RenderBackend>{};
    if (impl_->device == gpu && SameOwner(impl_->deviceOwner, nextOwner) && !impl_->active) {
        impl_->stats = {};
        return;
    }
    Shutdown();
    impl_->device = gpu;
    impl_->deviceOwner = nextOwner;
}

void Renderer3D::Context::Shutdown() {
    if (!impl_)
        return;
    if (impl_->modern)
        impl_->modern->ClearDraws();
    impl_->modern.reset();
    impl_->frameTextures.clear();
    impl_->sceneModels.clear();
    impl_->preloads.clear();
    impl_->previousVertices.clear();
    impl_->submittedVertices.clear();
    impl_->meshes.clear();
    impl_->skinSources.clear();
    impl_->textures.clear();
    impl_->textureStates.clear();
    impl_->pendingMaterials.clear();
    impl_->materialTexturesPending = false;
    impl_->lastMaterialUploadFrame = std::numeric_limits<uint64>::max();
    impl_->warnings.clear();
    impl_->settings = {};
    impl_->coastalWater.reset();
    impl_->exposure = 1.0f;
    impl_->lastError.clear();
    impl_->textureBytes = 0;
    impl_->meshBytes = 0;
    std::vector<RenderVertex>().swap(impl_->skinStaging);
    impl_->device = nullptr;
    impl_->deviceOwner.reset();
    impl_->active = false;
    impl_->stats = {};
}

void Renderer3D::Context::DetachDevice(const GpuDevice* gpu) {
    if (!impl_ || !gpu)
        return;
    if (impl_->device == gpu) {
        AbortScene();
        impl_->pendingMaterials.clear();
        impl_->materialTexturesPending = false;
        impl_->device = nullptr;
        impl_->deviceOwner.reset();
    }
}

bool Renderer3D::Context::IsDeviceValid() const {
    if (!impl_ || !impl_->device)
        return false;
    auto locked = impl_->deviceOwner.lock();
    return locked && locked->Usable();
}

std::vector<PointLight> Renderer3D::SelectPointLights(std::span<const PointLight> candidates,
                                                      Vec3 observer) {
    std::vector<std::pair<double, size_t>> ranked;
    ranked.reserve(candidates.size());
    for (size_t i = 0; i < candidates.size(); ++i) {
        const auto& light = candidates[i];
        if (!std::isfinite(light.radius) || light.radius <= 0 || !std::isfinite(light.intensity) ||
            light.intensity <= 0 || !std::isfinite(light.color.x) ||
            !std::isfinite(light.color.y) || !std::isfinite(light.color.z))
            continue;
        const auto delta = light.position - observer;
        const double radius = light.radius;
        const double peak = std::max({light.color.x, light.color.y, light.color.z});
        const double score = light.intensity * peak / (1 + delta.Dot(delta) / (radius * radius));
        if (std::isfinite(score) && score > 0)
            ranked.emplace_back(-score, i);
    }
    const auto count = std::min(MaxPointLights, ranked.size());
    std::partial_sort(ranked.begin(), ranked.begin() + count, ranked.end());
    std::vector<PointLight> result;
    result.reserve(count);
    for (size_t i = 0; i < count; ++i)
        result.push_back(candidates[ranked[i].second]);
    return result;
}

SceneRenderView SceneRenderView::Unlit(const DirectionalLight& sun,
                                       std::span<const PointLight> lights) {
    SceneRenderView view;
    view.settings.sun = sun;
    view.settings.shadows = false;
    view.settings.imageBasedLighting = false;
    view.settings.toneMapping = false;
    view.pointLights.assign(lights.begin(), lights.end());
    return view;
}

void Renderer3D::Context::BeginScene(const PerspectiveCamera& camera, const DirectionalLight& sun) {
    BeginScene(camera, SceneRenderView::Unlit(sun));
}

void Renderer3D::Context::BeginScene(const PerspectiveCamera& camera, const DirectionalLight& sun,
                                     std::span<const PointLight> points) {
    BeginScene(camera, SceneRenderView::Unlit(sun, points));
}

void Renderer3D::Context::BeginScene(const PerspectiveCamera& camera,
                                     const Render3DSettings& settings, float exposure,
                                     std::span<const PointLight> points) {
    BeginScene(camera, SceneRenderView(settings, exposure, points));
}

void Renderer3D::Context::BeginScene(const PerspectiveCamera& camera,
                                     const Render3DSettings& settings, float exposure,
                                     std::span<const PointLight> points,
                                     std::optional<CoastalWaterFrame> coastalWater) {
    BeginScene(camera, SceneRenderView(settings, exposure, points, std::move(coastalWater)));
}

void Renderer3D::Context::BeginScene(const PerspectiveCamera& camera, const SceneRenderView& view) {
    const auto& settings = view.settings;
    const float exposure = view.exposure;
    const std::span<const PointLight> points = view.pointLights;
    const auto& coastalWater = view.coastalWater;
    if (!impl_)
        impl_ = std::make_unique<Impl>();
    if (impl_->active)
        throw std::logic_error("3D scene already active");
    if (!ValidateRender3DSettings(settings) || !std::isfinite(exposure) || exposure < 0 ||
        exposure > 16)
        throw std::invalid_argument("Invalid 3D rendering settings");
    if (coastalWater &&
        !(coastalWater->timeSeconds >= 0 &&
          coastalWater->timeSeconds <=
              (coastalWater->arc ? 64 * coastalWater->arc->periodSeconds : 256) &&
          (!coastalWater->arc || (coastalWater->arc->IsValid() && coastalWater->shoreRunup > 0)) &&
          (!coastalWater->shorelineLevel ||
           (ValidCoastalOptics(*coastalWater, camera.GetPosition().y) &&
            coastalWater->shoreRunup > 0 && !coastalWater->arc &&
            coastalWater->breakerHeight == 0)) &&
          coastalWater->breakerHeight >= 0 && coastalWater->breakerHeight <= 4 &&
          coastalWater->shoreRunup >= 0 && coastalWater->shoreRunup <= 1))
        throw std::invalid_argument("Invalid coastal water frame");
    impl_->settings = settings;
    ApplyPostProcessVolumes(impl_->settings, camera.GetPosition());
    if (settings.postDebugView >= PostDebugView::TextureMip) {
        impl_->settings.showSkybox = false;
        impl_->settings.lensDistortion = 0;
        impl_->settings.physicalCamera.motionBlur = false;
        impl_->settings.temporalAntialiasing = false;
        impl_->settings.motionBlurShutter = 0;
        if (settings.postDebugView != PostDebugView::VolumetricFog) {
            impl_->settings.fog.density = 0;
            impl_->settings.fog.volumes.clear();
        }
    }
    impl_->settings.mode = Render3DMode::Pbr;
    impl_->coastalWater = coastalWater;
    impl_->exposure = exposure;
    impl_->camera = camera.GetPosition();
    impl_->sceneCamera = camera;
    impl_->viewProjection = camera.GetProjectionMatrix() * camera.GetViewMatrix() *
                            Mat4::Translate(camera.GetPosition());
    impl_->shadowProjection.reset();
    if (settings.shadows && settings.cascadedShadows && !settings.virtualShadows) {
        const auto fit = FitShadowCascades(camera, settings);
        impl_->shadowProjection = fit.projection;
        impl_->innerShadowVolumes = fit.InnerVolumes(settings.shadowResolution);
    } else if (settings.shadows) {
        impl_->shadowProjection = SceneShadowProjection(camera, settings);
    }
    if (impl_->modern)
        impl_->modern->ClearDraws();
    impl_->lastError.clear();

    impl_->stats = {};
    impl_->shadowDraws = 0;
    impl_->shadowPointCount = 0;
    const size_t frameCount = std::min(points.size(), MaxPointLights);
    const size_t localCount = std::min(settings.localLights.size(), MaxPointLights - frameCount);
    const size_t count = frameCount + localCount;
    impl_->stats.droppedPointLights =
        points.size() - frameCount + (settings.localLights.size() - localCount);
    if (impl_->stats.droppedPointLights)
        Log::Warn("Renderer3D uses the first " + std::to_string(MaxPointLights) + " of " +
                  std::to_string(points.size() + settings.localLights.size()) + " point lights");
    if (impl_->LockValidState()) {
        const auto finite = [](Vec3 v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        const bool pointRaysSupported = impl_->device->GetInfo().rayTracing;
        std::array<GpuPointLight, MaxPointLights> gpuPoints{};
        for (size_t i = 0; i < count; ++i) {
            const auto& p = i < frameCount ? points[i] : settings.localLights[i - frameCount];
            auto& light = gpuPoints[i];
            light = {finite(p.position) ? p.position : Vec3{},
                     std::isfinite(p.radius) ? std::max(0.f, p.radius) : 0.f,
                     finite(p.color) ? p.color : Vec3{},
                     std::isfinite(p.intensity) ? std::max(0.f, p.intensity) : 0.f, p.castsShadow};
            light.inverseSquare = p.units == LocalLightUnits::Candela;
            if (light.inverseSquare)
                light.intensity /= settings.physicalCamera.luminanceScale;
            if (p.outerConeDegrees != 0 || p.innerConeDegrees != 0) {
                const double lengthSquared = p.direction.Dot(p.direction);
                if (!(p.outerConeDegrees > 0 && p.outerConeDegrees <= 90 &&
                      p.innerConeDegrees >= 0 && p.innerConeDegrees <= p.outerConeDegrees &&
                      std::isfinite(lengthSquared) && lengthSquared > 1e-10)) {
                    light.intensity = 0;
                    continue;
                }
                light.direction = p.direction * (1. / std::sqrt(lengthSquared));
                light.innerConeCos = static_cast<float>(std::cos(ToRadians(p.innerConeDegrees)));
                light.outerConeCos = static_cast<float>(std::cos(ToRadians(p.outerConeDegrees)));
            }
            if (pointRaysSupported && light.castsShadow && light.radius > 0 && light.intensity > 0)
                impl_->shadowPoints[impl_->shadowPointCount++] = light;
        }
        impl_->device->SetLighting({settings.sun.direction, settings.sun.color,
                                    settings.sun.intensity, std::span(gpuPoints.data(), count),
                                    camera.GetPosition(), true});
    }
    impl_->materialTexturesPending = false;
    impl_->sceneStart = impl_->sequence;
    impl_->requestedBytes = 0;
    impl_->constrained = false;
    impl_->submittedVertices.clear();
    impl_->frameTextures.clear();
    impl_->active = true;
}

bool Renderer3D::Context::DrawFogVolume(const LocalFogVolume& volume) {
    if (!impl_ || !impl_->active || impl_->settings.fog.volumes.size() >= 8)
        return false;
    impl_->settings.fog.volumes.push_back(volume);
    if (ValidateRender3DSettings(impl_->settings))
        return true;
    impl_->settings.fog.volumes.pop_back();
    return false;
}

void Renderer3D::Context::EndScene() {
    if (!impl_ || !impl_->active)
        return;
    impl_->active = false;
    impl_->sceneModels.clear();
    impl_->preloads.clear();
    impl_->PlanMaterialMips();
    if (!impl_->pendingMaterials.empty() && impl_->LockValidState()) {
        const auto frame = impl_->device->GetFrameStats().frameIndex;
        std::erase_if(impl_->pendingMaterials, [frame](const auto& entry) {
            const auto lastFrame = entry.second->lastFrame;
            return frame > lastFrame && frame - lastFrame > 1;
        });
    }
    const auto coastalWater = std::exchange(impl_->coastalWater, std::nullopt);
    if ((!impl_->modern || !impl_->modern->DrawCount()) && !impl_->settings.showSkybox &&
        !impl_->settings.dynamicAtmosphere) {
        impl_->previousVertices.clear();
        return;
    }
    if (auto state = impl_->LockValidState()) {
        if (!impl_->modern)
            impl_->modern = state->CreateScene3DRenderer();
        if (impl_->modern) {
            std::string error;
            impl_->modern->Render(impl_->sceneCamera, impl_->settings, impl_->exposure,
                                  coastalWater ? &*coastalWater : nullptr, error);
            impl_->Report("render3D", error);
        }
    }
    if (impl_->modern)
        impl_->modern->ClearDraws();
    impl_->previousVertices.swap(impl_->submittedVertices);
    impl_->submittedVertices.clear();
}

void Renderer3D::Context::AbortScene() {
    if (!impl_)
        return;
    impl_->active = false;
    impl_->submittedVertices.clear();
    impl_->coastalWater.reset();
    if (impl_->modern)
        impl_->modern->ClearDraws();
    impl_->frameTextures.clear();
    impl_->sceneModels.clear();
    impl_->preloads.clear();
}

void Renderer3D::Context::DrawMesh(std::span<const Vec3> positions, std::span<const uint32> indices,
                                   const Mat4& transform, const Material3D& material) {
    if (!impl_ || !impl_->active || positions.empty() || indices.empty() || indices.size() % 3)
        return;
    const auto state = impl_->LockValidState();
    if (!state)
        return;
    for (auto index : indices)
        if (index >= positions.size())
            return;
    Mesh3D mesh;
    if (mesh.Upload(impl_->device, positions, indices))
        DrawMesh(mesh, transform, material);
}

void Renderer3D::Context::DrawMesh(const Mat4& transform, const Material3D& material) {
    DrawMeshAsset({}, transform, material);
}

void Renderer3D::Context::DrawMesh(const Mesh3D& mesh, const Mat4& transform,
                                   const Material3D& material) {
    auto texture = ResolveTexture(material.baseColorTexture, BaseColorSampling(material),
                                  TextureColorSpace::Srgb, AlphaMaskCutoff(material));
    DrawMesh(mesh, transform, material, texture.get());
}

void Renderer3D::Context::DrawMesh(const Mesh3D& mesh, const Mat4& transform,
                                   const Material3D& material, GpuTexture* texture) {
    DrawMeshWithTextures(mesh, transform, material, {texture});
}

void Renderer3D::Context::DrawMeshWithTextures(const Mesh3D& mesh, const Mat4& transform,
                                               const Material3D& material,
                                               const MaterialTextures3D& textures) {
    if (!impl_ || !impl_->active || !mesh.IsValid())
        return;
    auto lockedState = impl_->LockValidState();
    if (!lockedState)
        return;
    if (!mesh.vertices_->BelongsTo(*impl_->device) || !mesh.indices_->BelongsTo(*impl_->device))
        return;
    if (!(material.lodTransition >= -1 && material.lodTransition <= 1) ||
        (material.surface && !material.surface->IsValid()))
        return;
    const auto* texture = textures.baseColor;
    if ((texture && !texture->BelongsTo(*impl_->device)) ||
        (textures.normal && !textures.normal->BelongsTo(*impl_->device)) ||
        (textures.roughness && !textures.roughness->BelongsTo(*impl_->device)) ||
        (textures.metallic && !textures.metallic->BelongsTo(*impl_->device)) ||
        (textures.occlusion && !textures.occlusion->BelongsTo(*impl_->device)) ||
        (textures.emissive && !textures.emissive->BelongsTo(*impl_->device)) ||
        (textures.height && !textures.height->BelongsTo(*impl_->device)) ||
        (textures.detailColor && !textures.detailColor->BelongsTo(*impl_->device)) ||
        (textures.detailNormal && !textures.detailNormal->BelongsTo(*impl_->device)) ||
        (textures.detailRoughness && !textures.detailRoughness->BelongsTo(*impl_->device)) ||
        (!material.surface &&
         (textures.detailColor || textures.detailNormal || textures.detailRoughness)))
        return;
    const auto model = transform * Mat4::Translate(mesh.origin_);
    const auto relativeModel = Mat4::Translate(impl_->camera * -1) * model;
    Vec3 breakerMargin;
    if (mesh.ocean_ && material.water && impl_->coastalWater &&
        impl_->coastalWater->breakerHeight > 0) {
        const double height = impl_->coastalWater->breakerHeight;
        const auto inverse = relativeModel.InverseAffine();
        const auto sweep = inverse.TransformDirection({1.1 * height, 0, 0});
        const auto lift = inverse.TransformDirection({0, 1.6 * height, 0});
        breakerMargin = {std::abs(sweep.x) + std::abs(lift.x), std::abs(sweep.y) + std::abs(lift.y),
                         std::abs(sweep.z) + std::abs(lift.z)};
    }
    if (!std::isfinite(material.parallaxDepth) || material.parallaxDepth < 0 ||
        material.parallaxDepth > 1 ||
        (material.terrainLayer &&
         (!std::isfinite(material.terrainLayer->heightBlend) ||
          material.terrainLayer->heightBlend < 0 || material.terrainLayer->heightBlend > 1)))
        return;
    const auto& emission = material.emissive;
    if (!FitsGpuVector(emission) || std::min({emission.x, emission.y, emission.z}) < 0 ||
        std::max({emission.x, emission.y, emission.z}) > 65504)
        return;
    const auto& scatter = material.subsurfaceRadius;
    if (!std::isfinite(material.wettingResponse) || material.wettingResponse < 0 ||
        material.wettingResponse > 1 || !std::isfinite(material.windAmplitude) ||
        material.windAmplitude < 0 || material.windAmplitude > 10 || !FitsGpuVector(scatter) ||
        std::min({scatter.x, scatter.y, scatter.z}) < 0 ||
        std::max({scatter.x, scatter.y, scatter.z}) > 1 ||
        !std::isfinite(material.subsurfaceThickness) || material.subsurfaceThickness < 0 ||
        material.subsurfaceThickness > 1)
        return;
    if (material.windAmplitude > 0) {
        const auto inverse = relativeModel.InverseAffine();
        float margin = material.windAmplitude;
        for (const auto& interaction : impl_->settings.foliageInteractions)
            margin += material.windAmplitude * interaction.strength;
        const auto x = inverse.TransformDirection({margin, 0, 0});
        const auto y = inverse.TransformDirection({0, .75 * margin, 0});
        const auto z = inverse.TransformDirection({0, 0, margin});
        breakerMargin += Vec3{std::abs(x.x) + std::abs(y.x) + std::abs(z.x),
                              std::abs(x.y) + std::abs(y.y) + std::abs(z.y),
                              std::abs(x.z) + std::abs(y.z) + std::abs(z.z)};
    }
    const bool deferVisibility = impl_->settings.gpuFrustumCulling && material.gpuInstancing &&
                                 material.alphaMode != MaterialAlphaMode::Blend &&
                                 !material.water && !mesh.ocean_ && !mesh.skinBones_ &&
                                 material.triplanarScale == 0 &&
                                 mesh.vertices_->GetType() == BufferType::Vertex;
    const bool shadowOnly =
        !deferVisibility &&
        Rhi::OutsideClipVolume(impl_->viewProjection * relativeModel, mesh.minimum_ - breakerMargin,
                               mesh.maximum_ + breakerMargin);
    const bool outsideShadow =
        impl_->shadowProjection &&
        Rhi::OutsideClipVolume(*impl_->shadowProjection * relativeModel,
                               mesh.minimum_ - breakerMargin, mesh.maximum_ + breakerMargin);
    if (shadowOnly) {
        const bool opaqueCaster = !material.water && material.alphaMode != MaterialAlphaMode::Blend;
        const bool rasterCaster = opaqueCaster && impl_->shadowProjection && !outsideShadow;
        const auto& settings = impl_->settings;
        const bool useRays = settings.rayTracing.Enabled() ||
                             settings.radianceCascades.strength > 0 ||
                             ((settings.fog.density > 0 || !settings.fog.volumes.empty()) &&
                              settings.fog.rayTracedShadows);
        const bool rayCaster =
            opaqueCaster && !mesh.ocean_ && (useRays || impl_->shadowPointCount) &&
            impl_->device->GetInfo().rayTracing &&
            (useRays ||
             std::ranges::any_of(std::span(impl_->shadowPoints).first(impl_->shadowPointCount),
                                 [&](const GpuPointLight& light) {
                                     return IntersectsPointShadow(
                                         light, relativeModel, mesh.minimum_ - breakerMargin,
                                         mesh.maximum_ + breakerMargin, impl_->camera);
                                 }));
        if (!rasterCaster && !rayCaster) {
            ++impl_->stats.meshCount;
            return;
        }
    }
    if (!impl_->modern)
        impl_->modern = lockedState->CreateScene3DRenderer();
    if (!impl_->modern || impl_->modern->DrawCount() >= MaxSceneSubmissions) {
        ++impl_->stats.droppedDraws;
        return;
    }
    if (shadowOnly && impl_->shadowDraws >= MaxShadowOnlySubmissions) {
        ++impl_->stats.droppedShadowDraws;
        ++impl_->stats.meshCount;
        return;
    }
    auto normalSampling = material.textureSampling;
    normalSampling.normalMap = true;
    const bool packedTerrain = material.terrainLayer && material.terrainLayer->palette;
    normalSampling.mipSemantic =
        material.water || packedTerrain || (material.surface && material.surface->impostorDepth)
            ? TextureMipSemantic::Default
            : TextureMipSemantic::NormalVariance;
    auto roughnessSampling = material.textureSampling;
    roughnessSampling.mipSemantic =
        packedTerrain ? TextureMipSemantic::Default : TextureMipSemantic::PerceptualRoughness;
    std::array<Ref<GpuTexture>, 13> maps;
    const auto map = [this, &maps](size_t index, const std::string& path,
                                   TextureSampling sampling) {
        maps[index] = ResolveTexture(path, sampling, TextureColorSpace::Linear);
        return maps[index] ? maps[index]->handle_ : uint64{0};
    };
    const uint64 normal =
        textures.normal ? textures.normal->handle_ : map(0, material.normalTexture, normalSampling);
    const uint64 metallic = textures.metallic
                                ? textures.metallic->handle_
                                : map(1, material.metallicTexture, material.textureSampling);
    const uint64 roughness = textures.roughness
                                 ? textures.roughness->handle_
                                 : map(2, material.roughnessTexture, roughnessSampling);
    const uint64 occlusion = textures.occlusion
                                 ? textures.occlusion->handle_
                                 : map(3, material.occlusionTexture, material.textureSampling);
    const auto emissiveMap =
        textures.emissive ? nullptr
                          : ResolveTexture(material.emissiveTexture, material.textureSampling,
                                           TextureColorSpace::Srgb);
    const auto emissionTexture = textures.emissive
                                     ? textures.emissive->handle_
                                     : (emissiveMap ? emissiveMap->handle_ : uint64{0});
    Ref<GpuTexture> terrainBase;
    uint64 terrainColor = 0, terrainNormal = 0, terrainRoughness = 0, terrainHeight = 0;
    float heightBlend = 0;
    const bool relief = material.alphaMode == MaterialAlphaMode::Opaque && !material.water &&
                        !textures.unlitSprite &&
                        (material.parallaxDepth > 0 ||
                         (material.terrainLayer && material.terrainLayer->heightBlend > 0));
    const uint64 height = !relief ? 0
                          : textures.height
                              ? textures.height->handle_
                              : map(6, material.heightTexture, material.textureSampling);
    Vec4 albedo = material.albedoColor;
    if (material.terrainLayer && material.alphaMode == MaterialAlphaMode::Opaque &&
        !material.water) {
        const auto& layer = *material.terrainLayer;
        terrainBase = ResolveTexture(layer.baseColorTexture, material.textureSampling,
                                     TextureColorSpace::Srgb);
        if (terrainBase) {
            terrainColor = terrainBase->handle_;
            terrainNormal = map(4, layer.normalTexture, normalSampling);
            terrainRoughness = map(5, layer.roughnessTexture,
                                   layer.palette ? material.textureSampling : roughnessSampling);
            if (relief) {
                terrainHeight = map(7, layer.heightTexture, material.textureSampling);
                heightBlend = layer.heightBlend;
            }
            albedo.w = 1;
        }
    }
    const bool alphaCoverage = texture && texture->alphaMaskCutoff_ > 0 &&
                               texture->alphaMaskCutoff_ == AlphaMaskCutoff(material);
    const auto* normalMap = textures.normal ? textures.normal : maps[0].get();
    const uint32 sampling =
        (material.gpuInstancing ? LUX_FORGE_GPU_INSTANCING : 0u) |
        (textures.granularSurface ? LUX_FORGE_SAMPLING_GRAINS : 0u) |
        (normalMap && normalMap->normalVariance_ ? LUX_FORGE_NORMAL_VARIANCE : 0u) |
        (maps[4] && maps[4]->normalVariance_ ? LUX_FORGE_LAYER_NORMAL_VARIANCE : 0u) |
        (material.textureSampling.addressMode == TextureAddressMode::Repeat ? 1u : 0u) |
        (material.textureSampling.anisotropic ? 2u : 0u) | (alphaCoverage ? 4u : 0u) |
        (textures.unlitSprite ? LUX_FORGE_SAMPLING_UNLIT : 0u) |
        (!material.water && material.specularAntialiasing ? LUX_FORGE_SAMPLING_SPECULAR_AA : 0u) |
        (material.water && material.specularAntialiasing ? LUX_FORGE_SAMPLING_WATER_SPECULAR_AA
                                                         : 0u) |
        (terrainColor && terrainRoughness && material.terrainLayer->palette
             ? LUX_FORGE_SAMPLING_TERRAIN_PALETTE
             : 0u);
    Vec4 water{0, 0, 0, 0};
    if (material.water) {
        const auto airToWater = material.water->indexOfRefraction;
        const auto absorption = material.water->absorption;
        if (!std::isfinite(material.water->rippleStrength) || material.water->rippleStrength < 0 ||
            material.water->rippleStrength > 1 || !std::isfinite(airToWater) || airToWater <= 1 ||
            airToWater > 2.5 || !std::isfinite(absorption.x) || !std::isfinite(absorption.y) ||
            !std::isfinite(absorption.z) ||
            std::min({absorption.x, absorption.y, absorption.z}) < 0 ||
            std::max({absorption.x, absorption.y, absorption.z}) > 100) {
            impl_->Report("water",
                          "Invalid water material absorption, ripple strength or refractive index");
            return;
        }
        water = {static_cast<float>(absorption.x), static_cast<float>(absorption.y),
                 static_cast<float>(absorption.z), airToWater};
    }
    const auto& settings = impl_->settings;
    uint32 shadowPageMask =
        settings.virtualShadows && impl_->shadowProjection
            ? Rhi::VirtualShadowPageMask(
                  *impl_->shadowProjection, relativeModel, mesh.minimum_ - breakerMargin,
                  mesh.maximum_ + breakerMargin, settings.shadowResolution,
                  settings.shadowNormalBias, settings.shadowLightAngularRadius > 0 ? 41. : 2.)
            : LUX_VIRTUAL_SHADOW_ALL_PAGES;
    if (outsideShadow) {
        shadowPageMask = 0;
    } else if (impl_->shadowProjection && settings.cascadedShadows && !settings.virtualShadows &&
               !mesh.skinBones_ && !mesh.ocean_ && !material.water && material.windAmplitude == 0 &&
               material.alphaMode != MaterialAlphaMode::Blend) {
        shadowPageMask = 1u << 3;
        for (size_t i = 0; i < impl_->innerShadowVolumes.size(); ++i) {
            if (!Rhi::OutsideClipVolume(impl_->innerShadowVolumes[i] * relativeModel, mesh.minimum_,
                                        mesh.maximum_))
                shadowPageMask |= 1u << i;
        }
    }
    Vec4 lobes{0, 0, 0, 0}, optics{0, 0, 0, 0}, specular{0, 0, 0, 0};
    std::array<uint64, 5> surfaceMaps{};
    if (const auto& surface = material.surface) {
        if (!textures.detailColor)
            maps[10] = ResolveTexture(surface->detailColorTexture, material.textureSampling,
                                      TextureColorSpace::Srgb);
        surfaceMaps = {
            map(8, surface->thicknessTexture, material.textureSampling),
            map(9, surface->coatNormalTexture, normalSampling),
            textures.detailColor ? textures.detailColor->handle_
                                 : (maps[10] ? maps[10]->handle_ : 0),
            textures.detailNormal ? textures.detailNormal->handle_
                                  : map(11, surface->detailNormalTexture, normalSampling),
            textures.detailRoughness ? textures.detailRoughness->handle_
                                     : map(12, surface->detailRoughnessTexture, roughnessSampling)};
        uint32 flags = surface->impostorDepth ? 32u : 0u;
        const auto* detail = textures.detailNormal ? textures.detailNormal : maps[11].get();
        if (detail && detail->normalVariance_)
            flags |= 64u;
        for (uint32 index = 0; index < surfaceMaps.size(); ++index)
            if (surfaceMaps[index])
                flags |= 1u << index;
        lobes = {float(uint32(surface->model) + 1u), surface->clearCoat, surface->coatRoughness,
                 surface->anisotropy};
        optics = {surface->sheen, surface->indexOfRefraction, surface->transmission,
                  surface->detailScale};
        specular = {float(surface->specularTint.x), float(surface->specularTint.y),
                    float(surface->specularTint.z), float(flags)};
    }
    uint64 instance = material.motionInstance;
    if (!instance && (material.water || material.windAmplitude > 0 ||
                      (texture && material.alphaMode == MaterialAlphaMode::Mask))) {
        // Untagged static placements of one mesh need distinct foliage coverage and water history.
        // Hash the caller's double-precision transform, excluding camera and changing mesh origin.
        instance = 14695981039346656037ull;
        for (double coefficient : transform.elements)
            instance = (instance ^ std::bit_cast<uint64>(coefficient)) * 1099511628211ull;
        instance |= uint64{1} << 63;
    }
    Ref<GpuBuffer> prior;
    const bool needsVertices =
        !shadowOnly && !mesh.ocean_ && !mesh.skinBones_ && instance &&
        (settings.temporalAntialiasing || settings.dlss ||
         settings.temporalDebugView != TemporalDebugView::Off || settings.motionBlurShutter > 0.f ||
         settings.physicalCamera.motionBlur);
    if (needsVertices) {
        const auto found = impl_->previousVertices.find(mesh.indices_->handle_);
        if (found != impl_->previousVertices.end() &&
            found->second->GetSize() == mesh.vertices_->GetSize())
            prior = found->second;
    }
    const float projectionScale =
        material.alphaMode == MaterialAlphaMode::Opaque && !material.water &&
                !material.terrainLayer && !material.surface && material.parallaxDepth == 0 &&
                !textures.unlitSprite && std::isfinite(material.triplanarScale)
            ? std::clamp(material.triplanarScale, 0.f, 512.f)
            : 0.f;
    if (!impl_->modern->AddDraw(
            {mesh.vertices_->handle_,
             mesh.indices_->handle_,
             texture ? texture->handle_ : 0,
             mesh.indexCount_,
             model,
             albedo,
             material.metallic,
             material.roughness,
             static_cast<uint32>(material.alphaMode),
             material.alphaCutoff,
             material.doubleSided,
             normal,
             metallic,
             roughness,
             occlusion,
             material.normalScale,
             material.occlusionStrength,
             sampling,
             shadowOnly,
             water,
             shadowPageMask,
             terrainColor,
             terrainNormal,
             terrainRoughness,
             instance,
             mesh.geometryRevision_,
             {material.wettingResponse * settings.surfaceWetness,
              material.water
                  ? material.water->rippleStrength
                  : (impl_->coastalWater && impl_->coastalWater->arc ? material.wettingResponse
                                                                     : 0.f),
              impl_->settings.rainfall, material.surface ? material.surface->foliageSnow : 0.f},
             {material.windAmplitude, float(scatter.x), float(scatter.y), float(scatter.z)},
             material.subsurfaceThickness,
             material.emissive,
             emissionTexture,
             height,
             terrainHeight,
             material.parallaxDepth,
             heightBlend,
             prior ? prior->handle_ : 0,
             lobes,
             optics,
             specular,
             surfaceMaps,
             material.lodTransition,
             projectionScale,
             deferVisibility,
             mesh.minimum_ - breakerMargin,
             mesh.maximum_ + breakerMargin}))
        return;
    if (shadowOnly)
        ++impl_->shadowDraws;
    ++impl_->stats.meshCount;
    lockedState->RetainGeometry(mesh.vertices_, mesh.indices_);
    if (needsVertices) {
        impl_->submittedVertices[mesh.indices_->handle_] = mesh.vertices_;
        if (prior && prior != mesh.vertices_)
            lockedState->RetainGeometry(prior, mesh.indices_);
    }
    ++impl_->stats.drawCalls;
}

Ref<GpuTexture>
Renderer3D::Context::ResolveTexture(const std::string& path, TextureSampling sampling,
                                    TextureColorSpace colorSpace, float alphaMaskCutoff,
                                    const Ref<ModelAsset>& model, int32 modelTextureIndex,
                                    TextureChannel channel) {
    if (path.empty() || !impl_ || !impl_->LockValidState())
        return nullptr;
    const ModelTexture* modelTexture = nullptr;
    if (model) {
        if (modelTextureIndex < 0 ||
            static_cast<size_t>(modelTextureIndex) >= model->textures.size())
            return nullptr;
        modelTexture = &model->textures[static_cast<size_t>(modelTextureIndex)];
    }
    const auto& file = modelTexture ? modelTexture->path : path;
    if (!sampling.mipmaps)
        alphaMaskCutoff = 0;
    const auto key = MaterialKey(path, sampling, colorSpace, alphaMaskCutoff, model,
                                 modelTextureIndex, static_cast<size_t>(channel));
    auto found = impl_->textures.find(key);
    if (found == impl_->textures.end()) {
        if (impl_->textures.size() >= MaxCachedAssets) {
            const auto oldest = std::min_element(
                impl_->textures.begin(), impl_->textures.end(),
                [](const auto& a, const auto& b) { return a.second.used < b.second.used; });
            impl_->textureBytes -= oldest->second.bytes;
            impl_->textures.erase(oldest);
        }
        found = impl_->textures.emplace(key, Impl::CachedTexture{}).first;
    }
    auto& cached = found->second;
    const bool firstUse = cached.used <= impl_->sceneStart;
    cached.used = ++impl_->sequence;
    auto state = impl_->TextureState(file);
    const auto revision = state.revision;
    if (cached.attempted != revision || (model && cached.model.lock() != model)) {
        const auto label =
            modelTexture ? path + " / glTF 이미지 " + std::to_string(modelTextureIndex) : path;
        const auto refresh = [&] {
            const auto retry = [&] {
                cached.attempted = cached.probedRevision = std::numeric_limits<uint64>::max();
                impl_->materialTexturesPending = true;
            };
            Ref<MaterialTextureRequest> ready;
            auto request = impl_->pendingMaterials.find(key);
            if (request != impl_->pendingMaterials.end() &&
                (request->second->revision != revision || request->second->model != model)) {
                impl_->pendingMaterials.erase(request);
                request = impl_->pendingMaterials.end();
            }
            if (cached.overBudget && cached.probedRevision == revision &&
                cached.probedModel.lock() == model)
                return;
            if (request != impl_->pendingMaterials.end()) {
                auto& pending = *request->second;
                pending.lastFrame = impl_->device->GetFrameStats().frameIndex;
                if (!pending.ready.load(std::memory_order_acquire) ||
                    (pending.prepared && impl_->lastMaterialUploadFrame == pending.lastFrame)) {
                    impl_->materialTexturesPending = true;
                    return;
                }
                ready = std::move(request->second);
                impl_->pendingMaterials.erase(request);
                if (ready->version && !AssetManager::IsCurrent(*ready->version)) {
                    retry();
                    return;
                }
            } else {
                if (cached.probedRevision != revision || cached.probedModel.lock() != model ||
                    (cached.probedVersion && !AssetManager::IsCurrent(*cached.probedVersion))) {
                    const bool embedded = modelTexture && !modelTexture->embedded.empty();
                    cached.probedVersion =
                        embedded ? nullptr : AssetManager::CaptureFileVersion(file);
                    int probeWidth = 0, probeHeight = 0;
                    const bool knownSize =
                        embedded
                            ? AssetManager::ProbeTextureDimensions(modelTexture->embedded,
                                                                   probeWidth, probeHeight)
                            : cached.probedVersion &&
                                  (modelTexture || AssetManager::IsBaseColorTextureFile(file)) &&
                                  AssetManager::ProbeTextureDimensions(file, probeWidth,
                                                                       probeHeight);
                    cached.probedRevision = revision;
                    cached.probedModel = model;
                    cached.preparationBytes =
                        knownSize && size_t(probeWidth) * probeHeight >= MaterialTextureAsyncPixels
                            ? Rhi::GetTextureLayout(probeWidth, probeHeight, sampling.mipmaps).bytes
                            : 0;
                    cached.mipWidth = cached.preparationBytes && sampling.mipmaps ? probeWidth : 0;
                    cached.mipHeight = cached.mipWidth ? probeHeight : 0;
                    cached.targetMip = 0;
                }
                if (cached.preparationBytes &&
                    cached.preparationBytes <= PendingMaterialTextureBudget) {
                    impl_->materialTexturesPending = true;
                    if (impl_->pendingMaterials.size() >= MaxPendingMaterialTextures)
                        return;
                    size_t reserved = cached.preparationBytes;
                    for (const auto& entry : impl_->pendingMaterials)
                        reserved += entry.second->reservedBytes;
                    if (reserved > PendingMaterialTextureBudget)
                        return;
                    for (const auto& preload : impl_->preloads) {
                        auto staged = preload->Take(key);
                        if (!staged || staged->revision != revision || staged->model != model ||
                            (staged->version && !AssetManager::IsCurrent(*staged->version)))
                            continue;
                        staged->lastFrame = impl_->device->GetFrameStats().frameIndex;
                        impl_->pendingMaterials.emplace(key, std::move(staged));
                        return;
                    }
                    auto pending = CreateRef<MaterialTextureRequest>();
                    pending->version = cached.probedVersion;
                    pending->file = file;
                    pending->model = model;
                    pending->textureIndex = modelTextureIndex;
                    pending->channel = static_cast<size_t>(channel);
                    pending->sampling = sampling;
                    pending->colorSpace = colorSpace;
                    pending->alphaMaskCutoff = std::ceil(alphaMaskCutoff * 255.f) / 255.f;
                    pending->revision = revision;
                    pending->lastFrame = impl_->device->GetFrameStats().frameIndex;
                    pending->reservedBytes = cached.preparationBytes;
                    if (materialWorker.Enqueue(pending))
                        impl_->pendingMaterials.emplace(key, std::move(pending));
                    return;
                }
            }
            cached.attempted = revision;
            cached.model = model;
            int width = 0, height = 0;
            std::vector<uint8> pixels;
            const bool decoded =
                ready ? ready->decoded
                      : DecodeMaterialPixels(file, modelTexture, static_cast<size_t>(channel),
                                             width, height, pixels);
            if (ready) {
                if (decoded && !ready->prepared) {
                    cached.error = "텍스처 밉을 준비하지 못했습니다: " + label;
                    return;
                }
                width = ready->width;
                height = ready->height;
                if (ready->prepared && cached.targetMip > 0 &&
                    cached.targetMip <= ready->tail.size()) {
                    auto& level = ready->tail[cached.targetMip - 1];
                    width = level.width;
                    height = level.height;
                    ready->pixels = std::move(level.pixels);
                    ready->tail.erase(ready->tail.begin(), ready->tail.begin() + cached.targetMip);
                }
            }
            const size_t bytes = Rhi::GetTextureLayout(width, height, sampling.mipmaps).bytes;
            const bool room = decoded && bytes &&
                              MakeCacheRoom(impl_->textures, found, impl_->textureBytes, bytes,
                                            MaterialTextureBudget);
            auto next = CreateRef<GpuTexture>();
            bool uploaded = false;
            if (room && ready) {
                if (!file.empty() && AssetManager::GetTextureRevision(file) != revision) {
                    retry();
                    return;
                }
                impl_->lastMaterialUploadFrame = impl_->device->GetFrameStats().frameIndex;
                uploaded = next->Upload(impl_->device, width, height, ready->pixels.data(),
                                        ready->tail, TextureFilter::Linear, colorSpace, sampling,
                                        ready->alphaMaskCutoff);
                if (uploaded &&
                    ((!file.empty() && AssetManager::GetTextureRevision(file) != revision) ||
                     (ready->version && !AssetManager::IsCurrent(*ready->version)))) {
                    retry();
                    return;
                }
            } else if (room) {
                uploaded =
                    next->Initialize(impl_->device, width, height, pixels.data(),
                                     TextureFilter::Linear, colorSpace, sampling, alphaMaskCutoff);
            }
            if (uploaded) {
                impl_->textureBytes = impl_->textureBytes - cached.bytes + bytes;
                cached.texture = std::move(next);
                cached.bytes = bytes;
                cached.error.clear();
            } else {
                cached.error = !decoded ? "텍스처 파일을 디코딩하지 못했습니다: " + label
                               : !room
                                   ? "텍스처 캐시 예산을 초과했습니다: " + label
                                   : "GPU 텍스처 업로드 실패: " + impl_->device->GetLastError() +
                                         " / " + label;
            }
        };
        try {
            refresh();
        } catch (const std::exception&) {
            cached.attempted = revision;
            cached.model = model;
            cached.error = "기본 색상 텍스처 갱신에 실패했습니다: " + label;
        }
    }
    if (firstUse) {
        impl_->requestedBytes += std::max(cached.preparationBytes, cached.bytes);
        impl_->constrained |= cached.targetMip != 0 || cached.overBudget;
    }
    auto error = std::move(state.error);
    if (error.empty())
        error = cached.error;
    if (!error.empty() && cached.texture)
        error += " (이전 정상 텍스처 유지)";
    impl_->Report("texture:" + (modelTexture ? key : path), error);
    if (impl_->active && cached.texture)
        impl_->frameTextures.push_back(cached.texture);
    return cached.texture;
}

bool Renderer3D::Context::DrawMeshAsset(const std::string& path, const Mat4& transform,
                                        const Material3D& material, int32 modelSubmesh, int32 clip,
                                        double time, uint64 instance, const ModelPose* overridePose,
                                        uint64 poseRevision,
                                        const Ref<const ModelPose>& poseOwner) {
    if (modelSubmesh == -1 && ModelAsset::IsGltfPath(path)) {
        if (!impl_ || !impl_->active || !impl_->LockValidState())
            return false;
        std::string error;
        const auto model = impl_->LoadSceneModel(path, error);
        return DrawGltfParts(model, transform, modelSubmesh, [&](const Mat4& world, int32 part) {
            return DrawMeshAssetImpl(path, world, material, part, clip, time, instance,
                                     overridePose, poseRevision, poseOwner, &model, error);
        });
    }
    return DrawMeshAssetImpl(path, transform, material, modelSubmesh, clip, time, instance,
                             overridePose, poseRevision, poseOwner);
}

bool Renderer3D::Context::DrawMeshAssetImpl(const std::string& path, const Mat4& transform,
                                            const Material3D& material, int32 modelSubmesh,
                                            int32 clip, double time, uint64 instance,
                                            const ModelPose* overridePose, uint64 poseRevision,
                                            const Ref<const ModelPose>& poseOwner,
                                            const Ref<ModelAsset>* gltfModel,
                                            const std::string& gltfError) {
    if (!impl_ || !impl_->active || !impl_->LockValidState())
        return false;
    const bool gltf = modelSubmesh >= 0 && ModelAsset::IsGltfPath(path);
    std::string key = path;
    if (modelSubmesh >= 0) {
        key.push_back('\0');
        key += std::to_string(modelSubmesh) + ":" + std::to_string(instance);
        // A host without an instance ID can still draw distinct poses in the same frame.
        if (instance == 0 && clip >= 0)
            key += ":" + std::to_string(clip) + ":" + std::to_string(std::bit_cast<uint64>(time));
    }
    auto found = impl_->meshes.find(key);
    if (found == impl_->meshes.end()) {
        if (impl_->meshes.size() >= MaxCachedAssets) {
            const auto oldest = std::min_element(
                impl_->meshes.begin(), impl_->meshes.end(),
                [](const auto& a, const auto& b) { return a.second.used < b.second.used; });
            impl_->meshBytes -= oldest->second.bytes;
            impl_->meshes.erase(oldest);
        }
        found = impl_->meshes.emplace(key, Impl::CachedMesh{}).first;
    }
    auto& cached = found->second;
    cached.used = ++impl_->sequence;
    const auto revision =
        path.empty() || modelSubmesh >= 0 ? uint64{1} : AssetManager::GetMeshRevision(path);
    const auto paths = MaterialTexturePaths(material);
    const bool requiresUv =
        material.terrainLayer.has_value() ||
        std::any_of(paths.begin(), paths.end(), [](const auto* path) { return !path->empty(); });
    if (modelSubmesh >= 0) {
        std::string error = gltfModel ? gltfError : std::string{};
        auto model = gltfModel ? *gltfModel : impl_->LoadSceneModel(path, error);
        const auto loadWarning = gltf && model ? std::exchange(error, {}) : std::string{};
        if ((!overridePose && !std::isfinite(time)) || clip < -1) {
            model.reset();
            error = "모델 애니메이션 시간 또는 클립 번호가 올바르지 않습니다.";
        }
        if (model && static_cast<size_t>(modelSubmesh) < model->submeshes.size()) {
            const auto index = static_cast<size_t>(modelSubmesh);
            const auto& part = model->submeshes[index];
            const auto* imported = gltf ? SubmeshMaterial(*model, part) : nullptr;
            const bool importedUv =
                imported && (imported->baseColorTexture >= 0 || imported->normalTexture >= 0 ||
                             imported->metallicTexture >= 0 || imported->roughnessTexture >= 0 ||
                             imported->occlusionTexture >= 0 || imported->emissiveTexture >= 0);
            if (overridePose && (index >= overridePose->submeshes.size() ||
                                 overridePose->submeshes[index].size() != part.vertices.size())) {
                impl_->Report("mesh:" + key,
                              "모델 포즈의 정점 데이터가 하위 메시와 일치하지 않습니다: " + path);
                return false;
            }
            const auto& renderSettings = impl_->settings;
            const bool rasterOnly =
                !(renderSettings.rayTracing.Enabled() || impl_->shadowPointCount != 0 ||
                  renderSettings.radianceCascades.strength > 0.f ||
                  (renderSettings.fog.density > 0.f && renderSettings.fog.rayTracedShadows));
            const bool skinOnGpu = rasterOnly && material.gpuSkinning && instance && part.skinned &&
                                   !part.morphTargets && !part.bones.empty() &&
                                   part.bones.size() <= 1024;
            const bool canStream =
                rasterOnly && !skinOnGpu && instance && clip >= 0 && part.skinned;
            const bool ownsPose = overridePose && poseOwner.get() == overridePose;
            const bool poseMatches = overridePose ? ownsPose && cached.usesOverride &&
                                                        cached.pose.lock() == poseOwner &&
                                                        cached.poseRevision == poseRevision
                                                  : !cached.usesOverride && cached.time == time;
            if ((requiresUv || importedUv) && !part.hasTexCoords) {
                error = "텍스처를 적용할 UV 좌표가 없는 모델입니다: " + path;
            } else if (cached.model != model || cached.clip != clip || !poseMatches ||
                       cached.requestedGpuSkinning != skinOnGpu ||
                       (!canStream && cached.mesh && cached.mesh->stream_)) {
                Ref<const ModelPose> evaluated;
                const auto compact =
                    part.skinned && !overridePose
                        ? model->EvaluateSkinningPose(time, clip, !skinOnGpu, error)
                        : nullptr;
                if (!compact && !overridePose && (clip >= 0 || part.skinned || part.morphTargets))
                    evaluated = model->EvaluateShared(time, clip, error);
                const auto* pose = overridePose ? overridePose : evaluated.get();
                const auto* prepared = compact && index < compact->palettes.size()
                                           ? &compact->palettes[index]
                                           : nullptr;
                if ((pose && index >= pose->submeshes.size()) ||
                    (compact && !prepared &&
                     (index >= compact->positions.size() || index >= compact->normals.size()))) {
                    impl_->Report("mesh:" + key, "모델 포즈에 하위 메시가 없습니다: " + path);
                    return false;
                }
                const auto* source = pose ? &pose->submeshes[index] : &part.vertices;
                const auto* positions = compact && !prepared ? &compact->positions[index] : nullptr;
                const auto* normals = compact && !prepared ? &compact->normals[index] : nullptr;
                if (source->size() != part.vertices.size() ||
                    (prepared && prepared->vertexCount != source->size()) ||
                    (positions && positions->size() != source->size()) ||
                    (normals && normals->size() != source->size())) {
                    impl_->Report("mesh:" + key, "FBX 스키닝 정점 수가 변경되었습니다: " + path);
                    return false;
                }
                if (error.empty()) {
                    const size_t vertexBytes = source->size() * sizeof(RenderVertex);
                    size_t bytes = vertexBytes + part.indices.size() * sizeof(uint32);
                    const bool room = impl_->MakeMeshRoom(found, bytes);
                    bool uploaded = false;
                    bool retrySkin = false;
                    const auto* transforms = compact ? &compact->nodeWorldTransforms
                                             : pose  ? &pose->nodeWorldTransforms
                                                     : nullptr;
                    if (room && skinOnGpu && transforms && !source->empty() &&
                        part.node < transforms->size()) {
                        ModelSkinPalette checked;
                        const ModelSkinPalette* skin = prepared;
                        if (!skin) {
                            checked =
                                ModelAsset::ValidateSkin(part, *transforms, *source, positions);
                            skin = &checked;
                        }
                        if (!skin->matrices.empty()) {
                            auto candidate =
                                cached.model == model && cached.mesh && cached.mesh->skinBones_
                                    ? cached.mesh
                                    : Ref<Mesh3D>{};
                            if (!candidate)
                                candidate = impl_->NewSkin(model, part);
                            uploaded =
                                candidate &&
                                candidate->UpdateSkin(skin->matrices, skin->minimum, skin->maximum);
                            retrySkin = !uploaded;
                            if (uploaded)
                                cached.mesh = std::move(candidate);
                        }
                    }
                    if (room && !uploaded) {
                        if (compact && !normals) {
                            evaluated = model->EvaluateShared(time, clip, error);
                            if (!evaluated || index >= evaluated->submeshes.size() ||
                                evaluated->submeshes[index].size() != part.vertices.size()) {
                                impl_->Report("mesh:" + key,
                                              error.empty()
                                                  ? "CPU 스키닝 포즈가 모델과 일치하지 않습니다: " +
                                                        path
                                                  : error);
                                return false;
                            }
                            source = &evaluated->submeshes[index];
                        }
                        const auto vertexAt = [&](size_t i) -> Vertex3D {
                            const auto& v = (*source)[i];
                            if (normals)
                                return {(*positions)[i], (*normals)[i], v.texCoords};
                            return {v.position, v.normal, v.texCoords};
                        };
                        const size_t streamBytes = bytes + 2 * vertexBytes;
                        const bool stream =
                            canStream &&
                            impl_->PrepareSkinStream(source->size(), streamBytes, cached.bytes);
                        if (cached.model == model && cached.mesh &&
                            bool(cached.mesh->stream_) == stream) {
                            std::vector<RenderVertex> scratch;
                            uploaded = cached.mesh->UpdateVertexData(
                                source->size(), vertexAt, stream ? impl_->skinStaging : scratch);
                        }
                        if (!uploaded) {
                            std::vector<Vertex3D> vertices;
                            vertices.reserve(source->size());
                            for (size_t i = 0; i < source->size(); ++i)
                                vertices.push_back(vertexAt(i));
                            auto mesh = CreateRef<Mesh3D>();
                            uploaded = (stream && mesh->UploadStreamed(impl_->device, vertices,
                                                                       part.indices)) ||
                                       mesh->Upload(impl_->device, vertices, part.indices);
                            if (uploaded) {
                                if (mesh->stream_)
                                    std::vector<RenderVertex>().swap(mesh->stream_->vertices);
                                cached.mesh = std::move(mesh);
                            }
                        }
                        if (uploaded && cached.mesh->stream_)
                            bytes = streamBytes;
                    }
                    if (uploaded) {
                        impl_->meshBytes = impl_->meshBytes - cached.bytes + bytes;
                        cached.bytes = bytes;
                        cached.model = std::move(model);
                        cached.clip = clip;
                        cached.time = time;
                        cached.usesOverride = overridePose != nullptr;
                        cached.requestedGpuSkinning = skinOnGpu && !retrySkin;
                        cached.pose = ownsPose ? poseOwner : Ref<const ModelPose>{};
                        cached.poseRevision = poseRevision;
                        cached.hasUvs = part.hasTexCoords;
                        cached.error.clear();
                    } else {
                        error = room ? "모델 메시 업로드에 실패했습니다: " + path
                                     : "메시 캐시 예산을 초과했습니다: " + path;
                    }
                }
            } else {
                cached.error.clear();
            }
        } else if (model) {
            error = "모델 하위 메시 번호가 올바르지 않습니다: " + path;
        }
        if (error.empty())
            error = loadWarning;
        if (!error.empty())
            cached.error = std::move(error);
    } else if (cached.attempted != revision || (cached.uvBlocked && !requiresUv) ||
               (requiresUv && !cached.hasUvs && !cached.uvBlocked)) {
        cached.attempted = revision;
        cached.uvBlocked = false;
        try {
            Ref<const RawMeshData> raw;
            std::vector<Vertex3D> vertices;
            std::vector<uint32> indices;
            bool loaded = path.empty();
            if (path.empty()) {
                for (size_t face = 0; face < 6; ++face) {
                    const auto normal = (CubePositions[CubeIndices[face * 6 + 1]] -
                                         CubePositions[CubeIndices[face * 6]])
                                            .Cross(CubePositions[CubeIndices[face * 6 + 2]] -
                                                   CubePositions[CubeIndices[face * 6]])
                                            .Normalized();
                    for (size_t corner = 0; corner < 6; ++corner) {
                        indices.push_back(static_cast<uint32>(vertices.size()));
                        vertices.push_back({CubePositions[CubeIndices[face * 6 + corner]], normal,
                                            CubeFaceUv[corner]});
                    }
                }
            } else if ((raw = AssetManager::LoadMeshShared(path))) {
                loaded = true;
                cached.attempted = raw->revision;
                vertices.reserve(raw->vertices.size() / 3);
                for (size_t i = 0; i < raw->vertices.size() / 3; ++i)
                    vertices.push_back(
                        {{raw->vertices[i * 3], raw->vertices[i * 3 + 1], raw->vertices[i * 3 + 2]},
                         {raw->normals[i * 3], raw->normals[i * 3 + 1], raw->normals[i * 3 + 2]},
                         {raw->texCoords[i * 2], raw->texCoords[i * 2 + 1]}});
                indices = raw->indices;
            }
            const bool missingUv = loaded && requiresUv && !path.empty() && !raw->hasTexCoords;
            if (missingUv) {
                loaded = false;
                cached.uvBlocked = true;
            }
            const size_t bytes =
                vertices.size() * sizeof(RenderVertex) + indices.size() * sizeof(uint32);
            const bool room = loaded && impl_->MakeMeshRoom(found, bytes);
            auto next = CreateRef<Mesh3D>();
            if (room && next->Upload(impl_->device, vertices, indices)) {
                impl_->meshBytes = impl_->meshBytes - cached.bytes + bytes;
                cached.mesh = std::move(next);
                cached.bytes = bytes;
                cached.error.clear();
                cached.hasUvs = path.empty() || raw->hasTexCoords;
                cached.minimum = path.empty() ? Vec3{-.5f, -.5f, -.5f} : raw->boundsMin;
                cached.maximum = path.empty() ? Vec3{.5f, .5f, .5f} : raw->boundsMax;
            } else {
                const auto asset = path.empty() ? std::string("기본 큐브") : path;
                cached.error = missingUv ? "텍스처를 적용할 UV 좌표가 없는 모델입니다: " + asset
                               : !loaded ? "모델 메시를 읽지 못했습니다: " + asset
                               : !room   ? "메시 캐시 예산을 초과했습니다: " + asset
                                       : "GPU 메시 업로드 실패: " + impl_->device->GetLastError() +
                                             " / " + asset;
            }
        } catch (const std::exception&) {
            cached.error = "3D 메시 갱신에 실패했습니다: " + path;
        }
    }
    auto error =
        path.empty() || modelSubmesh >= 0 ? std::string{} : AssetManager::GetAssetError(path);
    if (error.empty())
        error = cached.error;
    if (!error.empty() && cached.mesh)
        error += " (이전 정상 메시 유지)";
    impl_->Report("mesh:" + key, error);
    if (!cached.mesh) {
        Material3D placeholder;
        placeholder.albedoColor = {.85f, .15f, .25f, 1};
        DrawMesh(CubePositions, CubeIndices, transform, placeholder);
        return false;
    }
    const auto previous = impl_->stats.meshCount;
    auto drawable = material;
    if (!drawable.motionInstance)
        drawable.motionInstance = instance;
    if (!cached.hasUvs) {
        drawable.baseColorTexture.clear();
        drawable.normalTexture.clear();
        drawable.metallicTexture.clear();
        drawable.roughnessTexture.clear();
        drawable.occlusionTexture.clear();
        drawable.emissiveTexture.clear();
        drawable.heightTexture.clear();
        drawable.terrainLayer.reset();
    }
    const auto* source =
        cached.model && modelSubmesh >= 0 &&
                static_cast<size_t>(modelSubmesh) < cached.model->submeshes.size()
            ? SubmeshMaterial(*cached.model,
                              cached.model->submeshes[static_cast<size_t>(modelSubmesh)])
            : nullptr;
    if (source && !drawable.overrideEmissive && drawable.emissive.x == 0 &&
        drawable.emissive.y == 0 && drawable.emissive.z == 0)
        drawable.emissive = source->emissive;
    const auto emissive =
        source && cached.hasUvs && drawable.emissiveTexture.empty() &&
                drawable.emissive.Dot(drawable.emissive) > 0
            ? ResolveTexture(path, drawable.textureSampling, TextureColorSpace::Srgb, 0,
                             cached.model, source->emissiveTexture)
            : nullptr;
    const auto* imported = gltf ? source : nullptr;
    if (!imported) {
        const auto base = ResolveTexture(drawable.baseColorTexture, BaseColorSampling(drawable),
                                         TextureColorSpace::Srgb, AlphaMaskCutoff(drawable));
        DrawMeshWithTextures(*cached.mesh, transform, drawable,
                             {.baseColor = base.get(), .emissive = emissive.get()});
        return impl_->stats.meshCount > previous;
    }
    drawable.albedoColor = imported->baseColor;
    drawable.metallic = imported->metallic;
    drawable.roughness = imported->roughness;
    drawable.doubleSided = imported->doubleSided;
    drawable.alphaMode = imported->alphaMode == ModelAlphaMode::Mask    ? MaterialAlphaMode::Mask
                         : imported->alphaMode == ModelAlphaMode::Blend ? MaterialAlphaMode::Blend
                                                                        : MaterialAlphaMode::Opaque;
    drawable.alphaCutoff = imported->alphaCutoff;
    drawable.normalScale = imported->normalScale;
    drawable.occlusionStrength = imported->occlusionStrength;
    if (cached.hasUvs) {
        const auto sample = drawable.textureSampling;
        const auto base =
            drawable.baseColorTexture.empty()
                ? ResolveTexture(path, BaseColorSampling(drawable), TextureColorSpace::Srgb,
                                 AlphaMaskCutoff(drawable), cached.model,
                                 imported->baseColorTexture)
                : ResolveTexture(drawable.baseColorTexture, BaseColorSampling(drawable),
                                 TextureColorSpace::Srgb, AlphaMaskCutoff(drawable));
        auto normalSample = sample;
        normalSample.normalMap = true;
        normalSample.mipSemantic =
            drawable.water ? TextureMipSemantic::Default : TextureMipSemantic::NormalVariance;
        const auto normal = drawable.normalTexture.empty()
                                ? ResolveTexture(path, normalSample, TextureColorSpace::Linear, 0,
                                                 cached.model, imported->normalTexture)
                                : nullptr;
        const auto map = [&](int32 index, const std::string& overridePath, TextureChannel channel) {
            auto filtering = sample;
            if (channel == TextureChannel::Green)
                filtering.mipSemantic = TextureMipSemantic::PerceptualRoughness;
            return overridePath.empty() ? ResolveTexture(path, filtering, TextureColorSpace::Linear,
                                                         0, cached.model, index, channel)
                                        : nullptr;
        };
        const auto metallic =
            map(imported->metallicTexture, drawable.metallicTexture, TextureChannel::Blue);
        const auto roughness =
            map(imported->roughnessTexture, drawable.roughnessTexture, TextureChannel::Green);
        const auto occlusion =
            map(imported->occlusionTexture, drawable.occlusionTexture, TextureChannel::Red);
        DrawMeshWithTextures(*cached.mesh, transform, drawable,
                             {.baseColor = base.get(),
                              .normal = normal.get(),
                              .roughness = roughness.get(),
                              .metallic = metallic.get(),
                              .occlusion = occlusion.get(),
                              .emissive = emissive.get()});
    } else {
        DrawMesh(*cached.mesh, transform, drawable);
    }
    return impl_->stats.meshCount > previous;
}

const std::string& Renderer3D::Context::GetLastAssetError() const {
    static const std::string empty;
    return impl_ ? impl_->lastError : empty;
}

bool Renderer3D::Context::GetMeshBounds(const std::string& path, Vec3& minimum,
                                        Vec3& maximum) const {
    if (!impl_)
        return false;
    const auto found = impl_->meshes.find(path);
    if (found == impl_->meshes.end())
        return false;
    minimum = found->second.minimum;
    maximum = found->second.maximum;
    return true;
}

void Renderer3D::Context::DrawCube(const Vec3& p, const Vec3& scale, const Material3D& material) {
    DrawMesh(Mat4::Translate(p) * Mat4::Scale(scale), material);
}

void Renderer3D::Context::ResetStats() {
    if (impl_)
        impl_->stats = {};
}

Renderer3D::Statistics Renderer3D::Context::GetStats() const {
    return impl_ ? impl_->stats : Statistics{};
}

bool Renderer3D::Context::HasPendingMaterialTextures() const {
    return impl_ && impl_->materialTexturesPending;
}

Renderer3D::ScopedContext::ScopedContext(Context& context)
    : previous_(t_ActiveContext3D), current_(&context) {
    t_ActiveContext3D = current_;
}

Renderer3D::ScopedContext::~ScopedContext() {
    if (current_)
        current_->AbortScene();
    t_ActiveContext3D = previous_;
}

void Renderer3D::Init(GpuDevice* gpu) {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->Init(gpu);
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().Init(gpu);
}

void Renderer3D::Shutdown() {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->Shutdown();
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().Shutdown();
}

void Renderer3D::DetachDevice(const GpuDevice* gpu) {
    if (t_ActiveContext3D)
        t_ActiveContext3D->DetachDevice(gpu);
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().DetachDevice(gpu);
}

void Renderer3D::BeginScene(const PerspectiveCamera& camera, const SceneRenderView& view) {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->BeginScene(camera, view);
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().BeginScene(camera, view);
}

void Renderer3D::BeginScene(const PerspectiveCamera& camera, const DirectionalLight& sun) {
    BeginScene(camera, SceneRenderView::Unlit(sun));
}

void Renderer3D::BeginScene(const PerspectiveCamera& camera, const DirectionalLight& sun,
                            std::span<const PointLight> points) {
    BeginScene(camera, SceneRenderView::Unlit(sun, points));
}

void Renderer3D::BeginScene(const PerspectiveCamera& camera, const Render3DSettings& settings,
                            float exposure, std::span<const PointLight> points) {
    BeginScene(camera, SceneRenderView(settings, exposure, points));
}

void Renderer3D::BeginScene(const PerspectiveCamera& camera, const Render3DSettings& settings,
                            float exposure, std::span<const PointLight> points,
                            std::optional<CoastalWaterFrame> coastalWater) {
    BeginScene(camera, SceneRenderView(settings, exposure, points, std::move(coastalWater)));
}

void Renderer3D::EndScene() {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->EndScene();
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().EndScene();
}

void Renderer3D::DrawMesh(std::span<const Vec3> positions, std::span<const uint32> indices,
                          const Mat4& transform, const Material3D& material) {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->DrawMesh(positions, indices, transform, material);
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().DrawMesh(positions, indices, transform, material);
}

void Renderer3D::DrawMesh(const Mat4& transform, const Material3D& material) {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->DrawMesh(transform, material);
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().DrawMesh(transform, material);
}

void Renderer3D::DrawMesh(const Mesh3D& mesh, const Mat4& transform, const Material3D& material) {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->DrawMesh(mesh, transform, material);
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().DrawMesh(mesh, transform, material);
}

void Renderer3D::DrawMesh(const Mesh3D& mesh, const Mat4& transform, const Material3D& material,
                          GpuTexture* texture) {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->DrawMesh(mesh, transform, material, texture);
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().DrawMesh(mesh, transform, material, texture);
}

bool Renderer3D::DrawMeshAsset(const std::string& path, const Mat4& transform,
                               const Material3D& material, int32 modelSubmesh, int32 clip,
                               double time, uint64 instance, const ModelPose* overridePose,
                               uint64 poseRevision, const Ref<const ModelPose>& poseOwner) {
    if (t_ActiveContext3D)
        return t_ActiveContext3D->DrawMeshAsset(path, transform, material, modelSubmesh, clip, time,
                                                instance, overridePose, poseRevision, poseOwner);
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    return DefaultContext3D().DrawMeshAsset(path, transform, material, modelSubmesh, clip, time,
                                            instance, overridePose, poseRevision, poseOwner);
}

bool Renderer3D::DrawGltfSubmesh(const std::string& path, const Mat4& transform,
                                 const Material3D& material, int32 modelSubmesh,
                                 const Ref<ModelAsset>& model, const std::string& loadError) {
    const auto draw = [&](Context& context) {
        return context.DrawMeshAssetImpl(path, transform, material, modelSubmesh, -1, 0.0, 0,
                                         nullptr, 0, {}, &model, loadError);
    };
    if (t_ActiveContext3D)
        return draw(*t_ActiveContext3D);
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    return draw(DefaultContext3D());
}

void Renderer3D::DrawGltfAsset(const std::string& path, const Mat4& transform,
                               const Material3D& material, int32 modelSubmesh,
                               const Ref<ModelAsset>& model, const std::string& loadError) {
    DrawGltfParts(model, transform, modelSubmesh, [&](const Mat4& world, int32 part) {
        return DrawGltfSubmesh(path, world, material, part, model, loadError);
    });
}

void Renderer3D::DrawCube(const Vec3& p, const Vec3& scale, const Material3D& material) {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->DrawCube(p, scale, material);
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().DrawCube(p, scale, material);
}

void Renderer3D::ResetStats() {
    if (t_ActiveContext3D) {
        t_ActiveContext3D->ResetStats();
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    DefaultContext3D().ResetStats();
}

Renderer3D::Statistics Renderer3D::GetStats() {
    if (t_ActiveContext3D)
        return t_ActiveContext3D->GetStats();
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    return DefaultContext3D().GetStats();
}

const std::string& Renderer3D::GetLastAssetError() {
    if (t_ActiveContext3D)
        return t_ActiveContext3D->GetLastAssetError();
    std::lock_guard<std::recursive_mutex> lock(s_DefaultContext3DMutex);
    return DefaultContext3D().GetLastAssetError();
}

void PerspectiveCamera::SetPosition(const Vec3& position) {
    SetView(position, target_, up_);
}

void PerspectiveCamera::SetTarget(const Vec3& target) {
    SetView(position_, target, up_);
}

void PerspectiveCamera::SetUp(const Vec3& up) {
    SetView(position_, target_, up);
}

void PerspectiveCamera::SetHistoryId(uint64 id) {
    historyId_ = id;
}

uint64 PerspectiveCamera::GetHistoryId() const {
    return historyId_;
}

const Vec3& PerspectiveCamera::GetPosition() const {
    return position_;
}

const Vec3& PerspectiveCamera::GetTarget() const {
    return target_;
}

const Mat4& PerspectiveCamera::GetProjectionMatrix() const {
    return projectionMatrix_;
}

const Mat4& PerspectiveCamera::GetViewMatrix() const {
    return viewMatrix_;
}

const Mat4& PerspectiveCamera::GetViewProjectionMatrix() const {
    return viewProjectionMatrix_;
}

uint32 Mesh3D::GetIndexCount() const {
    return IsValid() ? indexCount_ : 0;
}

PerspectiveCamera::PerspectiveCamera() {
    SetView(position_, target_, up_);
}
} // namespace LuxEngine
