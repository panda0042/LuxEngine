#include "LuxRayTracing.hpp"

#if defined(__linux__) || defined(_WIN32)
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "LuxForgeApi.h"
#include "Shaders/LuxRayMaterialTypes.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <vector>

// clang-format off
#include "Graphics/GraphicsConfig.h"
#include "Graphics/Interfaces/IGraphics.h"
#include "Graphics/Interfaces/IRay.h"
#include "Resources/ResourceLoader/Interfaces/IResourceLoader.h"
#include "Resources/ResourceLoader/ThirdParty/OpenSource/tinyimageformat/tinyimageformat_base.h"
// clang-format on

#if defined(DIRECT3D12)
extern "C" bool luxForgeRefreshDxrInstances(AccelerationStructure* scene,
                                            const AccelerationStructureDesc* desc);
#endif

namespace {
using Float3 = std::array<float, 3>;
using Float4 = std::array<float, 4>;
constexpr uint32_t InstanceStride = LUX_RAY_INSTANCE_STRIDE;
using InstanceData = std::array<Float4, InstanceStride>;
using TriangleData = std::array<Float4, LUX_RAY_TRIANGLE_STRIDE>;
constexpr uint32_t MaxTriangles = 2'000'000;
constexpr uint32_t MaxInstances = 16'384;
constexpr uint64_t InstanceBufferIdleFrames = 60;
constexpr uint32_t VertexStride = sizeof(LuxForgeVertex);
constexpr uint32_t PositionBytes = sizeof(Float3);
constexpr uint32_t ColorOffset = offsetof(LuxForgeVertex, color);
constexpr uint32_t NormalOffset = offsetof(LuxForgeVertex, normal);
constexpr uint32_t TexcoordOffset = offsetof(LuxForgeVertex, uv);
static_assert(offsetof(LuxForgeVertex, position) == 0 && PositionBytes == 12);

struct MeshKey {
    Buffer* vertices;
    Buffer* indices;
    uint32_t indexCount;

    bool operator==(const MeshKey& other) const {
        return vertices == other.vertices && indices == other.indices &&
               indexCount == other.indexCount;
    }
};

struct MeshKeyHash {
    size_t operator()(const MeshKey& key) const {
        const auto vertices = std::hash<Buffer*>{}(key.vertices);
        const auto indices = std::hash<Buffer*>{}(key.indices);
        return vertices ^ (indices >> 4) ^ key.indexCount;
    }
};

struct SourceVertex {
    Float3 position;
    Float4 color{1, 1, 1, 0};
    std::array<float, 2> uv{};
    Float3 normal{};
};

struct SourceBuffer {
    std::vector<SourceVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<MeshKey> meshes;
};

struct RayMesh {
    AccelerationStructure* acceleration = nullptr;
    uint32_t firstTriangle = 0;
    uint32_t count = 0;
    uint64_t buildFrame = 0;
    float minimumAlpha = 0;
    uint64_t lastFrame = 0;
};

struct TriangleRange {
    uint32_t first;
    uint32_t count;
    uint64_t lastFrame;
};

struct FrameScene {
    AccelerationStructure* acceleration;
    Buffer* transientInstances;
    uint64_t frame;
};

struct InstanceSlot {
    Buffer* buffer = nullptr;
    AccelerationStructure* tlas = nullptr;
    uint32_t capacity = 0;
    uint64_t lastFrame = 0;
};

struct RetiredAcceleration {
    AccelerationStructure* acceleration;
    uint64_t frame;
};

struct RetiredBuffer {
    Buffer* buffer;
    uint64_t frame;
};

bool PassesMask(float alpha, const LuxForgeSceneDraw& draw) {
    // Texture coverage was checked at submission. Vertex and tint alpha can still cut the mesh.
    return draw.alphaMode != 1 || draw.water[3] > 1 ||
           (std::isfinite(alpha) && draw.albedo[3] >= 0 &&
            alpha * draw.albedo[3] >= draw.alphaCutoff);
}

Float3 Position(const LuxForgeSceneDraw& draw, int column) {
    return {draw.model[column * 4], draw.model[column * 4 + 1], draw.model[column * 4 + 2]};
}

Float3 Cross(const Float3& a, const Float3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Float3 Subtract(const Float3& a, const Float3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

float Dot(const Float3& a, const Float3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

bool NormalMatrix(const LuxForgeSceneDraw& draw, InstanceData& instance) {
    if (draw.model[3] != 0 || draw.model[7] != 0 || draw.model[11] != 0 || draw.model[15] != 1)
        return false;
    const Float3 x = Position(draw, 0), y = Position(draw, 1), z = Position(draw, 2);
    const Float3 row0 = Cross(y, z), row1 = Cross(z, x), row2 = Cross(x, y);
    const float determinant = Dot(x, row0);
    if (determinant == 0 || !std::isfinite(determinant))
        return false;
    const float inverse = 1.f / determinant;
    for (int row = 0; row < 3; ++row) {
        instance[2 + row] = {row0[row] * inverse, row1[row] * inverse, row2[row] * inverse, 0};
        if (!std::isfinite(instance[2 + row][0]) || !std::isfinite(instance[2 + row][1]) ||
            !std::isfinite(instance[2 + row][2]))
            return false;
    }
    return true;
}

Float4 FaceNormal(const Float3& a, const Float3& b, const Float3& c) {
    const Float3 n = Cross(Subtract(b, a), Subtract(c, a));
    const float length = std::hypot(n[0], n[1], n[2]);
    if (!std::isfinite(length) || length <= 1e-20f)
        return {0, 1, 0, 0};
    return {n[0] / length, n[1] / length, n[2] / length, 0};
}

float PackChannels(const Float3& channels, uint32_t flags = 0) {
    uint32_t packed = flags;
    for (unsigned i = 0; i < channels.size(); ++i) {
        const float value = std::isfinite(channels[i]) ? std::clamp(channels[i], 0.f, 1.f) : 1.f;
        packed |= static_cast<uint32_t>(std::lround(value * 1023)) << (10 * i);
    }
    float result;
    std::memcpy(&result, &packed, sizeof(result));
    return result;
}

float PackedNormal(const Float3& normal) {
    const float length = std::hypot(normal[0], normal[1], normal[2]);
    if (!std::isfinite(length) || length <= 1e-12f)
        return 0;
    return PackChannels({.5f + .5f * normal[0] / length, .5f + .5f * normal[1] / length,
                         .5f + .5f * normal[2] / length},
                        1u << 31);
}

float PackedColor(const Float4& color) {
    return PackChannels({color[0], color[1], color[2]});
}

float Texcoord(float value) {
    return std::isfinite(value) ? std::clamp(value, -1e6f, 1e6f) : 0.f;
}

float TexcoordDensity(const SourceVertex& a, const SourceVertex& b, const SourceVertex& c) {
    const auto ab = Subtract(b.position, a.position), ac = Subtract(c.position, a.position);
    const auto face = Cross(ab, ac);
    const float areaSquared = Dot(face, face);
    if (!(areaSquared > 1e-18f) || !std::isfinite(areaSquared))
        return 0;
    const auto first = Cross(ac, face), second = Cross(face, ab);
    float densitySquared = 0;
    for (unsigned axis = 0; axis < 2; ++axis) {
        const float du = Texcoord(b.uv[axis]) - Texcoord(a.uv[axis]);
        const float dv = Texcoord(c.uv[axis]) - Texcoord(a.uv[axis]);
        for (unsigned j = 0; j < 3; ++j) {
            const float gradient = (du * first[j] + dv * second[j]) / areaSquared;
            densitySquared += gradient * gradient;
        }
    }
    return std::min(std::sqrt(densitySquared), 1e5f);
}

struct PackedRayVertex {
    float normal, color;
};

PackedRayVertex PackRayVertex(const SourceVertex& v) {
    return {PackedNormal(v.normal), PackedColor(v.color)};
}

uint32_t WriteTriangles(TriangleData* attributes, const std::vector<SourceVertex>& vertices,
                        const std::vector<uint32_t>& indices, uint32_t count) {
    std::vector<PackedRayVertex> packed;
    if (vertices.size() <= count * 3 / 2) {
        packed.reserve(vertices.size());
        for (const auto& vertex : vertices)
            packed.push_back(PackRayVertex(vertex));
    }
    const auto get = [&](uint32_t index) {
        return packed.empty() ? PackRayVertex(vertices[index]) : packed[index];
    };
    for (uint32_t face = 0; face < count; ++face) {
        const auto ia = indices[3 * face], ib = indices[3 * face + 1], ic = indices[3 * face + 2];
        const auto& a = vertices[ia];
        const auto& b = vertices[ib];
        const auto& c = vertices[ic];
        const auto pa = get(ia), pb = get(ib), pc = get(ic);
        auto normal = FaceNormal(a.position, b.position, c.position);
        normal[3] = pa.normal;
        auto& triangle = attributes[face];
        triangle[0] = normal;
        triangle[1] = {Texcoord(a.uv[0]), Texcoord(a.uv[1]), Texcoord(b.uv[0]), Texcoord(b.uv[1])};
        triangle[2] = {Texcoord(c.uv[0]), Texcoord(c.uv[1]), TexcoordDensity(a, b, c), pb.normal};
        triangle[3] = {pa.color, pb.color, pc.color, pc.normal};
    }
    return packed.empty() ? count * 3 : static_cast<uint32_t>(packed.size());
}

Buffer* CreateMetadata(uint32_t count, const char* name) {
    BufferLoadDesc load = {};
    auto& desc = load.mDesc;
    desc.mSize = static_cast<uint64_t>(count) * sizeof(Float4);
    desc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    desc.mDescriptors = DESCRIPTOR_TYPE_BUFFER;
    desc.mElementCount = count;
    desc.mStructStride = sizeof(Float4);
    desc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
#if defined(VULKAN)
    desc.mFlags |= BUFFER_CREATION_FLAG_HOST_COHERENT;
#endif
    desc.mStartState = RESOURCE_STATE_SHADER_RESOURCE;
    desc.pName = name;
    Buffer* buffer = nullptr;
    load.ppBuffer = &buffer;
    addResource(&load, nullptr);
    if (buffer && !buffer->pCpuMappedAddress) {
        removeResource(buffer);
        return nullptr;
    }
    return buffer;
}

#if defined(VULKAN)
void SynchronizeBuild(Cmd* cmd, VkPipelineStageFlags source, VkAccessFlags writes,
                      VkPipelineStageFlags destination, VkAccessFlags reads) {
    VkMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = writes;
    barrier.dstAccessMask = reads;
    vkCmdPipelineBarrier(cmd->mVk.pCmdBuf, source, destination, 0, 1, &barrier, 0, nullptr, 0,
                         nullptr);
}
#endif
} // namespace

#if defined(LUX_FORGE_TESTING) && defined(DIRECT3D12)
static std::atomic<uint32_t> g_TlasAllocations = 0;
static std::atomic<bool> g_FailNextTlasRefresh = false;

extern "C" LUX_FORGE_EXPORT uint32_t LuxForgeTestTlasAllocations() {
    return g_TlasAllocations.load();
}

extern "C" LUX_FORGE_EXPORT void LuxForgeTestFailNextTlasRefresh() {
    g_FailNextTlasRefresh.store(true);
}
#endif

#if defined(LUX_FORGE_TESTING)
extern "C" LUX_FORGE_EXPORT uint32_t LuxForgeTestRayTrianglePacking() {
    std::vector<SourceVertex> shared(4);
    for (unsigned n = 0; n < shared.size(); ++n) {
        shared[n].position = {float(n % 2), float(n / 2), .1f * n};
        shared[n].normal = {float(n), .5f, 1.f};
        shared[n].color = {.1f * n, .4f, .7f, 1};
        shared[n].uv = {float(n % 2), float(n / 2)};
    }
    std::vector<uint32_t> indices{0, 1, 2, 2, 1, 3, 0, 2, 1, 3, 1, 2};
    const std::vector<uint32_t> linear{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    uint32_t packed = 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        std::vector<SourceVertex> expanded;
        for (auto index : indices)
            expanded.push_back(shared[index]);
        std::array<TriangleData, 4> actual{}, expected{};
        packed += WriteTriangles(actual.data(), shared, indices, 4);
        WriteTriangles(expected.data(), expanded, linear, 4);
        if (std::memcmp(actual.data(), expected.data(), sizeof(actual)))
            return 0;
        shared[1].normal = {};
        shared[2].color[1] = .1f;
        shared[3].position[2] += 1;
        std::swap(indices[0], indices[2]);
    }
    return packed;
}
#endif

struct ForgeRayTracing {
    Renderer* renderer = nullptr;
    Raytracing* backend = nullptr;
    std::unordered_map<Buffer*, SourceBuffer> sources;
    std::unordered_map<MeshKey, RayMesh, MeshKeyHash> meshes;
    std::vector<RayMesh*> scratch;
    std::vector<FrameScene> scenes;
    std::vector<InstanceSlot> instanceSlots;
    std::vector<RetiredAcceleration> retiredAcceleration;
    std::vector<RetiredBuffer> retiredBuffers;
    Buffer* triangles = nullptr;
    std::vector<TriangleRange> retiredRanges;
    uint32_t liveTriangles = 0;
    uint32_t triangleCount = 0;
    uint32_t triangleCapacity = 0;

    bool ReserveTriangles(uint32_t count, uint64_t frame, LuxForgeStats& stats) {
        if (triangleCount + count <= triangleCapacity)
            return true;

        // Snapshots let already recorded and submitted passes retain their normal offsets.
        uint32_t capacity = std::max(triangleCapacity, 256u);
        while (capacity < liveTriangles + count)
            capacity = std::min(capacity * 2, MaxTriangles);
        auto* replacement =
            CreateMetadata(capacity * LUX_RAY_TRIANGLE_STRIDE, "LuxForge ray triangle attributes");
        if (!replacement)
            return false;
        ++stats.rayTriangleBufferAllocations;
        auto* destination = static_cast<TriangleData*>(replacement->pCpuMappedAddress);
        uint32_t next = 0;
        if (triangles) {
            // Repack from cached CPU geometry. Reading back an upload heap can stall the CPU.
            for (auto& item : meshes) {
                auto& mesh = item.second;
                WriteTriangles(destination + next, sources.at(item.first.vertices).vertices,
                               sources.at(item.first.indices).indices, mesh.count);
                mesh.firstTriangle = next;
                next += mesh.count;
            }
            retiredBuffers.push_back({triangles, frame});
        }
        retiredRanges.clear();
        triangles = replacement;
        triangleCapacity = capacity;
        triangleCount = next;
        return true;
    }

    RayMesh* FindOrCreate(const MeshKey& key, const LuxForgeSceneDraw& draw, uint64_t frame,
                          uint64_t completedFrame, LuxForgeStats& stats) {
        const auto cached = meshes.find(key);
        if (cached != meshes.end())
            return PassesMask(cached->second.minimumAlpha, draw) ? &cached->second : nullptr;
        const auto positions = sources.find(key.vertices), indices = sources.find(key.indices);
        if (key.vertices == key.indices || positions == sources.end() || indices == sources.end() ||
            key.indexCount > indices->second.indices.size() || key.indexCount < 3 ||
            key.indexCount % 3)
            return nullptr;
        const auto& vertices = positions->second.vertices;
        const auto& i = indices->second.indices;
        const uint32_t count = key.indexCount / 3;
        if (vertices.empty())
            return nullptr;
        if (count > MaxTriangles - liveTriangles) {
            ++stats.rayTriangleBudgetMisses;
            return nullptr;
        }
        float minimumAlpha = std::numeric_limits<float>::infinity();
        for (uint32_t n = 0; n < key.indexCount; ++n) {
            if (i[n] >= vertices.size())
                return nullptr;
            const auto& vertex = vertices[i[n]];
            const auto& p = vertex.position;
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
                return nullptr;
            const float alpha = vertex.color[3];
            minimumAlpha = std::isfinite(alpha) ? std::min(minimumAlpha, alpha)
                                                : -std::numeric_limits<float>::infinity();
        }
        if (!PassesMask(minimumAlpha, draw))
            return nullptr;
        const auto available = std::find_if(
            retiredRanges.begin(), retiredRanges.end(), [&](const TriangleRange& range) {
                return range.lastFrame <= completedFrame && range.count >= count;
            });
        const bool reuse = available != retiredRanges.end();
        if (!reuse && !ReserveTriangles(count, frame, stats))
            return nullptr;

        AccelerationStructureGeometryDesc geometry = {};
        geometry.pVertexBuffer = key.vertices;
        geometry.pIndexBuffer = key.indices;
        geometry.mVertexCount = static_cast<uint32_t>(vertices.size());
        geometry.mVertexStride = VertexStride;
        geometry.mVertexFormat = TinyImageFormat_R32G32B32_SFLOAT;
        geometry.mIndexCount = key.indexCount;
        geometry.mIndexType = INDEX_TYPE_UINT32;
        geometry.mFlags = ACCELERATION_STRUCTURE_GEOMETRY_FLAG_OPAQUE;
        AccelerationStructureDesc desc = {};
        desc.mType = ACCELERATION_STRUCTURE_TYPE_BOTTOM;
        desc.mFlags = ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        desc.mBottom = {1, &geometry};
        AccelerationStructure* blas = nullptr;
        addAccelerationStructure(backend, &desc, &blas);
        if (!blas)
            return nullptr;

        const uint32_t first = reuse ? available->first : triangleCount;
        auto* attributes = static_cast<TriangleData*>(triangles->pCpuMappedAddress) + first;
        WriteTriangles(attributes, vertices, i, count);
        RayMesh& mesh =
            meshes.emplace(key, RayMesh{blas, first, count, 0, minimumAlpha}).first->second;
        positions->second.meshes.push_back(key);
        indices->second.meshes.push_back(key);
        liveTriangles += count;
        if (reuse) {
            ++stats.rayTriangleRangeReuses;
            available->first += count;
            available->count -= count;
            if (!available->count) {
                *available = retiredRanges.back();
                retiredRanges.pop_back();
            }
        } else {
            triangleCount += count;
        }
        return &mesh;
    }

    void Invalidate(SourceBuffer& source, Buffer* buffer, uint64_t frame) {
        for (const auto& key : source.meshes) {
            const auto mesh = meshes.find(key);
            if (mesh == meshes.end())
                continue;
            auto* other = key.vertices == buffer ? key.indices : key.vertices;
            auto& references = sources.at(other).meshes;
            references.erase(std::remove(references.begin(), references.end(), key),
                             references.end());
            scratch.erase(std::remove(scratch.begin(), scratch.end(), &mesh->second),
                          scratch.end());
            if (mesh->second.buildFrame)
                retiredAcceleration.push_back({mesh->second.acceleration, frame});
            else
                removeAccelerationStructure(backend, mesh->second.acceleration);
            const auto& removed = mesh->second;
            retiredRanges.push_back({removed.firstTriangle, removed.count, removed.lastFrame});
            liveTriangles -= removed.count;
            meshes.erase(mesh);
        }
        source.meshes.clear();
    }
};

ForgeRayTracing* CreateForgeRayTracing(Renderer* renderer, uint32_t instancePoolSlots) {
    if (!renderer || !renderer->pGpu->mRayQuerySupported)
        return nullptr;
#if defined(VULKAN)
    if (!renderer->pGpu->mBufferDeviceAddressSupported || !renderer->pGpu->mSpirv14Extension)
        return nullptr;
    VkFormatProperties format = {};
    vkGetPhysicalDeviceFormatProperties(renderer->pGpu->mVk.pGpu, VK_FORMAT_R32G32B32_SFLOAT,
                                        &format);
    if (!(format.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR))
        return nullptr;
#elif defined(DIRECT3D12)
    D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{D3D_SHADER_MODEL_6_5};
    if (FAILED(renderer->mDx.pDevice->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel,
                                                          sizeof(shaderModel))) ||
        shaderModel.HighestShaderModel < D3D_SHADER_MODEL_6_5)
        return nullptr;
#endif
    Raytracing* backend = nullptr;
    if (!initRaytracing(renderer, &backend))
        return nullptr;
    auto* ray = new ForgeRayTracing;
    ray->renderer = renderer;
    ray->backend = backend;
    ray->instanceSlots.resize(instancePoolSlots);
    return ray;
}

void CollectForgeRayTracing(ForgeRayTracing* ray, uint64_t completedFrame) {
    if (!ray)
        return;
    const auto collect = [completedFrame](auto& list, const auto& release) {
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const auto& item) { return release(item, completedFrame); }),
                   list.end());
    };
    // Referenced BLAS buffers must outlive every in-flight TLAS build and query.
    collect(ray->scenes, [ray](const FrameScene& scene, uint64_t complete) {
        if (scene.frame > complete)
            return false;
        removeAccelerationStructure(ray->backend, scene.acceleration);
        if (scene.transientInstances)
            removeResource(scene.transientInstances);
        return true;
    });
    for (auto& slot : ray->instanceSlots) {
        if (slot.buffer && slot.lastFrame <= completedFrame &&
            (completedFrame == UINT64_MAX ||
             completedFrame - slot.lastFrame >= InstanceBufferIdleFrames)) {
            if (slot.tlas)
                removeAccelerationStructure(ray->backend, slot.tlas);
            removeResource(slot.buffer);
            slot = {};
        }
    }
    collect(ray->retiredAcceleration,
            [ray](const RetiredAcceleration& acceleration, uint64_t complete) {
                if (acceleration.frame > complete)
                    return false;
                removeAccelerationStructure(ray->backend, acceleration.acceleration);
                return true;
            });
    collect(ray->retiredBuffers, [](const RetiredBuffer& entry, uint64_t complete) {
        if (entry.frame > complete)
            return false;
        removeResource(entry.buffer);
        return true;
    });
    collect(ray->scratch, [ray](RayMesh* mesh, uint64_t complete) {
        if (mesh->buildFrame > complete)
            return false;
        removeAccelerationStructureScratch(ray->backend, mesh->acceleration);
        return true;
    });
}

void DestroyForgeRayTracing(ForgeRayTracing* ray) {
    if (!ray)
        return;
    CollectForgeRayTracing(ray, UINT64_MAX);
    for (const auto& item : ray->meshes)
        removeAccelerationStructure(ray->backend, item.second.acceleration);
    if (ray->triangles)
        removeResource(ray->triangles);
    exitRaytracing(ray->renderer, ray->backend);
    delete ray;
}

void MarkForgeRayGeometry(const ForgeRayTracing* ray, BufferDesc& desc) {
#if defined(VULKAN)
    if (ray && (desc.mDescriptors & (DESCRIPTOR_TYPE_VERTEX_BUFFER | DESCRIPTOR_TYPE_INDEX_BUFFER)))
        desc.mFlags |= BUFFER_CREATION_FLAG_ACCELERATION_STRUCTURE_BUILD_INPUT |
                       BUFFER_CREATION_FLAG_SHADER_DEVICE_ADDRESS;
#elif defined(DIRECT3D12)
    if (ray)
        desc.mStartState |= RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
#endif
}

void UpdateForgeRayBuffer(ForgeRayTracing* ray, Buffer* buffer, int type, uint32_t totalSize,
                          const void* data, uint32_t size, uint32_t offset, uint64_t frame) {
    if (!ray || !buffer || (type != LUX_FORGE_BUFFER_VERTEX && type != LUX_FORGE_BUFFER_INDEX))
        return;
    auto& source = ray->sources[buffer];
    ray->Invalidate(source, buffer, frame);
    const auto* bytes = static_cast<const unsigned char*>(data);
    if (type == LUX_FORGE_BUFFER_INDEX) {
        source.indices.resize(totalSize / sizeof(uint32_t));
        const uint32_t limit = static_cast<uint32_t>(source.indices.size() * sizeof(uint32_t));
        if (offset < limit)
            std::memcpy(reinterpret_cast<unsigned char*>(source.indices.data()) + offset, bytes,
                        std::min(size, limit - offset));
        return;
    }

    source.vertices.resize(totalSize / VertexStride);
    // Retain positions and colors for acceleration structures and ray-hit shading.
    const uint32_t end = offset + size;
    const auto copy = [&](void* destination, uint32_t position, uint32_t length) {
        const uint32_t start = std::max(offset, position);
        const uint32_t finish = std::min(end, position + length);
        if (start < finish)
            std::memcpy(static_cast<unsigned char*>(destination) + start - position,
                        bytes + start - offset, finish - start);
    };
    for (uint32_t index = offset / VertexStride;
         index < source.vertices.size() && index * VertexStride < end; ++index) {
        const uint32_t position = index * VertexStride;
        auto& vertex = source.vertices[index];
        copy(vertex.position.data(), position, PositionBytes);
        copy(vertex.color.data(), position + ColorOffset, sizeof(vertex.color));
        copy(vertex.uv.data(), position + TexcoordOffset, sizeof(vertex.uv));
        copy(vertex.normal.data(), position + NormalOffset, sizeof(vertex.normal));
    }
}

void ForgetForgeRayBuffer(ForgeRayTracing* ray, Buffer* buffer, uint64_t frame) {
    if (!ray || !buffer)
        return;
    const auto source = ray->sources.find(buffer);
    if (source == ray->sources.end())
        return;
    ray->Invalidate(source->second, buffer, frame);
    ray->sources.erase(source);
}

static AccelerationStructure* AcquireTlas(ForgeRayTracing* ray, InstanceSlot* slot,
                                          const AccelerationStructureDesc& desc) {
#if defined(DIRECT3D12)
    if (slot && slot->tlas) {
#if defined(LUX_FORGE_TESTING)
        const bool refresh = !g_FailNextTlasRefresh.exchange(false);
#else
        constexpr bool refresh = true;
#endif
        if (refresh && luxForgeRefreshDxrInstances(slot->tlas, &desc))
            return slot->tlas;
    }
#if defined(LUX_FORGE_TESTING)
    ++g_TlasAllocations;
#endif
#else
    (void)slot;
#endif
    AccelerationStructure* tlas = nullptr;
    addAccelerationStructure(ray->backend, &desc, &tlas);
#if defined(DIRECT3D12)
    if (slot && tlas) {
        if (slot->tlas)
            removeAccelerationStructure(ray->backend, slot->tlas);
        slot->tlas = tlas;
    }
#endif
    return tlas;
}

ForgeRayScene BuildForgeRayScene(ForgeRayTracing* ray, Cmd* cmd, uint64_t frame,
                                 uint64_t completedFrame, uint32_t instanceSlot,
                                 const ForgeRayDraw* draws, size_t count, LuxForgeStats& stats) {
    if (!ray || !count)
        return {};
    // Resolve every mesh first. Growing/compacting the atlas can relocate an earlier mesh.
    std::vector<RayMesh*> meshes;
    std::vector<AccelerationStructureInstanceDesc> instances;
    std::vector<InstanceData> materials;
    const auto capacity = std::min<size_t>(count, MaxInstances);
    meshes.reserve(capacity);
    instances.reserve(capacity);
    materials.reserve(capacity);
    for (size_t i = 0; i < count && instances.size() < capacity; ++i) {
        const auto& input = draws[i];
        const auto& draw = *input.draw;
        const bool water = draw.water[3] > 1;
        if (!water && draw.alphaMode > 1)
            continue;
        InstanceData material{};
        if (!NormalMatrix(draw, material))
            continue;
        RayMesh* mesh = ray->FindOrCreate({input.vertices, input.indices, draw.indexCount}, draw,
                                          frame, completedFrame, stats);
        if (!mesh)
            continue;

        AccelerationStructureInstanceDesc instance = {};
        instance.pBottomAS = mesh->acceleration;
        instance.mInstanceID = static_cast<uint32_t>(instances.size());
        instance.mInstanceMask = water ? 2 : 1;
        instance.mFlags = ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 4; ++column)
                instance.mTransform[row * 4 + column] = draw.model[column * 4 + row];
        instances.push_back(instance);
        const auto* tint = input.textureColor;
        material[0] = {draw.albedo[0] * (tint ? tint[0] : 1.f),
                       draw.albedo[1] * (tint ? tint[1] : 1.f),
                       draw.albedo[2] * (tint ? tint[2] : 1.f),
                       std::isfinite(draw.metallic) ? std::clamp(draw.metallic, 0.f, 1.f) : 0};
        material[1] = {std::isfinite(draw.roughness) ? std::clamp(draw.roughness, .045f, 1.f) : .5f,
                       water ? draw.water[3] : 1.f, 0, water ? 1.f : 0.f};
        const auto* emissiveTint = input.emissiveTextureColor;
        for (size_t channel = 0; channel < 3; ++channel)
            material[2 + channel][3] =
                draw.emissive[channel] * (emissiveTint ? emissiveTint[channel] : 1.f);
        material[5] = {draw.albedo[0], draw.albedo[1], draw.albedo[2], 0};
        std::memcpy(&material[5][3], &input.materialTextures, sizeof(input.materialTextures));
        material[6] = {draw.emissive[0], draw.emissive[1], draw.emissive[2], 0};
        for (unsigned row = 2; row < 5; ++row)
            material[6][3] = std::max(
                material[6][3], std::hypot(material[row][0], material[row][1], material[row][2]));
        material[6][3] = std::min(material[6][3], 1e5f);
        material[7] = {draw.model[12], draw.model[13], draw.model[14], draw.triplanarScale};
        materials.push_back(material);
        meshes.push_back(mesh);
    }
    if (instances.empty())
        return {};

    const auto used = static_cast<uint32_t>(instances.size());
    auto* slot = instanceSlot < ray->instanceSlots.size() &&
                         ray->instanceSlots[instanceSlot].lastFrame <= completedFrame
                     ? &ray->instanceSlots[instanceSlot]
                     : nullptr;
    const bool reuse = slot && slot->capacity >= used;
    uint32_t instanceCapacity = used;
    if (slot && !reuse) {
        instanceCapacity = 1;
        while (instanceCapacity < used)
            instanceCapacity *= 2;
    }
    auto* instanceBuffer =
        reuse ? slot->buffer
              : CreateMetadata(instanceCapacity * InstanceStride, "LuxForge ray instances");
    if (!instanceBuffer && instanceCapacity != used) {
        instanceCapacity = used;
        instanceBuffer = CreateMetadata(used * InstanceStride, "LuxForge ray instances");
    }
    if (!instanceBuffer)
        return {};
    for (size_t i = 0; i < meshes.size(); ++i) {
        const uint32_t offset = meshes[i]->firstTriangle;
        std::memcpy(&materials[i][1][2], &offset, sizeof(offset));
    }
    std::memcpy(instanceBuffer->pCpuMappedAddress, materials.data(),
                materials.size() * sizeof(InstanceData));

    AccelerationStructureDesc desc = {};
    desc.mType = ACCELERATION_STRUCTURE_TYPE_TOP;
#if defined(DIRECT3D12)
    desc.mFlags = ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
#else
    desc.mFlags = ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
#endif
    desc.mTop = {static_cast<uint32_t>(instances.size()), instances.data()};
    auto* tlas = AcquireTlas(ray, slot, desc);
    if (!tlas) {
        if (!reuse)
            removeResource(instanceBuffer);
        ForgeRayScene failed;
        failed.instanceBufferAllocations = reuse ? 0u : 1u;
        return failed;
    }
    if (slot) {
        if (!reuse) {
            if (slot->buffer)
                removeResource(slot->buffer);
            slot->buffer = instanceBuffer;
            slot->capacity = instanceCapacity;
        }
        slot->lastFrame = frame;
    }

    uint32_t builds = 0;
#if defined(VULKAN)
    constexpr auto buildStage = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    constexpr bool issueBarrier = false;
#else
    constexpr bool issueBarrier = true;
#endif
    for (RayMesh* mesh : meshes) {
        mesh->lastFrame = frame;
        if (mesh->buildFrame)
            continue;
#if defined(VULKAN)
        if (!builds)
            SynchronizeBuild(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                             buildStage, VK_ACCESS_SHADER_READ_BIT);
#endif
        RaytracingBuildASDesc build = {mesh->acceleration, issueBarrier};
        cmdBuildAccelerationStructure(cmd, ray->backend, &build);
        mesh->buildFrame = frame;
        ray->scratch.push_back(mesh);
        ++builds;
    }
#if defined(VULKAN)
    if (builds)
        SynchronizeBuild(cmd, buildStage, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                         buildStage, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
#endif

    RaytracingBuildASDesc build = {tlas, issueBarrier};
    cmdBuildAccelerationStructure(cmd, ray->backend, &build);
#if defined(VULKAN)
    SynchronizeBuild(cmd, buildStage, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                     VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
#endif
    if (!slot || !slot->tlas)
        ray->scenes.push_back({tlas, slot ? nullptr : instanceBuffer, frame});
    return {tlas, instanceBuffer, ray->triangles, builds + 1, reuse ? 0u : 1u, reuse ? 1u : 0u};
}

#else
ForgeRayTracing* CreateForgeRayTracing(Renderer*, uint32_t) {
    return nullptr;
}

void DestroyForgeRayTracing(ForgeRayTracing*) {}

void CollectForgeRayTracing(ForgeRayTracing*, uint64_t) {}

void MarkForgeRayGeometry(const ForgeRayTracing*, BufferDesc&) {}

void UpdateForgeRayBuffer(ForgeRayTracing*, Buffer*, int, uint32_t, const void*, uint32_t, uint32_t,
                          uint64_t) {}

void ForgetForgeRayBuffer(ForgeRayTracing*, Buffer*, uint64_t) {}

ForgeRayScene BuildForgeRayScene(ForgeRayTracing*, Cmd*, uint64_t, uint64_t, uint32_t,
                                 const ForgeRayDraw*, size_t, LuxForgeStats&) {
    return {};
}
#endif
