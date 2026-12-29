// The Forge render bridge: D3D12 on Windows, Vulkan on Linux, Metal on macOS.
#include "LuxForgeApi.h"
#include "LuxRayTracing.hpp"
#include "LuxTemporalBasis.hpp"
#include "Shaders/LuxVirtualShadowLayout.h"

// Standard headers first: The Forge's IMemory.h turns malloc/free into compile errors.
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <future>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

// clang-format off
#include "Graphics/GraphicsConfig.h"
#include "Graphics/Interfaces/IGraphics.h"
#ifdef LUX_FORGE_NVIDIA_DLSS
#include <nvsdk_ngx_helpers.h>
extern "C" void luxForgeRestoreD3D12Bindings(Cmd*);
#endif
#include "LuxFog.h"
#include "LuxRadianceCascades.h"
#include "LuxRestir.hpp"
#include "Resources/ResourceLoader/Interfaces/IResourceLoader.h"
#include "Resources/ResourceLoader/ThirdParty/OpenSource/tinyimageformat/tinyimageformat_query.h"
#include "OS/Interfaces/IOperatingSystem.h"
#include "Utilities/Interfaces/IFileSystem.h"
#include "Utilities/Interfaces/ILog.h"
#include "Utilities/RingBuffer.h"
#include "Graphics/FSL/fsl_srt.h"
#include "Graphics/FSL/defaults.h"

namespace ShaderUniforms {
using float4 = float[4];
using float4x4 = float[16];
using uint4 = uint32_t[4];

#include "Shaders/LuxStructs.h"
}

#include "Shaders/Lux2D.srt.h"
#include "Shaders/LuxFogCompute.srt.h"
#include "Shaders/LuxFogComposite.srt.h"
#if defined(VULKAN) && defined(ENABLE_RAYTRACING)
#include "Shaders/LuxFogRayCompute.srt.h"
#include "Shaders/LuxRadianceCascades.srt.h"
#include "Shaders/LuxRestirInit.srt.h"
#include "Shaders/LuxRestirResolve.srt.h"
#include "Shaders/LuxRayWavelet.srt.h"
#endif
#include "Shaders/LuxPost.srt.h"
#include "Shaders/LuxMeter.srt.h"
#include "Shaders/LuxOcean.srt.h"
#include "Shaders/LuxOceanAssemble.srt.h"
#include "Shaders/LuxScene.srt.h"
#include "Shaders/LuxTemporal.srt.h"
#include "Shaders/LuxSkin.srt.h"
#if defined(DIRECT3D12)
#include "Shaders/LuxVisibility.srt.h"
#endif
#include "Shaders/LuxDepthReduce.srt.h"
#include "Shaders/LuxSkyCache.srt.h"
#if defined(VULKAN) || defined(DIRECT3D12)
#include "Shaders/LuxRayScene.srt.h"
#endif
#include "Utilities/Interfaces/IMemory.h"
// clang-format on

// IMemory.h turns new/delete into compile errors. LuxForgeDevice is our own plain object
// (never handed to The Forge), so the normal operators are correct here.
#undef new
#undef delete

// The Forge asks the app framework to rebuild the swap chain / renderer on device-loss style
// events (normally WindowsBase.cpp). LuxEngine owns the window, so it just records the request.
static std::atomic<bool> g_ResetRequested = false;

#if defined(_WIN32)
void requestReset(const ResetDesc* desc) {
    g_ResetRequested.store(desc && desc->mType != RESET_TYPE_NONE);
}
#endif

static bool ResetRequested() {
    return g_ResetRequested.load();
}

// Direct3D12.c keeps these internal; the declarations match its definitions.
typedef struct SubresourceDataDesc {
    uint64_t mSrcOffset;
    uint32_t mMipLevel;
    uint32_t mArrayLayer;
#if defined(VULKAN) || defined(METAL)
    uint32_t mRowPitch;
    uint32_t mSlicePitch;
#endif
} SubresourceDataDesc;

extern "C" void cmdCopySubresource(Cmd* pCmd, Buffer* pDstBuffer, Texture* pTexture,
                                   const SubresourceDataDesc* pSubresourceDesc);

enum class GpuTimingStage : uint8_t { Shadow, SceneColor, Composite, Temporal, Post, Count };

struct LuxForgeDevice {
    Renderer* renderer = nullptr;
    Queue* graphicsQueue = nullptr;
    uint32_t framesInFlight = 2;
    bool validation = false;
    uint64_t validationErrorBase = 0;
    uint64_t validationWarningBase = 0;
    std::string lastError;
    ForgeRayTracing* rayTracing = nullptr;
    LuxForgeFog* fog = nullptr;
    LuxForgeRadianceCascades* radianceCascades = nullptr;
#if defined(VULKAN) && defined(ENABLE_RAYTRACING)
    LuxForgeRestir* restir = nullptr;
#endif

    WindowHandle window = {};
    SwapChain* swapChain = nullptr;
    uint64_t swapchainCreations = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    int vsyncInterval = 1;
    GpuCmdRing cmdRing = {};
#if defined(DIRECT3D12)
    uint64_t gpuTimeoutNs = 0;
    HANDLE frameReady = nullptr;
    Fence* armedFence = nullptr;
    uint64_t armedValue = 0;
#endif
    // Acquisition waits belong to command-ring slots; presentation waits belong to images.
    std::vector<Semaphore*> imageAcquired;
    std::vector<Semaphore*> renderFinished;

    // Current frame
    bool frameOpen = false;
    uint32_t imageIndex = 0;
    GpuCmdRingElement element = {};
    uint64_t framesPresented = 0;

    // Frame capture
    bool captureRequested = false;
    bool captureRecorded = false;
    Buffer* captureBuffer = nullptr;
    Fence* captureFence = nullptr; // owned by cmdRing
    uint32_t captureSlot = 0;
    uint64_t captureFrame = 0;
    uint32_t captureWidth = 0;
    uint32_t captureHeight = 0;
    uint32_t captureRowPitch = 0;

    // Drawing
    static constexpr uint32_t kMaxTextures = 4096;
    static constexpr uint32_t kMaxDraws = 16384; // per frame
    static constexpr uint32_t kDrawStride = 768; // constant-buffer alignment
    static constexpr uint32_t kVertexStride = sizeof(LuxForgeVertex);

    struct Visibility {
        Buffer* input = nullptr;
        Buffer* indices = nullptr;
        Buffer* arguments = nullptr;
        Buffer* readback = nullptr;
        DescriptorSet* set = nullptr;
        uint32_t groups = 0, candidates = 0;
    };

    Shader* visibilityShader = nullptr;
    Pipeline* visibilityPipeline = nullptr;

    struct FrameResources {
        Visibility visibility;
#if defined(DIRECT3D12)
        DescriptorSet* skinBatches = nullptr;
        uint32_t skinBatchesUsed = 0;
#endif
        DescriptorSet* drawSet = nullptr;
        Buffer* uniforms = nullptr;
        Buffer* vertices = nullptr;
        uint64_t vertexCapacity = 0;
        uint64_t vertexUsed = 0;
        uint32_t draws = 0;
        std::vector<Buffer*>
            retired; // replaced vertex buffers still used by this slot's last frame
    };

    struct TextureSlot {
        Texture* texture = nullptr;
        uint64_t revision = 0;
        bool nearest = false;
        bool srgb = false;
        uint64_t bytes = 0;
        std::array<float, 3> rayTint{1, 1, 1};
        bool fullyOpaque = false;
    };

    struct OceanBuffers {
        Buffer* seed = nullptr;
        Buffer* rows = nullptr;
        Buffer* columns = nullptr;
        Buffer* constants = nullptr;
        DescriptorSet* fft = nullptr;
        DescriptorSet* assemble = nullptr;
        uint32_t resolution = 0;
        float patchLength = 0;
        float foamThreshold = 0;
        float foamSoftness = 0;
        float foamHalfLifeSeconds = 0;
        uint64_t lastDispatchFrame = 0;
        float lastTime = 0;
    };

    struct SkinBind {
        Buffer* buffer = nullptr;
        uint32_t live = 0;

        ~SkinBind() {
            if (buffer)
                removeResource(buffer);
        }
    };

    struct SkinBuffers {
        uint32_t verts = 0, bones = 0;
        std::shared_ptr<SkinBind> bind;
        uint64_t allocation = 0;
        Buffer* palettes[8]{};
        DescriptorSet* set = nullptr;
        uint64_t frame = 0;
    };

    Shader* skinShader = nullptr;
    Pipeline* skinPipeline = nullptr;
    uint64_t skinBindBytes = 0;
    uint32_t liveSkinBinds = 0;
#if defined(DIRECT3D12)
    Shader* skinBatchShader = nullptr;
    Pipeline* skinBatchPipeline = nullptr;
    static constexpr uint32_t kMaxSkinBatches = 32;
    std::array<uint32_t, LUX_SKIN_BATCH_SIZE> skinJobs{};
    uint32_t skinCount = 0, minSkinGroups = 0, maxSkinGroups = 0;
#endif

    struct BufferSlot {
        Buffer* buffer = nullptr;
        uint32_t size = 0;
        int type = 0;
        uint64_t lastUsedFrame = 0; // frame number (1-based) of the last frame drawing with it
        bool pendingDelete = false;
        uint64_t revision = 0;
        OceanBuffers* ocean = nullptr;
        SkinBuffers* skin = nullptr;
        bool streamed = false;
    };

    struct PendingBuffer {
        uint64_t frame;
        uint32_t id;
    };

    static constexpr uint32_t kMaxLightBlocks = 256; // SetLighting calls per frame
    static constexpr uint32_t kLightStride = 1280;

    struct PendingTexture {
        uint64_t frame;
        uint32_t id;
    };

    Shader* shaderMesh = nullptr;
    Pipeline* pipelineMesh = nullptr;
    DescriptorSet* lightSet = nullptr;
    Buffer* lightBuffers[8] = {};
    uint32_t lightBlocksUsed = 0; // in the current frame
    uint32_t currentLight = 0;
    uint32_t pointShadowMask = 0;
    std::array<float, 7> sun{};

    struct PointLighting {
        std::array<LuxForgePointLight, 16> lights{};
        uint32_t count = 0;
    } pointLighting;

    Shader* oceanFftShader = nullptr;
    Shader* oceanAssembleShader = nullptr;
    Pipeline* oceanFftPipeline = nullptr;
    Pipeline* oceanAssemblePipeline = nullptr;
    std::vector<BufferSlot> buffers = std::vector<BufferSlot>(1); // id 0 unused
    std::vector<uint32_t> freeBufferIds;
    std::vector<PendingBuffer> pendingBuffers;
    Shader* shader2D = nullptr;
    Pipeline* pipeline2D = nullptr;
    Pipeline* pipelineDepth = nullptr;
    DescriptorSet* textureSet = nullptr;
    RenderTarget* depth = nullptr;
    FrameResources frames[8];
    uint32_t frameSlot = 0;
    uint64_t frameNumber = 0;     // frames submitted
    uint64_t completedFrames = 0; // frames known to be finished on the GPU
    uint64_t slotSubmitted[8] = {};
    uint64_t pendingUploadBytes = 0;
    uint64_t maxFrameVertexBytes = 256ull << 20;
    std::vector<TextureSlot> textures = std::vector<TextureSlot>(kMaxTextures + 1);
    std::vector<uint32_t> freeTextureIds;
    std::vector<PendingTexture> pendingTextures;
    uint32_t whiteTexture = 0;
    uint32_t liveTextures = 0;
    bool passOpen = false;
    Pipeline* boundPipeline = nullptr;
    uint32_t boundTexture = 0;
    LuxForgeStats frameStats = {};

    // HDR scene (renderScene). The targets are shared by every pass and frame: one queue runs
    // the passes in order and barriers separate each write from the reads before it.
    static constexpr uint32_t kMaxScenePasses = 16; // per frame, like the Vulkan backend
    static constexpr uint32_t kTimingStageCount = static_cast<uint32_t>(GpuTimingStage::Count);
    static constexpr uint32_t kTimingQueriesPerSlot = 1 + kMaxScenePasses * kTimingStageCount;

    struct TimingSlot {
        std::array<GpuTimingStage, kTimingQueriesPerSlot - 1> stages{};
        uint32_t count = 0;
    };

    QueryPool* timingQueries = nullptr;
    double timestampFrequency = 0;
    TimingSlot timingSlots[8];
    static constexpr uint32_t kSceneDescriptors = 7; // opaque, tone, water, screen capture
    static constexpr uint32_t kSceneStride = 768;    // LuxSceneData block, CBV aligned
    static constexpr uint32_t kSceneIdleFrames = 60; // unused targets are released after this

    struct SceneTarget {
        RenderTarget* target = nullptr;
        ResourceState state = RESOURCE_STATE_UNDEFINED;
        uint64_t lastUsedFrame = 0;
        uint64_t bytes = 0;
    };

    struct PendingTarget {
        uint64_t frame;
        RenderTarget* target;
        uint64_t bytes;
    };

    struct EnvironmentSlot {
        Texture* maps[4] = {}; // sky, diffuse, specular, BRDF
        uint64_t bytes = 0;
        bool pendingDelete = false;
    };

    struct PendingEnvironment {
        uint64_t frame;
        uint32_t id;
    };

    bool sceneInitAttempted = false;
    std::string sceneInitError;
    Shader* shaderScene = nullptr;
    Shader* shaderScreenDepth = nullptr;
    Shader* shaderRayScene = nullptr;
    Shader* shaderShadow = nullptr;
    Shader* shaderOpaqueShadow = nullptr;
    Shader* shaderSky = nullptr;
    Shader* shaderTone = nullptr;
    Shader* shaderOpaqueCopy = nullptr;
#if defined(DIRECT3D12)
    static constexpr uint32_t kMaterialBankSize = 256;

    struct ScenePage {
        DescriptorSet* set = nullptr;
        uint32_t entries = 0;
        uint64_t lastUse = 0;
        std::array<uint64_t, LUX_SKIN_STREAMS> skinAllocations{};
    };

    ScenePage scenePages[8][kMaxScenePasses]{};
    uint64_t materialLastUse[8][kMaxDraws / kMaterialBankSize]{};
#else
    static constexpr uint32_t kMaterialBankSize = 4096;
#endif
    static constexpr uint32_t kMaterialBanks = kMaxDraws / kMaterialBankSize;
    DescriptorSet* materialSets[8][kMaterialBanks] = {};
    Sampler* materialSamplers[4] = {};
    float materialAnisotropy = 1;
    Pipeline* materialPipelines[8] = {};
    Pipeline* screenDepthPipelines[8] = {};
    Pipeline* rayMaterialPipelines[8] = {};
#if defined(DIRECT3D12)
    Shader* shaderRayMatteBlend = nullptr;
    Pipeline* rayMatteBlendPipelines[8] = {};
    uint64_t matteBlendRetryFrame = 0;
#endif
    Pipeline* pipelineShadow = nullptr;
    Pipeline* pipelineOpaqueShadow = nullptr;
    Pipeline* pipelineSky = nullptr;
    Pipeline* pipelineTone = nullptr;
    Pipeline* pipelineOpaqueCopy = nullptr;
    DescriptorSet* sceneSet = nullptr;
    DescriptorSet* raySceneSet = nullptr;
    bool raySceneInitAttempted = false;
    Buffer* sceneUniforms[8] = {};
    uint32_t scenePasses = 0;         // in the current frame
    uint64_t lastShadowlessFrame = 0; // last frame with a scene pass that had shadows off
    SceneTarget hdr, sceneDepth, shadow, waterHdr, waterDepth;
    uint64_t resourceRevision = 0;
    std::array<uint64_t, 16> shadowPageKeys{};
    std::array<uint32_t, 4> lastShadowTable{};
    bool shadowPageCacheValid = false;
    Shader* shadowClearShader = nullptr;
    Pipeline* shadowClearPipeline = nullptr;

    // One shared HDR reduction pyramid. Exposure uses independent history per scene pass/view.
    struct PostState {
        static constexpr uint32_t kLevels = 6;
        static constexpr uint32_t kStages = 2 * kLevels + 2;
        Shader* shaders[4]{};
        Pipeline* pipelines[4]{};
        Shader* meterShader = nullptr;
        Pipeline* meterPipeline = nullptr;
        DescriptorSet* meterSet = nullptr;
        Buffer* histogram = nullptr;
        DescriptorSet* set = nullptr;
        Buffer* constants = nullptr;
        SceneTarget pyramid[kLevels]{}, upsample[kLevels - 1]{}, fogColor;

        struct Exposure {
            SceneTarget values[2]{};
            uint32_t index = 0;
            uint64_t frame = 0, view = 0;
            std::chrono::steady_clock::time_point time{};
        } exposure[kMaxScenePasses];

        bool attempted = false, ready = false;
        uint64_t frame = 0;
    } post;

    struct SkyCache {
        struct Stage {
            SceneTarget output{};
            Shader* shader = nullptr;
            Pipeline* pipeline = nullptr;
        } stages[8];

        DescriptorSet* set = nullptr;
        std::array<float, 17> key{};
        float opticalAerosol = -1.f;
        unsigned nextFace = 6;
        uint32_t lastPass = 0;
        bool valid = false;
    } skyCache;

    struct ScreenState {
        SceneTarget color, depth, levels[2];
        Shader* shader = nullptr;
        Pipeline* pipeline = nullptr;
        DescriptorSet* set = nullptr;
        bool attempted = false;
    } screen;

    struct TemporalState {
        Shader* shader = nullptr;
        Shader* compositeShader = nullptr;
        DescriptorSet* set = nullptr;
        Buffer* constants = nullptr;
        Pipeline* pipeline = nullptr;
        Pipeline* compositePipeline = nullptr;
        Shader* motionShader = nullptr;
        Pipeline* motionPipeline = nullptr;
        Shader* blurShader = nullptr;
        Pipeline* blurPipeline = nullptr;
        Shader* tileShader = nullptr;
        Shader* neighborShader = nullptr;
        Pipeline* tilePipeline = nullptr;
        Pipeline* neighborPipeline = nullptr;
        SceneTarget motion, blurred, tiles, neighbors, overlay;
        std::chrono::steady_clock::time_point shutterTime{};
        std::array<float, 2> jitter{};
        uint64_t taaFrame = 0;
        bool blurAttempted = false;

        struct Object {
            std::array<float, 16> mvp{};
            std::array<float, 4> phaseX{}, phaseZ{};
            float amplitude = 0, breakerHeight = 0;
            uint32_t tag = 0, vertices = 0;
            uint64_t revision = 0;
        };

        using MotionKey = std::pair<uint64_t, uint32_t>;

        struct MotionHash {
            size_t operator()(const MotionKey& key) const noexcept {
                return std::hash<uint64_t>{}(key.first ^ (uint64_t(key.second) << 32));
            }
        };

        struct History {
            Object states[2];
            uint64_t firstFrame = 0, lastFrame = 0;
        };

        std::unordered_map<MotionKey, History, MotionHash> previousObjects;
        std::array<float, 3> wind{};
        std::array<float, 2> weatherOrigin{};
        float breakerTime = 0;
        float shoreRunup = 0;
        float coastalArc[4]{};
        float foliageContacts[2][4]{};
        SceneTarget color[2], depth[2];
        std::array<float, 16> matrix{};
        std::array<double, 3> origin{};
        LuxTemporalBasis basis;
        uint64_t frame = 0, view = 0;
        uint32_t environment = 0, index = 0;
        float rayEffects = 0, indirectStrength = 0;
        bool rayDenoiser = false;
        bool attempted = false, ready = false;
        bool compositeAttempted = false;
    } temporal;

    struct RayTemporalState {
        Shader* shader = nullptr;
        Pipeline* pipelines[4] = {};
        SceneTarget lighting[2], guide[2];
        uint64_t frame = 0;
        uint32_t index = 0;
        bool attempted = false, pipelineFailed = false;
    };

    struct DiffuseTemporalState : RayTemporalState {
        std::array<float, 7> sun{};
        PointLighting pointLighting;
        std::array<float, 4> environment{};
        float rotation = 0, distance = 0;
        uint32_t mode = 0;
    } diffuseTemporal;

    struct WaterTemporalState : RayTemporalState {
        std::array<float, 16> matrix{};
        std::array<double, 3> origin{};
        LuxTemporalBasis basis;
        uint64_t view = 0;
        uint32_t environment = 0, waterEnvironment = 0, effects = 0;
    } waterTemporal;

#ifdef LUX_FORGE_NVIDIA_DLSS
    struct DlssState {
        NVSDK_NGX_Handle* handle = nullptr;
        NVSDK_NGX_Parameter* parameters = nullptr;
        Shader* motionShaders[2] = {};
        Pipeline* motionPipelines[2] = {};
        SceneTarget velocity, currentColorBias, output, fogColor;
        DescriptorSet* set = nullptr;
        Buffer* constants = nullptr;
        uint64_t historyFrame = 0;
        uint32_t width = 0, height = 0, renderWidth = 0, renderHeight = 0, mode = 0;
        uint64_t lastUsedFrame = 0;
        bool shaderAttempted[2] = {};
        bool failed = false;
    } dlss;
#endif

    std::vector<PendingTarget> pendingTargets;
    std::vector<EnvironmentSlot> environments = std::vector<EnvironmentSlot>(1); // id 0 unused
    std::vector<uint32_t> freeEnvironmentIds;
    std::vector<PendingEnvironment> pendingEnvironments;
    uint64_t sceneBytes = 0;
};

namespace {
using ShaderUniforms::LuxDraw;
using ShaderUniforms::LuxLights;
using ShaderUniforms::LuxSceneData;

static_assert(std::is_standard_layout_v<LuxLights> && std::is_trivially_copyable_v<LuxLights>);
static_assert(offsetof(LuxLights, pointPositionRadius) == 64);
static_assert(offsetof(LuxLights, pointDirectionOuter) == 576);
static_assert(sizeof(LuxLights) == 1088 && sizeof(LuxLights) <= LuxForgeDevice::kLightStride);
static_assert(LuxForgeDevice::kLightStride % 256 == 0);
static_assert(std::is_standard_layout_v<LuxDraw> && std::is_trivially_copyable_v<LuxDraw>);
static_assert(offsetof(LuxDraw, materialOptions) == 176);
static_assert(offsetof(LuxDraw, coastalBreaker) == 224);
static_assert(sizeof(LuxDraw) == LuxForgeDevice::kDrawStride);
static_assert(std::is_standard_layout_v<LuxSceneData> &&
              std::is_trivially_copyable_v<LuxSceneData>);
static_assert(offsetof(LuxSceneData, shadowMatrix) == 96);
static_assert(offsetof(LuxSceneData, rayOptions) == 192);
static_assert(offsetof(LuxSceneData, virtualShadowPages) == 224);
static_assert(sizeof(LuxSceneData) == 768 && sizeof(LuxSceneData) <= LuxForgeDevice::kSceneStride);

#if defined(DIRECT3D12)
constexpr DescriptorType UniformBufferDescriptor = DESCRIPTOR_TYPE_UNDEFINED;
#else
constexpr DescriptorType UniformBufferDescriptor = DESCRIPTOR_TYPE_UNIFORM_BUFFER;
#endif

using Clock = std::chrono::steady_clock;

double ElapsedMs(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

class ResourceUpload {
public:
    explicit ResourceUpload(LuxForgeDevice* device)
        : stats_(device->frameOpen ? &device->frameStats : nullptr),
          start_(stats_ ? Clock::now() : Clock::time_point{}) {}

    ~ResourceUpload() {
        if (stats_)
            stats_->uploadCpuMs += ElapsedMs(start_);
    }

    template <class Wait> void WaitFor(Wait wait) const {
        if (!stats_) {
            wait();
            return;
        }
        const auto start = Clock::now();
        wait();
        const double time = ElapsedMs(start);
        stats_->cpuWaitMs += time;
        stats_->uploadWaitMs += time;
    }

    void Flush(LuxForgeDevice* device) const {
        FlushResourceUpdateDesc flush = {};
        flushResourceUpdates(&flush);
        if (flush.pOutFence)
            WaitFor([&] { waitForFences(device->renderer, 1, &flush.pOutFence); });
    }

    void FinishUpdate(LuxForgeDevice* device, uint64_t bytes) const {
        constexpr uint64_t MaxPendingUploadBytes = 32 * 1024 * 1024;
        if (device->frameOpen) {
            device->pendingUploadBytes += bytes;
            if (device->pendingUploadBytes < MaxPendingUploadBytes)
                return;
        }
        Flush(device);
        device->pendingUploadBytes = 0;
    }

    void AddBytes(uint64_t bytes) const {
        if (stats_)
            stats_->uploadBytes += bytes;
    }

private:
    LuxForgeStats* stats_;
    Clock::time_point start_;
};

class GpuStageTiming {
public:
    GpuStageTiming(LuxForgeDevice* device, Cmd* command, GpuTimingStage stage) : command_(command) {
        auto& slot = device->timingSlots[device->frameSlot];
        if (!device->timingQueries || slot.count >= slot.stages.size())
            return;
        pool_ = device->timingQueries;
        slot.stages[slot.count++] = stage;
        query_.mIndex = device->frameSlot * LuxForgeDevice::kTimingQueriesPerSlot + slot.count;
        cmdBeginQuery(command_, pool_, &query_);
    }

    GpuStageTiming(const GpuStageTiming&) = delete;
    GpuStageTiming& operator=(const GpuStageTiming&) = delete;

    ~GpuStageTiming() {
        if (pool_)
            cmdEndQuery(command_, pool_, &query_);
    }

private:
    Cmd* command_;
    QueryPool* pool_ = nullptr;
    QueryDesc query_{};
};

void CollectSceneGarbage(LuxForgeDevice* device, bool everything);
void RetireScreen(LuxForgeDevice* device);
void BindPipeline(LuxForgeDevice* device, Cmd* cmd, Pipeline* pipeline);
void ShutdownScene(LuxForgeDevice* device);
void ShutdownFog(LuxForgeDevice* device);
void ShutdownRadianceCascades(LuxForgeDevice* device);
void ShutdownRestir(LuxForgeDevice* device);
void CollectRestir(LuxForgeDevice* device);
void BeginSceneFrame(LuxForgeDevice* device);
void FlushSkinJobs(LuxForgeDevice* device);
int EndFrame(LuxForgeDevice* device);
bool AddDepthTarget(LuxForgeDevice* device);
void RemoveDepthTarget(LuxForgeDevice* device);

// The Forge's memory, file and log systems, its GPU configuration and resource loader are
// process-wide. Viewports share that renderer and own independent queues and swap chains.
int g_PlatformUsers = 0;
std::mutex g_DeviceMutex;
#ifdef LUX_FORGE_NVIDIA_DLSS
std::mutex g_NgxMutex;
bool g_NgxInitialized = false;
std::atomic_bool g_NgxDlssAvailable = false;
bool ConfigureDlss(Renderer* renderer, bool initialize);
void StopDlss(Renderer* renderer);
void ShutdownDlss(LuxForgeDevice* device);
#endif
Renderer* g_SharedRenderer = nullptr;
uint32_t g_RendererUsers = 0;
bool g_SharedRootSignatures = false;
std::mutex g_InitializationLogMutex;
std::string g_InitializationError;
bool g_CaptureInitializationError = false;
std::atomic<uint64_t> g_ValidationErrors{0};
std::atomic<uint64_t> g_ValidationWarnings{0};

bool IsValidationMessage(const char* message) {
    return std::strstr(message, "[VUID-") || std::strstr(message, "[UNASSIGNED-") ||
           std::strstr(message, "[SYNC-") || std::strstr(message, "[WARNING-") ||
           std::strstr(message, "Validation Error:") || std::strstr(message, "Validation Warning:");
}

void CaptureValidationWarning(void*, const char* message) {
    if (IsValidationMessage(message))
        ++g_ValidationWarnings;
}

void CaptureInitializationError(void*, const char* message) {
    if (IsValidationMessage(message))
        ++g_ValidationErrors;
    std::lock_guard<std::mutex> lock(g_InitializationLogMutex);
    if (!g_CaptureInitializationError || !g_InitializationError.empty())
        return;
    const char* text = std::strstr(message, "ERR| ");
    g_InitializationError = text ? text + 5 : message;
    while (!g_InitializationError.empty() &&
           (g_InitializationError.back() == '\n' || g_InitializationError.back() == '\r'))
        g_InitializationError.pop_back();
}

#if defined(_WIN32) && defined(ENABLE_LOGGING)
void OpenRendererLog() {
    static FileStream stream{};
    for (unsigned slot = 0; slot < 16; ++slot) {
        char name[48] = "LuxForge.log";
        if (slot)
            std::snprintf(name, sizeof(name), "LuxForge.%u.log", slot);
        if (!fsOpenStreamFromPath(RD_LOG, name, FM_WRITE_ALLOW_READ, &stream))
            continue;
        const auto write = [](void* file, const char* message) {
            auto* output = static_cast<FileStream*>(file);
            fsWriteToStream(output, message, std::strlen(message));
            fsFlushStream(output);
        };
        addLogCallback(
            name, LogLevel::eALL, &stream, write,
            [](void* file) { fsCloseStream(static_cast<FileStream*>(file)); },
            [](void* file) { fsFlushStream(static_cast<FileStream*>(file)); });
        write(&stream,
              "date       time     [thread name/id ]                   file:line    v |\n");
        return;
    }
    LOGF(eWARNING, "LuxForge could not open a log file; using the console");
}
#endif

bool AcquirePlatform(std::string& error) {
    if (g_PlatformUsers++ > 0)
        return true;
    if (!initMemAlloc("LuxForge")) {
        error = "The Forge memory system failed to start";
        --g_PlatformUsers;
        return false;
    }
    FileSystemInitDesc fs = {};
    fs.pAppName = "LuxForge";
    fs.mIsTool = true; // no PathStatement file; resource folders are set explicitly
    if (!initFileSystem(&fs)) {
        exitMemAlloc();
        error = "The Forge file system failed to start";
        --g_PlatformUsers;
        return false;
    }
    // Without the app framework's PathStatement file no resource directory has a file system
    // attached; point every built-in directory at the folder holding LuxForge.dll (gpu.data lives
    // there) so The Forge never dereferences an unset file system.
    static std::string dllDir;
    if (dllDir.empty()) {
#if defined(_WIN32)
        HMODULE self = nullptr;
        wchar_t path[32768] = {};
        const bool foundModule =
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&AcquirePlatform), &self) != 0;
        const DWORD length = foundModule ? GetModuleFileNameW(self, path, 32768) : 0;
        const int bytes =
            length && length < 32768
                ? WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, static_cast<int>(length),
                                      nullptr, 0, nullptr, nullptr)
                : 0;
        std::string utf8Directory(static_cast<size_t>(bytes), '\0');
        if (!bytes ||
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, static_cast<int>(length),
                                utf8Directory.data(), bytes, nullptr, nullptr) != bytes) {
            error = "The Forge renderer directory could not be resolved as UTF-8";
            exitFileSystem();
            exitMemAlloc();
            --g_PlatformUsers;
            return false;
        }
        dllDir = std::move(utf8Directory);
#else
        Dl_info module = {};
        if (!dladdr(reinterpret_cast<void*>(&AcquirePlatform), &module) || !module.dli_fname) {
            error = "The Forge renderer directory could not be resolved";
            exitFileSystem();
            exitMemAlloc();
            --g_PlatformUsers;
            return false;
        }
        dllDir = module.dli_fname;
#endif
        dllDir.resize(dllDir.find_last_of("\\/") + 1);
    }
    // The directory table is a process-wide global that survives exitFileSystem(); setting it a
    // second time would log a warning before the log system exists again, so do it only once.
    static bool resourceDirsSet = false;
    if (!resourceDirsSet) {
        for (int rd = 0; rd <= RD_OTHER_FILES; ++rd)
            fsSetPathForResourceDir(pSystemFileIO, static_cast<ResourceDirectory>(rd),
                                    dllDir.c_str());
        resourceDirsSet = true;
    }
    const char* trace = (std::getenv)("LUX_FORGE_TRACE");
    const auto logLevel = LogLevel::eWARNING | LogLevel::eERROR |
                          (trace && std::strcmp(trace, "1") == 0 ? LogLevel::eINFO : 0);
#if defined(_WIN32) && defined(ENABLE_LOGGING)
    initLog(nullptr, static_cast<LogLevel>(logLevel));
    OpenRendererLog();
#else
    initLog("LuxForge", static_cast<LogLevel>(logLevel));
#endif
    addLogCallback("LuxForgeInitialization", LogLevel::eERROR, nullptr, CaptureInitializationError,
                   nullptr, nullptr);
    addLogCallback("LuxForgeValidationWarnings", LogLevel::eWARNING, nullptr,
                   CaptureValidationWarning, nullptr, nullptr);
    return true;
}

void ReleasePlatform() {
    if (g_PlatformUsers <= 0 || --g_PlatformUsers > 0)
        return;
    exitLog();
    exitFileSystem();
    exitMemAlloc();
}

void CopyText(char* out, size_t size, const std::string& text) {
    if (!out || size == 0)
        return;
    std::snprintf(out, size, "%s", text.c_str());
}

bool Fail(LuxForgeDevice* device, const char* message) {
    device->lastError = message;
    return false;
}

void RemoveSwapChain(LuxForgeDevice* device) {
    for (auto* semaphore : device->renderFinished)
        exitSemaphore(device->renderer, semaphore);
    device->renderFinished.clear();
    if (device->swapChain)
        removeSwapChain(device->renderer, device->swapChain);
    device->swapChain = nullptr;
}

#if defined(DIRECT3D12)
constexpr int kMaxVSyncInterval = 4;
#else
constexpr int kMaxVSyncInterval = 1;
#endif

#if defined(LUX_FORGE_TESTING)
std::atomic<bool> g_FailNextSwapChainCreation = false;
#endif

bool AddSwapChain(LuxForgeDevice* device) {
#if defined(LUX_FORGE_TESTING)
    if (g_FailNextSwapChainCreation.exchange(false))
        return false;
#endif
    SwapChainDesc desc = {};
    desc.mWindowHandle = device->window;
    desc.ppPresentQueues = &device->graphicsQueue;
    desc.mPresentQueueCount = 1;
    desc.mImageCount = getRecommendedSwapchainImageCount(device->renderer, &desc.mWindowHandle);
    if (desc.mImageCount < device->framesInFlight + 1)
        desc.mImageCount = device->framesInFlight + 1;
    desc.mWidth = device->width;
    desc.mHeight = device->height;
    // Same as the Vulkan backend: linear 8-bit BGRA, shaders write display-ready values.
    desc.mColorFormat = TinyImageFormat_B8G8R8A8_UNORM;
    desc.mColorSpace = COLOR_SPACE_SDR_SRGB;
    desc.mEnableVsync = device->vsyncInterval > 0;
    desc.mUseFlipSwapEffect = true;
    addSwapChain(device->renderer, &desc, &device->swapChain);
    if (!device->swapChain)
        return false;
#if defined(DIRECT3D12)
    device->swapChain->mDx.mSyncInterval = static_cast<uint32_t>(device->vsyncInterval);
#endif
    if (!device->swapChain->mImageCount || !device->swapChain->ppRenderTargets[0])
        return false;
    // WSI may clamp the requested size or finish a resize while recreating the swap chain.
    // Every attachment and render area must use the extent of the actual present images.
    const RenderTarget* target = device->swapChain->ppRenderTargets[0];
    device->width = target->mWidth;
    device->height = target->mHeight;
    if (device->depth &&
        (device->depth->mWidth != device->width || device->depth->mHeight != device->height)) {
        // All recreation paths wait for the graphics queue before reaching this function.
        RemoveDepthTarget(device);
        if (!AddDepthTarget(device))
            return false;
    }
    device->renderFinished.resize(device->swapChain->mImageCount);
    for (auto& semaphore : device->renderFinished)
        initSemaphore(device->renderer, &semaphore);
    return true;
}

void RemoveCaptureBuffer(LuxForgeDevice* device) {
    if (device->captureBuffer) {
        removeResource(device->captureBuffer);
        device->captureBuffer = nullptr;
    }
    device->captureRecorded = false;
}

constexpr char kAfterDepthTarget[] = "after depth target";
#if defined(LUX_FORGE_TESTING) && defined(DIRECT3D12)
std::atomic<bool> g_FailDeviceCheckAfterDepthTarget = false;
std::atomic<uint32_t> g_SingleTargetPipelines = 0;
std::atomic<uint32_t> g_RayPipelineJobs = 0;
std::atomic<uint32_t> g_MatteBlendDraws = 0;
std::atomic<bool> g_FailMatteBlend = false;
std::atomic<uint32_t> g_DlssMotionBindings = 0;
std::atomic<bool> g_ExhaustSceneSamplers = false;
std::atomic<bool> g_FailWaterHistory = false;
#endif

// Diagnostic: report the first step after which the D3D12 device is gone (LUX_FORGE_TRACE=1).
bool DeviceAlive(LuxForgeDevice* device, const char* step) {
#if defined(DIRECT3D12)
#if defined(LUX_FORGE_TESTING)
    if (step == kAfterDepthTarget && g_FailDeviceCheckAfterDepthTarget.exchange(false))
        return false;
#endif
    const char* trace = (std::getenv)("LUX_FORGE_TRACE");
    const HRESULT reason = device->renderer->mDx.pDevice->GetDeviceRemovedReason();
    if ((trace && trace[0] == '1') || FAILED(reason)) {
        std::fprintf(stderr, "[LuxForge] %s: device status 0x%08lX\n", step,
                     static_cast<unsigned long>(reason));
    }
    return SUCCEEDED(reason);
#else
    (void)device;
    (void)step;
    return !ResetRequested();
#endif
}

bool AddDepthTarget(LuxForgeDevice* device) {
    RenderTargetDesc desc = {};
    desc.mWidth = device->width;
    desc.mHeight = device->height;
    desc.mDepth = 1;
    desc.mFlags = TEXTURE_CREATION_FLAG_FORCE_2D;
    desc.mArraySize = 1;
    desc.mMipLevels = 1;
    desc.mSampleCount = SAMPLE_COUNT_1;
    desc.mFormat = TinyImageFormat_D32_SFLOAT;
    desc.mStartState = RESOURCE_STATE_DEPTH_WRITE;
    desc.mClearValue.depth = 1.0f;
    desc.mClearValue.stencil = 0;
    desc.pName = "LuxForge depth";
    addRenderTarget(device->renderer, &desc, &device->depth);
    return device->depth != nullptr;
}

void RemoveDepthTarget(LuxForgeDevice* device) {
    if (device->depth) {
        removeRenderTarget(device->renderer, device->depth);
        device->depth = nullptr;
    }
}

bool RecreateSwapChain(LuxForgeDevice* device) {
    waitQueueIdle(device->graphicsQueue);
    RemoveSwapChain(device);
    if (AddSwapChain(device) && (device->depth || AddDepthTarget(device))) {
        ++device->swapchainCreations;
        return true;
    }
    RemoveSwapChain(device);
    RemoveDepthTarget(device);
    return false;
}

void ReleaseTexture(LuxForgeDevice* device, uint32_t id) {
    auto& slot = device->textures[id];
    if (slot.texture)
        removeResource(slot.texture);
    slot = {};
    device->freeTextureIds.push_back(id);
}

void ReleaseBuffer(LuxForgeDevice* device, LuxForgeDevice::BufferSlot& slot) {
    if (auto* skin = slot.skin) {
        if (skin->set)
            removeDescriptorSet(device->renderer, skin->set);
        for (auto* buffer : skin->palettes)
            if (buffer)
                removeResource(buffer);
        if (skin->bind.use_count() == 1 && skin->bind->buffer)
            device->skinBindBytes -= skin->bind->buffer->mSize;
        delete skin;
    }
    if (auto* ocean = slot.ocean) {
        if (ocean->fft)
            removeDescriptorSet(device->renderer, ocean->fft);
        if (ocean->assemble)
            removeDescriptorSet(device->renderer, ocean->assemble);
        for (auto* buffer : {ocean->seed, ocean->rows, ocean->columns, ocean->constants})
            if (buffer)
                removeResource(buffer);
        delete ocean;
    }
    if (slot.buffer) {
        ForgetForgeRayBuffer(device->rayTracing, slot.buffer, device->completedFrames);
        removeResource(slot.buffer);
    }
    slot = {};
}

// Frees resources whose last possible use is a frame the GPU has finished.
void CollectGarbage(LuxForgeDevice* device, bool everything) {
    CollectForgeRayTracing(device->rayTracing, everything ? UINT64_MAX : device->completedFrames);
    CollectRestir(device);
    auto& pending = device->pendingTextures;
    size_t kept = 0;
    for (size_t i = 0; i < pending.size(); ++i) {
        if (everything || pending[i].frame <= device->completedFrames)
            ReleaseTexture(device, pending[i].id);
        else
            pending[kept++] = pending[i];
    }
    pending.resize(kept);
    auto& buffers = device->pendingBuffers;
    kept = 0;
    for (size_t i = 0; i < buffers.size(); ++i) {
        if (everything || buffers[i].frame <= device->completedFrames) {
            ReleaseBuffer(device, device->buffers[buffers[i].id]);
            device->freeBufferIds.push_back(buffers[i].id);
        } else {
            buffers[kept++] = buffers[i];
        }
    }
    buffers.resize(kept);
    CollectSceneGarbage(device, everything);
}

uint32_t CreateTextureImpl(LuxForgeDevice* device, uint32_t width, uint32_t height,
                           const void* const* mipPixels, bool nearest, bool srgb,
                           uint32_t mipLevels = 1) {
    if (width == 0 || height == 0 || width > 16384 || height > 16384) {
        device->lastError = "Texture size must be 1..16384";
        return 0;
    }
    if (device->freeTextureIds.empty()) {
        device->lastError = "Too many live textures for the Forge backend";
        return 0;
    }
    const ResourceUpload upload(device);
    // Textures with a dimension of 1 sample as zero after the resource loader upload (seen
    // on D3D12 / RTX 5070), so store them with that dimension doubled. Duplicated texels sample
    // exactly like the original with clamp-to-edge, for both nearest and linear filtering.
    std::vector<uint8_t> padded;
    if (mipLevels == 1 && (width == 1 || height == 1)) {
        const auto* rgba = static_cast<const uint8_t*>(mipPixels[0]);
        const uint32_t paddedWidth = width == 1 ? 2 : width;
        const uint32_t paddedHeight = height == 1 ? 2 : height;
        padded.assign(static_cast<size_t>(paddedWidth) * paddedHeight * 4, 0);
        if (rgba)
            for (uint32_t y = 0; y < paddedHeight; ++y)
                for (uint32_t x = 0; x < paddedWidth; ++x)
                    std::memcpy(&padded[(static_cast<size_t>(y) * paddedWidth + x) * 4],
                                rgba + (static_cast<size_t>(height == 1 ? 0 : y) * width +
                                        (width == 1 ? 0 : x)) *
                                           4,
                                4);
        width = paddedWidth;
        height = paddedHeight;
    }
    TextureDesc desc = {};
    desc.mWidth = width;
    desc.mHeight = height;
    desc.mDepth = 1;
    desc.mArraySize = 1;
    desc.mMipLevels = mipLevels;
    desc.mFlags = TEXTURE_CREATION_FLAG_FORCE_2D;
    desc.mSampleCount = SAMPLE_COUNT_1;
    desc.mFormat = srgb ? TinyImageFormat_R8G8B8A8_SRGB : TinyImageFormat_R8G8B8A8_UNORM;
    desc.mStartState = RESOURCE_STATE_SHADER_RESOURCE;
    desc.mDescriptors = DESCRIPTOR_TYPE_TEXTURE;
    desc.pName = "LuxForge texture";
    Texture* texture = nullptr;
    TextureLoadDesc load = {};
    load.pDesc = &desc;
    load.ppTexture = &texture;
    SyncToken token = 0;
    addResource(&load, &token);
    if (token)
        upload.WaitFor([&] { waitForToken(&token); });
    if (!texture) {
        device->lastError = "Texture creation failed";
        return 0;
    }
    TextureUpdateDesc update = {texture, 0, mipLevels, 0, 1, RESOURCE_STATE_SHADER_RESOURCE};
    beginUpdateResource(&update);
    size_t storageBytes = 0;
    bool fullyOpaque = device->rayTracing != nullptr;
    for (uint32_t level = 0; level < mipLevels; ++level) {
        const uint32_t mipWidth = std::max(1u, width >> level);
        const uint32_t mipHeight = std::max(1u, height >> level);
        TextureSubresourceUpdate sub = update.getSubresourceUpdateDesc(level, 0);
        const uint32_t rowBytes = mipWidth * 4;
        const auto* rgba =
            padded.empty() ? static_cast<const uint8_t*>(mipPixels[level]) : padded.data();
        if (!rgba)
            fullyOpaque = false;
        for (uint32_t row = 0; row < sub.mRowCount; ++row) {
            auto* dst = sub.pMappedData + static_cast<size_t>(row) * sub.mDstRowStride;
            if (rgba) {
                const auto* src = rgba + static_cast<size_t>(row) * rowBytes;
                std::memcpy(dst, src, rowBytes);
                if (fullyOpaque) {
                    uint8_t coverage = 255;
                    for (uint32_t x = 3; x < rowBytes; x += 4)
                        coverage &= src[x];
                    fullyOpaque = coverage == 255;
                }
            } else
                std::memset(dst, 0, rowBytes);
        }
        storageBytes += static_cast<size_t>(mipWidth) * mipHeight * 4;
    }
    endUpdateResource(&update);
    upload.FinishUpdate(device, storageBytes);
    upload.AddBytes(storageBytes);

    const uint32_t id = device->freeTextureIds.back();
    device->freeTextureIds.pop_back();
    device->textures[id].texture = texture;
    device->textures[id].revision = ++device->resourceRevision;
    device->textures[id].bytes = storageBytes;
    device->textures[id].fullyOpaque = fullyOpaque;
    device->textures[id].nearest = nearest;
    device->textures[id].srgb = srgb;
    if (device->rayTracing && mipPixels[0]) {
        auto& tint = device->textures[id].rayTint;
        tint = {};
        const auto* rgba =
            padded.empty() ? static_cast<const uint8_t*>(mipPixels[0]) : padded.data();
        constexpr uint32_t samples = 8;
        for (uint32_t y = 0; y < samples; ++y)
            for (uint32_t x = 0; x < samples; ++x) {
                const size_t pixel = ((size_t(2 * y + 1) * height / (2 * samples)) * width +
                                      (2 * x + 1) * width / (2 * samples)) *
                                     4;
                for (uint32_t channel = 0; channel < tint.size(); ++channel) {
                    float value = rgba[pixel + channel] / 255.f;
                    if (srgb)
                        value = value < .04045f ? value / 12.92f
                                                : std::pow((value + .055f) / 1.055f, 2.4f);
                    tint[channel] += value / (samples * samples);
                }
            }
    }
    DescriptorData param = {};
    param.mIndex = SRT_RES_IDX(Lux2DSrt, PerBatch, gTexture);
    param.ppTextures = &device->textures[id].texture;
    updateDescriptorSet(device->renderer, id, device->textureSet, 1, &param);
    return id;
}

bool Init2D(LuxForgeDevice* device, std::string& error) {
    ShaderLoadDesc shader = {};
    shader.mVert.pFileName = "lux2d.vert";
    shader.mFrag.pFileName = "lux2d.frag";
    if (const char* diagnostic = (std::getenv)("LUX_FORGE_DIAG")) {
        if (std::strcmp(diagnostic, "color") == 0)
            shader.mFrag.pFileName = "lux2d_diag_color.frag";
        else if (std::strcmp(diagnostic, "texture") == 0)
            shader.mFrag.pFileName = "lux2d_diag_texture.frag";
    }
    DeviceAlive(device, "before shaders");
    addShader(device->renderer, &shader, &device->shader2D);
    DeviceAlive(device, "after shaders");
#if defined(DIRECT3D12)
    if (!device->renderer->mDx.pGraphicsRootSignature) {
        error =
            "LuxForge root signature (DIRECT3D12/default.rootsig) is missing next to LuxForge.dll";
        return false;
    }
#endif
    if (!device->shader2D) {
        error =
            "LuxForge shaders (DIRECT3D12/lux2d.vert, lux2d.frag) are missing next to LuxForge.dll";
        return false;
    }
    DescriptorSetDesc textureSet =
        SRT_SET_DESC(Lux2DSrt, PerBatch, LuxForgeDevice::kMaxTextures + 1, 0);
    addDescriptorSet(device->renderer, &textureSet, &device->textureSet);
    DeviceAlive(device, "after descriptor sets");
    if (!device->textureSet) {
        error = "Texture descriptor set could not be created";
        return false;
    }
    static_assert(LuxForgeDevice::kMaxDraws <= UINT16_MAX);
    DescriptorSetDesc drawSet = SRT_SET_DESC(Lux2DSrt, PerDraw, LuxForgeDevice::kMaxDraws, 0);
    for (uint32_t frame = 0; frame < device->framesInFlight; ++frame) {
        addDescriptorSet(device->renderer, &drawSet, &device->frames[frame].drawSet);
        if (!device->frames[frame].drawSet) {
            error = "Draw descriptor set could not be created";
            return false;
        }
        BufferLoadDesc load = {};
        load.ppBuffer = &device->frames[frame].uniforms;
        load.mDesc.mSize =
            static_cast<uint64_t>(LuxForgeDevice::kMaxDraws) * LuxForgeDevice::kDrawStride;
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
        load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
        // The SRV spans the frame. Each CBV stays within one aligned draw record.
        load.mDesc.mDescriptors = UniformBufferDescriptor | DESCRIPTOR_TYPE_BUFFER;
        load.mDesc.mStructStride = LuxForgeDevice::kDrawStride;
        load.mDesc.mElementCount = LuxForgeDevice::kMaxDraws;
        load.mDesc.pName = "LuxForge draw constants";
        DeviceAlive(device, "before uniform buffer");
        addResource(&load, nullptr);
        waitForAllResourceLoads();
        DeviceAlive(device, "after uniform buffer");
        Buffer* uniforms = device->frames[frame].uniforms;
        if (!uniforms || !uniforms->pCpuMappedAddress) {
            error = "Draw constant buffer could not be created";
            return false;
        }
        for (uint32_t draw = 0; draw < LuxForgeDevice::kMaxDraws; ++draw) {
            DescriptorDataRange range = {draw * LuxForgeDevice::kDrawStride,
                                         LuxForgeDevice::kDrawStride, 0};
            DescriptorData param = {};
            param.mIndex = SRT_RES_IDX(Lux2DSrt, PerDraw, gDraw);
            param.ppBuffers = &uniforms;
            param.pRanges = &range;
            updateDescriptorSet(device->renderer, draw, device->frames[frame].drawSet, 1, &param);
        }
    }

    VertexLayout layout = {};
    layout.mBindingCount = 1;
    layout.mBindings[0].mStride = LuxForgeDevice::kVertexStride;
    layout.mAttribCount = 5;
    const ShaderSemantic semantics[5] = {SEMANTIC_POSITION, SEMANTIC_COLOR, SEMANTIC_TEXCOORD0,
                                         SEMANTIC_NORMAL, SEMANTIC_TEXCOORD1};
    const TinyImageFormat formats[5] = {
        TinyImageFormat_R32G32B32_SFLOAT, TinyImageFormat_R32G32B32A32_SFLOAT,
        TinyImageFormat_R32G32_SFLOAT, TinyImageFormat_R32G32B32_SFLOAT,
        TinyImageFormat_R32G32B32A32_SFLOAT};
    const uint32_t offsets[5] = {offsetof(LuxForgeVertex, position),
                                 offsetof(LuxForgeVertex, color), offsetof(LuxForgeVertex, uv),
                                 offsetof(LuxForgeVertex, normal),
                                 offsetof(LuxForgeVertex, uvBounds)};
    for (uint32_t i = 0; i < layout.mAttribCount; ++i) {
        layout.mAttribs[i].mSemantic = semantics[i];
        layout.mAttribs[i].mFormat = formats[i];
        layout.mAttribs[i].mBinding = 0;
        layout.mAttribs[i].mLocation = i;
        layout.mAttribs[i].mOffset = offsets[i];
    }

    // Same states as the Vulkan backend: 2D = straight-alpha blending, no depth;
    // depth = opaque with depth test/write (LEQUAL).
    BlendStateDesc blend = {};
    blend.mSrcFactors[0] = BC_SRC_ALPHA;
    blend.mDstFactors[0] = BC_ONE_MINUS_SRC_ALPHA;
    blend.mBlendModes[0] = BM_ADD;
    blend.mSrcAlphaFactors[0] = BC_ONE;
    blend.mDstAlphaFactors[0] = BC_ONE_MINUS_SRC_ALPHA;
    blend.mBlendAlphaModes[0] = BM_ADD;
    blend.mColorWriteMasks[0] = COLOR_MASK_ALL;
    blend.mRenderTargetMask = BLEND_STATE_TARGET_0;
    DepthStateDesc noDepth = {};
    DepthStateDesc depthTest = {};
    depthTest.mDepthTest = true;
    depthTest.mDepthWrite = true;
    depthTest.mDepthFunc = CMP_LEQUAL;
    RasterizerStateDesc raster = {};
    raster.mCullMode = CULL_MODE_NONE;

    TinyImageFormat colorFormat =
        static_cast<TinyImageFormat>(device->swapChain->ppRenderTargets[0]->mFormat);
    PipelineDesc desc = {};
    desc.mType = PIPELINE_TYPE_GRAPHICS;
    PIPELINE_LAYOUT_DESC(desc, NULL, SRT_LAYOUT_DESC(Lux2DSrt, PerFrame),
                         SRT_LAYOUT_DESC(Lux2DSrt, PerBatch), SRT_LAYOUT_DESC(Lux2DSrt, PerDraw));
    GraphicsPipelineDesc& graphics = desc.mGraphicsDesc;
    graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;
    graphics.mRenderTargetCount = 1;
    graphics.pColorFormats = &colorFormat;
    graphics.mSampleCount = SAMPLE_COUNT_1;
    graphics.mDepthStencilFormat = TinyImageFormat_D32_SFLOAT;
    graphics.pShaderProgram = device->shader2D;
    graphics.pVertexLayout = &layout;
    graphics.pRasterizerState = &raster;
    graphics.pBlendState = &blend;
    graphics.pDepthState = &noDepth;
    DeviceAlive(device, "before pipelines");
    addPipeline(device->renderer, &desc, &device->pipeline2D);
    graphics.pBlendState = nullptr;
    graphics.pDepthState = &depthTest;
    addPipeline(device->renderer, &desc, &device->pipelineDepth);

    // Lit meshes: same states as the depth pipeline (opaque, depth test/write), lit shader.
    ShaderLoadDesc meshShader = {};
    meshShader.mVert.pFileName = "luxmesh.vert";
    meshShader.mFrag.pFileName = "luxmesh.frag";
    addShader(device->renderer, &meshShader, &device->shaderMesh);
    if (!device->shaderMesh) {
        error = "LuxForge mesh shaders (DIRECT3D12/luxmesh.vert, luxmesh.frag) are missing";
        return false;
    }
    graphics.pShaderProgram = device->shaderMesh;
    addPipeline(device->renderer, &desc, &device->pipelineMesh);
    DeviceAlive(device, "after pipelines");
    if (!device->pipeline2D || !device->pipelineDepth || !device->pipelineMesh) {
        error = "Pipelines could not be created";
        return false;
    }

    DescriptorSetDesc lightSet = SRT_SET_DESC(
        Lux2DSrt, PerFrame, device->framesInFlight * LuxForgeDevice::kMaxLightBlocks, 0);
    addDescriptorSet(device->renderer, &lightSet, &device->lightSet);
    if (!device->lightSet) {
        error = "Light descriptor set could not be created";
        return false;
    }
    for (uint32_t frame = 0; frame < device->framesInFlight; ++frame) {
        BufferLoadDesc load = {};
        load.ppBuffer = &device->lightBuffers[frame];
        load.mDesc.mSize =
            static_cast<uint64_t>(LuxForgeDevice::kMaxLightBlocks) * LuxForgeDevice::kLightStride;
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
        load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
        load.mDesc.mDescriptors =
            UniformBufferDescriptor; // per-block CBVs below (see draw constants)
        load.mDesc.pName = "LuxForge lights";
        addResource(&load, nullptr);
        waitForAllResourceLoads();
        Buffer* lights = device->lightBuffers[frame];
        if (!lights || !lights->pCpuMappedAddress) {
            error = "Light buffer could not be created";
            return false;
        }
        std::memset(lights->pCpuMappedAddress, 0, static_cast<size_t>(load.mDesc.mSize));
        for (uint32_t block = 0; block < LuxForgeDevice::kMaxLightBlocks; ++block) {
            DescriptorDataRange range = {block * LuxForgeDevice::kLightStride,
                                         LuxForgeDevice::kLightStride, 0};
            DescriptorData param = {};
            param.mIndex = SRT_RES_IDX(Lux2DSrt, PerFrame, gLights);
            param.ppBuffers = &lights;
            param.pRanges = &range;
            updateDescriptorSet(device->renderer, frame * LuxForgeDevice::kMaxLightBlocks + block,
                                device->lightSet, 1, &param);
        }
    }

    for (uint32_t id = LuxForgeDevice::kMaxTextures; id >= 1; --id)
        device->freeTextureIds.push_back(id);
    const uint8_t white[4] = {255, 255, 255, 255};
    const void* whiteMip[] = {white};
    device->whiteTexture = CreateTextureImpl(device, 1, 1, whiteMip, false, false);
    if (!device->whiteTexture) {
        error = "White texture could not be created";
        return false;
    }
    return true;
}

void Shutdown2D(LuxForgeDevice* device) {
    CollectGarbage(device, true);
    for (uint32_t id = 1; id <= LuxForgeDevice::kMaxTextures; ++id)
        if (device->textures[id].texture) {
            removeResource(device->textures[id].texture);
            device->textures[id] = {};
        }
    for (auto& frame : device->frames) {
        for (Buffer* buffer : frame.retired)
            removeResource(buffer);
        frame.retired.clear();
        if (frame.vertices)
            removeResource(frame.vertices);
        if (frame.drawSet)
            removeDescriptorSet(device->renderer, frame.drawSet);
        if (frame.visibility.set)
            removeDescriptorSet(device->renderer, frame.visibility.set);
#if defined(DIRECT3D12)
        if (frame.skinBatches)
            removeDescriptorSet(device->renderer, frame.skinBatches);
#endif
        for (auto* buffer : {frame.visibility.input, frame.visibility.indices,
                             frame.visibility.arguments, frame.visibility.readback})
            if (buffer)
                removeResource(buffer);
        if (frame.uniforms)
            removeResource(frame.uniforms);
        frame = {};
    }
    for (auto& slot : device->buffers)
        ReleaseBuffer(device, slot);
    device->buffers.assign(1, {});
    device->freeBufferIds.clear();
    device->pendingBuffers.clear();
#if defined(DIRECT3D12)
    if (device->skinBatchPipeline)
        removePipeline(device->renderer, device->skinBatchPipeline);
    if (device->skinBatchShader)
        removeShader(device->renderer, device->skinBatchShader);
#endif
    for (auto* pipeline : {device->oceanFftPipeline, device->oceanAssemblePipeline,
                           device->skinPipeline, device->visibilityPipeline})
        if (pipeline)
            removePipeline(device->renderer, pipeline);
    for (auto* shader : {device->oceanFftShader, device->oceanAssembleShader, device->skinShader,
                         device->visibilityShader})
        if (shader)
            removeShader(device->renderer, shader);
    for (Buffer*& lights : device->lightBuffers)
        if (lights) {
            removeResource(lights);
            lights = nullptr;
        }
    if (device->lightSet)
        removeDescriptorSet(device->renderer, device->lightSet);
    device->lightSet = nullptr;
    if (device->pipelineMesh)
        removePipeline(device->renderer, device->pipelineMesh);
    device->pipelineMesh = nullptr;
    if (device->shaderMesh)
        removeShader(device->renderer, device->shaderMesh);
    device->shaderMesh = nullptr;
    if (device->pipeline2D)
        removePipeline(device->renderer, device->pipeline2D);
    if (device->pipelineDepth)
        removePipeline(device->renderer, device->pipelineDepth);
    if (device->textureSet)
        removeDescriptorSet(device->renderer, device->textureSet);
    if (device->shader2D)
        removeShader(device->renderer, device->shader2D);
    device->pipeline2D = device->pipelineDepth = nullptr;
    device->textureSet = nullptr;
    device->shader2D = nullptr;
    RemoveDepthTarget(device);
}

// Binds the swap-chain image and depth buffer, optionally clearing both.
void BindPass(LuxForgeDevice* device, bool clear, const float color[4]) {
    Cmd* cmd = device->element.pCmds[0];
    if (device->passOpen)
        cmdBindRenderTargets(cmd, nullptr);
    BindRenderTargetsDesc bind = {};
    bind.mRenderTargetCount = 1;
    bind.mRenderTargets[0].pRenderTarget = device->swapChain->ppRenderTargets[device->imageIndex];
    bind.mRenderTargets[0].mLoadAction = clear ? LOAD_ACTION_CLEAR : LOAD_ACTION_LOAD;
    bind.mRenderTargets[0].mStoreAction = STORE_ACTION_STORE;
    if (clear) {
        bind.mRenderTargets[0].mClearValue = {{color[0], color[1], color[2], color[3]}};
        bind.mRenderTargets[0].mOverrideClearValue = 1;
    }
    bind.mDepthStencil.pDepthStencil = device->depth;
    bind.mDepthStencil.mLoadAction = clear ? LOAD_ACTION_CLEAR : LOAD_ACTION_LOAD;
    bind.mDepthStencil.mStoreAction = STORE_ACTION_STORE;
    bind.mDepthStencil.mLoadActionStencil = LOAD_ACTION_DONTCARE;
    bind.mDepthStencil.mStoreActionStencil = STORE_ACTION_DONTCARE;
    cmdBindRenderTargets(cmd, &bind);
    cmdSetViewport(cmd, 0.0f, 0.0f, static_cast<float>(device->width),
                   static_cast<float>(device->height), 0.0f, 1.0f);
    cmdSetScissor(cmd, 0, 0, device->width, device->height);
    device->passOpen = true;
    device->boundPipeline = nullptr;
    device->boundTexture = 0;
}

void EndPass(LuxForgeDevice* device) {
    if (device->passOpen) {
        cmdBindRenderTargets(device->element.pCmds[0], nullptr);
        device->passOpen = false;
    }
}

bool EnsureVertexCapacity(LuxForgeDevice* device, LuxForgeDevice::FrameResources& frame,
                          uint64_t bytes) {
    if (frame.vertices && frame.vertexUsed + bytes <= frame.vertexCapacity)
        return true;
    uint64_t capacity = frame.vertexCapacity ? frame.vertexCapacity : (1ull << 20);
    while (capacity < bytes)
        capacity *= 2;
    if (frame.vertices && capacity == frame.vertexCapacity)
        capacity *= 2;
    if (capacity > device->maxFrameVertexBytes)
        capacity = device->maxFrameVertexBytes;
    if (capacity < bytes) {
        device->lastError = "Frame vertex data exceeds maxFrameVertexBytes";
        return false;
    }
    Buffer* buffer = nullptr;
    BufferLoadDesc load = {};
    load.ppBuffer = &buffer;
    load.mDesc.mSize = capacity;
    load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
    load.mDesc.mDescriptors = DESCRIPTOR_TYPE_VERTEX_BUFFER;
    load.mDesc.pName = "LuxForge frame vertices";
    addResource(&load, nullptr);
    waitForAllResourceLoads();
    if (!buffer || !buffer->pCpuMappedAddress) {
        device->lastError = "Vertex buffer allocation failed";
        return false;
    }
    if (frame.vertices)
        frame.retired.push_back(frame.vertices); // earlier draws of this frame still read it
    frame.vertices = buffer;
    frame.vertexCapacity = capacity;
    frame.vertexUsed = 0;
    return true;
}

void Destroy(LuxForgeDevice* device) {
    if (!device)
        return;
    std::lock_guard<std::mutex> lock(g_DeviceMutex);
    if (device->renderer) {
        // Consume an acquired image semaphore even if the caller abandons an open frame.
        // A queue-idle wait alone does not wait for an unconsumed image-acquisition signal.
        if (device->frameOpen && !ResetRequested())
            EndFrame(device);
        if (device->graphicsQueue)
            waitQueueIdle(device->graphicsQueue);
#if defined(DIRECT3D12)
        if (device->frameReady)
            CloseHandle(device->frameReady);
#endif
        RemoveCaptureBuffer(device);
        if (device->timingQueries)
            exitQueryPool(device->renderer, device->timingQueries);
        ShutdownScene(device);
        Shutdown2D(device);
        DestroyForgeRayTracing(device->rayTracing);
        for (auto* semaphore : device->imageAcquired)
            exitSemaphore(device->renderer, semaphore);
        if (device->cmdRing.mPoolCount)
            exitGpuCmdRing(device->renderer, &device->cmdRing);
        if (device->swapChain)
            RemoveSwapChain(device);
        if (device->graphicsQueue)
            exitQueue(device->renderer, device->graphicsQueue);
        if (--g_RendererUsers == 0) {
#ifdef LUX_FORGE_NVIDIA_DLSS
            StopDlss(device->renderer);
#endif
#if defined(DIRECT3D12) || defined(VULKAN)
            if (g_SharedRootSignatures)
                exitRootSignature(device->renderer);
#endif
            exitResourceLoaderInterface(device->renderer);
            exitRenderer(device->renderer);
            exitGPUConfiguration();
            g_SharedRenderer = nullptr;
            g_SharedRootSignatures = false;
        }
    }
    delete device;
    ReleasePlatform();
}

LuxForgeDevice* Create(const LuxForgeInitDesc* desc, char* error, size_t errorSize) {
    if (!desc || (!desc->nativeWindow && !desc->nativeWindowId)) {
        CopyText(error, errorSize, "No native window");
        return nullptr;
    }
    std::unique_lock<std::mutex> lock(g_DeviceMutex);
    if (!g_SharedRenderer)
        g_ResetRequested.store(false);
    std::string reason;
    if (!AcquirePlatform(reason)) {
        CopyText(error, errorSize, reason);
        return nullptr;
    }
    auto* device = new LuxForgeDevice();
    device->validationErrorBase = g_ValidationErrors.load();
    device->validationWarningBase = g_ValidationWarnings.load();
    device->framesInFlight = desc->framesInFlight ? desc->framesInFlight : 2;
#if defined(DIRECT3D12)
    device->gpuTimeoutNs = desc->gpuTimeoutNs;
#endif
    if (device->framesInFlight > 8)
        device->framesInFlight = 8;
    // The shared Forge renderer enables validation at build time. Report the actual mode,
    // rather than pretending a per-viewport request can change that process-wide setting.
#if defined(ENABLE_GRAPHICS_VALIDATION)
    device->validation = true;
#else
    device->validation = false;
#endif

    if (!g_SharedRenderer) {
        RendererDesc settings = {};
        settings.mEnableGpuBasedValidation = false;
        initGPUConfiguration(settings.pExtendedSettings);
        {
            std::lock_guard<std::mutex> logLock(g_InitializationLogMutex);
            g_InitializationError.clear();
            g_CaptureInitializationError = true;
        }
        initRenderer("LuxEngine", &settings, &g_SharedRenderer);
        {
            std::lock_guard<std::mutex> logLock(g_InitializationLogMutex);
            g_CaptureInitializationError = false;
            reason = g_InitializationError;
        }
        if (!g_SharedRenderer) {
            exitGPUConfiguration();
            delete device;
            ReleasePlatform();
            CopyText(error, errorSize,
                     reason.empty() ? "The Forge renderer failed to start" : reason);
            return nullptr;
        }
        setupGPUConfigurationPlatformParameters(g_SharedRenderer, settings.pExtendedSettings);
        initResourceLoaderInterface(g_SharedRenderer);
#if defined(DIRECT3D12) || defined(VULKAN)
        RootSignatureDesc signatures = {};
        INIT_RS_DESC(signatures, "default.rootsig", "compute.rootsig");
        initRootSignature(g_SharedRenderer, &signatures);
        g_SharedRootSignatures = true;
#endif
#ifdef LUX_FORGE_NVIDIA_DLSS
        g_NgxDlssAvailable = ConfigureDlss(g_SharedRenderer, false);
#endif
    }
    device->renderer = g_SharedRenderer;
    device->rayTracing = CreateForgeRayTracing(
        device->renderer, desc->disableRayInstancePool
                              ? 0
                              : device->framesInFlight * LuxForgeDevice::kMaxScenePasses);
    ++g_RendererUsers;
    QueueDesc queue = {};
    queue.mType = QUEUE_TYPE_GRAPHICS;
    initQueue(device->renderer, &queue, &device->graphicsQueue);
#if defined(DIRECT3D12) || defined(VULKAN)
    if (device->graphicsQueue && device->renderer->pGpu->mTimestampQueries) {
        getTimestampFrequency(device->graphicsQueue, &device->timestampFrequency);
        if (std::isfinite(device->timestampFrequency) && device->timestampFrequency > 0) {
            const auto count = device->framesInFlight * LuxForgeDevice::kTimingQueriesPerSlot;
            const QueryPoolDesc queries{"LuxForge GPU timings", QUERY_TYPE_TIMESTAMP, count, 0};
            initQueryPool(device->renderer, &queries, &device->timingQueries);
        }
    }
#endif
    device->frameStats.gpuTimeMs = device->frameStats.gpuShadowTimeMs = -1.0;
    device->frameStats.gpuSceneColorTimeMs = device->frameStats.gpuCompositeTimeMs = -1.0;
    device->frameStats.gpuTemporalTimeMs = device->frameStats.gpuPostTimeMs = -1.0;
#if defined(_WIN32)
    device->window.type = WINDOW_HANDLE_TYPE_WIN32;
    device->window.window = static_cast<HWND>(desc->nativeWindow);
#elif defined(__APPLE__)
    device->window.window = desc->nativeWindow;
#else
    if (desc->windowType == LUX_FORGE_WINDOW_WAYLAND) {
        device->window.type = WINDOW_HANDLE_TYPE_WAYLAND;
        device->window.wl_display = static_cast<wl_display*>(desc->nativeDisplay);
        device->window.wl_surface = static_cast<wl_surface*>(desc->nativeWindow);
    } else {
        device->window.type = WINDOW_HANDLE_TYPE_XLIB;
        device->window.display = static_cast<Display*>(desc->nativeDisplay);
        device->window.window = static_cast<Window>(desc->nativeWindowId);
    }
#endif
    device->width = desc->width ? desc->width : 1;
    device->height = desc->height ? desc->height : 1;
    device->vsyncInterval = desc->vsync ? 1 : 0;
    if (!AddSwapChain(device)) {
        lock.unlock();
        Destroy(device);
        CopyText(error, errorSize, "The Forge could not create a swap chain for the window");
        return nullptr;
    }
    GpuCmdRingDesc ring = {};
    ring.pQueue = device->graphicsQueue;
    ring.mPoolCount = device->framesInFlight;
    ring.mCmdPerPoolCount = 1;
    ring.mAddSyncPrimitives = true;
    initGpuCmdRing(device->renderer, &ring, &device->cmdRing);
    device->imageAcquired.resize(device->framesInFlight);
    for (auto& semaphore : device->imageAcquired)
        initSemaphore(device->renderer, &semaphore);
    if (desc->maxFrameVertexBytes)
        device->maxFrameVertexBytes = desc->maxFrameVertexBytes;
    std::string setupError;
    if (!DeviceAlive(device, "after swap chain"))
        setupError = "GPU device was lost after swap chain creation";
    else if (!AddDepthTarget(device))
        setupError = "Depth buffer could not be created";
    else if (!DeviceAlive(device, kAfterDepthTarget))
        setupError = "GPU device was lost after depth target creation";
    else if (Init2D(device, setupError)) {
        if (DeviceAlive(device, "after 2D initialization")) {
            ++device->swapchainCreations;
            return device;
        }
        setupError = "GPU device was lost after 2D initialization";
    }
    lock.unlock();
    Destroy(device);
    CopyText(error, errorSize,
             setupError.empty() ? "2D renderer could not be initialized" : setupError);
    return nullptr;
}

void CollectGpuTimings(LuxForgeDevice* device, uint32_t slot) {
    if (!device->timingQueries || device->slotSubmitted[slot] <= device->frameStats.gpuTimingFrame)
        return;
    const auto& timing = device->timingSlots[slot];
    const auto first = slot * LuxForgeDevice::kTimingQueriesPerSlot;
    const auto elapsed = [&](uint32_t query) {
        QueryData data = {};
        getQueryData(device->renderer, device->timingQueries, query, &data);
        return data.mValid && data.mEndTimestamp >= data.mBeginTimestamp
                   ? double(data.mEndTimestamp - data.mBeginTimestamp) * 1000.0 /
                         device->timestampFrequency
                   : -1.0;
    };
    device->frameStats.gpuTimingFrame = device->slotSubmitted[slot];
    device->frameStats.gpuTimeMs = elapsed(first);
    const std::array<double*, LuxForgeDevice::kTimingStageCount> stageTimes{
        &device->frameStats.gpuShadowTimeMs, &device->frameStats.gpuSceneColorTimeMs,
        &device->frameStats.gpuCompositeTimeMs, &device->frameStats.gpuTemporalTimeMs,
        &device->frameStats.gpuPostTimeMs};
    for (auto* total : stageTimes)
        *total = 0;
    for (uint32_t i = 0; i < timing.count; ++i) {
        auto& total = *stageTimes[static_cast<size_t>(timing.stages[i])];
        const double part = elapsed(first + 1 + i);
        total = total < 0 || part < 0 ? -1.0 : total + part;
    }
}

#if defined(DIRECT3D12)
int WaitForFrameSlot(LuxForgeDevice* device, Fence* fence) {
    auto* native = fence->mDx.pFence;
    const auto target = fence->mDx.mFenceValue;
    const auto start = Clock::now();
    for (;;) {
        const auto completed = native->GetCompletedValue();
        if (completed == UINT64_MAX) {
            g_ResetRequested.store(true);
            return Fail(device, "GPU device was lost during frame wait"), LUX_FORGE_FRAME_ERROR;
        }
        if (completed >= target)
            return LUX_FORGE_FRAME_READY;
        if (!device->frameReady)
            device->frameReady = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!device->frameReady)
            return Fail(device, "Cannot create frame fence event"), LUX_FORGE_FRAME_ERROR;
        if (device->armedFence != fence || device->armedValue != target) {
            if (FAILED(native->SetEventOnCompletion(target, device->frameReady)))
                return Fail(device, "Cannot arm frame fence event"), LUX_FORGE_FRAME_ERROR;
            device->armedFence = fence;
            device->armedValue = target;
        }
        DWORD timeout = INFINITE;
        if (device->gpuTimeoutNs) {
            const uint64_t elapsed =
                std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
            if (elapsed >= device->gpuTimeoutNs)
                return Fail(device, "GPU frame fence timed out"), LUX_FORGE_FRAME_TIMEOUT;
            const auto remaining = device->gpuTimeoutNs - elapsed;
            timeout = static_cast<DWORD>(
                std::min<uint64_t>(1 + (remaining - 1) / 1'000'000, INFINITE - 1));
        }
        if (WaitForSingleObject(device->frameReady, timeout) == WAIT_FAILED)
            return Fail(device, "Cannot wait for frame fence"), LUX_FORGE_FRAME_ERROR;
    }
}
#endif

int BeginFrame(LuxForgeDevice* device) {
    if (!device)
        return LUX_FORGE_FRAME_ERROR;
    if (ResetRequested())
        return Fail(device, "GPU device was lost"), LUX_FORGE_FRAME_ERROR;
    if (!device->swapChain || !device->depth)
        return Fail(device, "Swap chain is unavailable"), LUX_FORGE_FRAME_ERROR;
    if (device->frameOpen)
        return Fail(device, "BeginFrame called twice"), LUX_FORGE_FRAME_ERROR;
#if defined(_WIN32)
    if (IsIconic(device->window.window))
        return LUX_FORGE_FRAME_SKIPPED;
#endif

    device->frameStats.uploadBytes = 0;
    device->frameStats.cpuWaitMs = 0;
    device->frameStats.uploadWaitMs = 0;
    device->frameStats.uploadCpuMs = 0;
    const auto& ring = device->cmdRing;
    auto* fence = ring.pFences[(ring.mPoolIndex + 1) % ring.mPoolCount][0];
#if defined(DIRECT3D12)
    if (fence->mDx.pFence->GetCompletedValue() != fence->mDx.mFenceValue) {
        const auto start = Clock::now();
        const int result = WaitForFrameSlot(device, fence);
        device->frameStats.cpuWaitMs = ElapsedMs(start);
        if (result != LUX_FORGE_FRAME_READY)
            return result;
    }
#else
    FenceStatus status = FENCE_STATUS_COMPLETE;
    getFenceStatus(device->renderer, fence, &status);
    if (status == FENCE_STATUS_INCOMPLETE) {
        const auto start = Clock::now();
        waitForFences(device->renderer, 1, &fence);
        device->frameStats.cpuWaitMs = ElapsedMs(start);
    }
#endif
    device->element = getNextGpuCmdRingElement(&device->cmdRing, true, 1);
    resetCmdPool(device->renderer, device->element.pCmdPool);
    device->frameSlot = device->cmdRing.mPoolIndex;
    if (device->slotSubmitted[device->frameSlot] > device->completedFrames)
        device->completedFrames = device->slotSubmitted[device->frameSlot];
    {
        // This slot's previous frame is finished: its per-frame memory can be reused.
        auto& frame = device->frames[device->frameSlot];
        for (Buffer* buffer : frame.retired)
            removeResource(buffer);
        frame.retired.clear();
        frame.vertexUsed = 0;
        frame.draws = 0;
#if defined(DIRECT3D12)
        frame.skinBatchesUsed = 0;
#endif
    }
    // Block 0 of this frame: no lighting until SetLighting (zeroes, like a fresh Vulkan frame).
    if (device->lightBuffers[device->frameSlot])
        std::memset(device->lightBuffers[device->frameSlot]->pCpuMappedAddress, 0,
                    LuxForgeDevice::kLightStride);
    device->lightBlocksUsed = 1;
    device->currentLight = 0;
    device->pointShadowMask = 0;
    device->sun = {};
    device->pointLighting.count = 0;
    CollectGarbage(device, false);
    BeginSceneFrame(device);
    device->frameStats.drawCalls = 0;
    device->frameStats.instancedDrawCalls = 0;
    device->frameStats.instancedObjects = 0;
    device->frameStats.indirectDrawCalls = 0;
    device->frameStats.cullingCandidates = 0;
    auto& visibility = device->frames[device->frameSlot].visibility;
    device->frameStats.completedCullingCandidates = visibility.candidates;
    device->frameStats.completedVisibleInstances = 0;
    if (visibility.groups) {
        const auto* commands =
            static_cast<const IndirectDrawIndexArguments*>(visibility.readback->pCpuMappedAddress);
        for (uint32_t i = 0; i < visibility.groups; ++i)
            device->frameStats.completedVisibleInstances += commands[i].mInstanceCount;
        visibility.groups = visibility.candidates = 0;
    }
    device->frameStats.pipelineBinds = 0;
    device->frameStats.descriptorBinds = 0;
    device->frameStats.uniformBinds = 0;
    device->frameStats.computeDispatches = 0;
    device->frameStats.rayTracedPasses = 0;
    device->frameStats.accelerationStructureBuilds = 0;
    device->frameStats.rayInstanceBufferAllocations = 0;
    device->frameStats.rayInstanceBufferReuses = 0;
    device->frameStats.rayTriangleBufferAllocations = 0;
    device->frameStats.rayTriangleRangeReuses = 0;
    device->frameStats.rayTriangleBudgetMisses = 0;
    device->frameStats.volumetricFogPasses = 0;
    device->frameStats.rayVolumetricFogPasses = 0;
    device->frameStats.waterReflectionPasses = 0;
    device->frameStats.waterTemporalResolvePasses = 0;
    device->frameStats.waterTemporalHistoryPasses = 0;
    device->frameStats.temporalResolvePasses = 0;
    device->frameStats.dlssPasses = 0;
    device->frameStats.dlssRenderWidth = device->frameStats.dlssRenderHeight = 0;
    device->frameStats.temporalHistoryPasses = 0;
    device->frameStats.restirPasses = 0;
    device->frameStats.temporalRestirPasses = 0;
    device->frameStats.rayDenoiserPasses = 0;
    device->frameStats.rayDiffuseResolvePasses = 0;
    device->frameStats.rayDiffuseHistoryPasses = 0;
    device->frameStats.rayDepthReusePasses = 0;
    device->frameStats.objectMotionDraws = 0;
    device->frameStats.skinningDispatches = 0;
    device->frameStats.deformedMotionDraws = device->frameStats.waterMotionDraws = 0;
    device->frameStats.radianceCascadePasses = 0;
    device->frameStats.virtualShadowPages = 0;
    device->frameStats.reusedShadowPages = 0;
    device->frameStats.requestedShadowPages = 0;
    device->frameStats.vertexBytes = 0;

    uint32_t index = UINT32_MAX;
    acquireNextImage(device->renderer, device->swapChain, device->imageAcquired[device->frameSlot],
                     nullptr, &index);
    if (index == UINT32_MAX) {
        // Swap chain is out of date; rebuild it at the current size and skip this frame.
        if (!RecreateSwapChain(device))
            return Fail(device, "Swap chain could not be recreated"), LUX_FORGE_FRAME_ERROR;
        return LUX_FORGE_FRAME_SKIPPED;
    }
    device->imageIndex = index;

    Cmd* cmd = device->element.pCmds[0];
    beginCmd(cmd);
    if (device->timingQueries) {
        const auto slot = device->frameSlot;
        auto& timing = device->timingSlots[slot];
        const auto first = slot * LuxForgeDevice::kTimingQueriesPerSlot;
        CollectGpuTimings(device, slot);
        timing.count = 0;
        cmdResetQuery(cmd, device->timingQueries, first, LuxForgeDevice::kTimingQueriesPerSlot);
        QueryDesc frameQuery{first};
        cmdBeginQuery(cmd, device->timingQueries, &frameQuery);
    }
    RenderTarget* target = device->swapChain->ppRenderTargets[index];
    RenderTargetBarrier barrier = {target, RESOURCE_STATE_PRESENT, RESOURCE_STATE_RENDER_TARGET};
    cmdResourceBarrier(cmd, 0, nullptr, 0, nullptr, 1, &barrier);
    device->frameOpen = true;
    device->passOpen = false;
    return LUX_FORGE_FRAME_READY;
}

int Clear(LuxForgeDevice* device, float r, float g, float b, float a) {
    if (!device || !device->frameOpen)
        return device ? Fail(device, "Clear outside a frame") : 0;
    const float color[4] = {r, g, b, a};
    BindPass(device, true, color);
    return 1;
}

bool PrepareCaptureBuffer(LuxForgeDevice* device, uint32_t width, uint32_t height) {
#if defined(DIRECT3D12)
    const uint32_t rowPitch = (width * 4 + 255u) & ~255u;
#else
    const uint32_t rowPitch = width * 4;
#endif
    if (device->captureBuffer && device->captureWidth == width && device->captureHeight == height)
        return true;
    RemoveCaptureBuffer(device);
    BufferLoadDesc load = {};
    load.ppBuffer = &device->captureBuffer;
    load.mDesc.mSize = static_cast<uint64_t>(rowPitch) * height;
    load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU;
    load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
    load.mDesc.mStartState = RESOURCE_STATE_COPY_DEST;
    load.mDesc.pName = "LuxForge frame capture";
    addResource(&load, nullptr);
    waitForAllResourceLoads();
    if (!device->captureBuffer || !device->captureBuffer->pCpuMappedAddress)
        return false;
    device->captureWidth = width;
    device->captureHeight = height;
    device->captureRowPitch = rowPitch;
    return true;
}

int EndFrame(LuxForgeDevice* device) {
    if (!device || !device->frameOpen)
        return device ? Fail(device, "EndFrame without BeginFrame") : 0;
    FlushSkinJobs(device);
    EndPass(device);
    if (device->pendingUploadBytes) {
        const ResourceUpload upload(device);
        upload.Flush(device);
        device->pendingUploadBytes = 0;
    }
    device->frameOpen = false;
    Cmd* cmd = device->element.pCmds[0];
    RenderTarget* target = device->swapChain->ppRenderTargets[device->imageIndex];
    if (device->timingQueries) {
        QueryDesc frameQuery{device->frameSlot * LuxForgeDevice::kTimingQueriesPerSlot};
        cmdEndQuery(cmd, device->timingQueries, &frameQuery);
        cmdResolveQuery(cmd, device->timingQueries, frameQuery.mIndex,
                        1 + device->timingSlots[device->frameSlot].count);
    }

    const bool capture =
        device->captureRequested && PrepareCaptureBuffer(device, target->mWidth, target->mHeight);
    if (capture) {
        RenderTargetBarrier toCopy = {target, RESOURCE_STATE_RENDER_TARGET,
                                      RESOURCE_STATE_COPY_SOURCE};
        cmdResourceBarrier(cmd, 0, nullptr, 0, nullptr, 1, &toCopy);
        SubresourceDataDesc sub = {};
#if defined(VULKAN) || defined(METAL)
        sub.mRowPitch = device->captureRowPitch;
        sub.mSlicePitch = device->captureRowPitch * device->captureHeight;
#endif
        cmdCopySubresource(cmd, device->captureBuffer, target->pTexture, &sub);
        RenderTargetBarrier toPresent = {target, RESOURCE_STATE_COPY_SOURCE,
                                         RESOURCE_STATE_PRESENT};
        cmdResourceBarrier(cmd, 0, nullptr, 0, nullptr, 1, &toPresent);
    } else {
        RenderTargetBarrier toPresent = {target, RESOURCE_STATE_RENDER_TARGET,
                                         RESOURCE_STATE_PRESENT};
        cmdResourceBarrier(cmd, 0, nullptr, 0, nullptr, 1, &toPresent);
    }
    endCmd(cmd);

    QueueSubmitDesc submit = {};
    submit.mCmdCount = 1;
    submit.ppCmds = &cmd;
    submit.mWaitSemaphoreCount = 1;
    submit.ppWaitSemaphores = &device->imageAcquired[device->frameSlot];
    submit.mSignalSemaphoreCount = 1;
    submit.ppSignalSemaphores = &device->renderFinished[device->imageIndex];
    submit.pSignalFence = device->element.pFence;
    queueSubmit(device->graphicsQueue, &submit);
    device->slotSubmitted[device->frameSlot] = ++device->frameNumber;

    if (capture) {
        // This frame's ring fence; waiting on it later (even after reuse) covers the copy.
        device->captureFence = device->element.pFence;
        device->captureSlot = device->frameSlot;
        device->captureFrame = device->frameNumber;
        device->captureRequested = false;
        device->captureRecorded = true;
    }

    QueuePresentDesc present = {};
    present.pSwapChain = device->swapChain;
    present.mIndex = static_cast<uint8_t>(device->imageIndex);
    present.mWaitSemaphoreCount = 1;
    present.ppWaitSemaphores = &device->renderFinished[device->imageIndex];
    present.mSubmitDone = true;
    queuePresent(device->graphicsQueue, &present);
    if (ResetRequested())
        return Fail(device, "GPU device was lost while presenting");
    ++device->framesPresented;
    return 1;
}

int Resize(LuxForgeDevice* device, uint32_t width, uint32_t height) {
    if (!device)
        return 0;
    if (device->frameOpen)
        return Fail(device, "Resize during a frame");
    if (width == 0 || height == 0)
        return 1; // minimized; keep the old swap chain until a real size arrives
    if (device->swapChain && device->depth && width == device->width && height == device->height)
        return 1;
    device->width = width;
    device->height = height;
    return RecreateSwapChain(device) ? 1 : Fail(device, "Swap chain could not be resized");
}

int SetVSyncInterval(LuxForgeDevice* device, int interval) {
    if (!device)
        return 0;
    if (device->frameOpen)
        return Fail(device, "VSync interval change during a frame");
    if (interval < 0 || interval > kMaxVSyncInterval)
        return Fail(device, "VSync interval is not supported by the backend");
    const bool ready = device->swapChain && device->depth;
    if (ready && interval == device->vsyncInterval)
        return 1;
#if defined(DIRECT3D12)
    if (ready && interval > 0 && device->vsyncInterval > 0) {
        device->swapChain->mDx.mSyncInterval = static_cast<uint32_t>(interval);
        device->vsyncInterval = interval;
        return 1;
    }
#endif
    const int previous = device->vsyncInterval;
    device->vsyncInterval = interval;
    if (RecreateSwapChain(device))
        return 1;
    device->vsyncInterval = previous;
    return Fail(device, "VSync change failed");
}

int WaitIdle(LuxForgeDevice* device) {
    if (!device || !device->graphicsQueue)
        return 0;
    waitQueueIdle(device->graphicsQueue);
    device->completedFrames = device->frameNumber;
    if (!device->frameOpen)
        CollectGarbage(device, false);
    return 1;
}

int RequestCapture(LuxForgeDevice* device) {
    if (!device || !device->swapChain)
        return 0;
    device->captureRequested = true;
    return 1;
}

int ReadCapture(LuxForgeDevice* device, uint32_t* width, uint32_t* height, uint8_t* rgba,
                size_t capacity, size_t* size) {
    if (!device || !device->captureRecorded || !device->captureBuffer)
        return device ? Fail(device, "No captured frame") : 0;
    waitForFences(device->renderer, 1, &device->captureFence);
    if ((!device->frameOpen || device->frameSlot != device->captureSlot) &&
        device->slotSubmitted[device->captureSlot] == device->captureFrame)
        CollectGpuTimings(device, device->captureSlot);
    const size_t needed = static_cast<size_t>(device->captureWidth) * device->captureHeight * 4;
    if (width)
        *width = device->captureWidth;
    if (height)
        *height = device->captureHeight;
    if (size)
        *size = needed;
    if (!rgba || capacity < needed)
        return rgba ? Fail(device, "Capture buffer too small") : 1;
    const auto* source = static_cast<const uint8_t*>(device->captureBuffer->pCpuMappedAddress);
    for (uint32_t y = 0; y < device->captureHeight; ++y) {
        const uint8_t* row = source + static_cast<size_t>(y) * device->captureRowPitch;
        uint8_t* out = rgba + static_cast<size_t>(y) * device->captureWidth * 4;
        for (uint32_t x = 0; x < device->captureWidth; ++x) {
            out[x * 4 + 0] = row[x * 4 + 2]; // BGRA -> RGBA
            out[x * 4 + 1] = row[x * 4 + 1];
            out[x * 4 + 2] = row[x * 4 + 0];
            out[x * 4 + 3] = row[x * 4 + 3];
        }
    }
    device->captureRecorded = false;
    return 1;
}

uint64_t FramesPresented(const LuxForgeDevice* device) {
    return device ? device->framesPresented : 0;
}

uint32_t CreateTexture(LuxForgeDevice* device, uint32_t width, uint32_t height,
                       const void* const* mipPixels, int nearest, int srgb, uint32_t mipLevels) {
    if (!device || !device->textureSet || !width || !height || !mipPixels || mipLevels == 0 ||
        mipLevels > 15 || (mipLevels > 1 && (std::max(width, height) >> (mipLevels - 1)) == 0))
        return 0;
    const uint32_t id =
        CreateTextureImpl(device, width, height, mipPixels, nearest != 0, srgb != 0, mipLevels);
    if (id)
        ++device->liveTextures;
    return id;
}

bool IsUserTexture(const LuxForgeDevice* device, uint32_t id) {
    return device && id != 0 && id <= LuxForgeDevice::kMaxTextures && id != device->whiteTexture &&
           device->textures[id].texture != nullptr;
}

void DestroyTexture(LuxForgeDevice* device, uint32_t id) {
    if (!IsUserTexture(device, id))
        return;
    for (const auto& pending : device->pendingTextures)
        if (pending.id == id)
            return; // already scheduled
    // Frames up to the one being recorded may still sample it.
    device->pendingTextures.push_back({device->frameNumber + (device->frameOpen ? 1u : 0u), id});
    --device->liveTextures;
}

int HasTexture(const LuxForgeDevice* device, uint32_t id) {
    if (!IsUserTexture(device, id))
        return 0;
    for (const auto& pending : device->pendingTextures)
        if (pending.id == id)
            return 0;
    return 1;
}

void FillDrawConstants(LuxDraw& out, const float* viewProjection, const float* model,
                       const float* albedo, float srgb, float metallic, float roughness, float pbr,
                       bool nearest) {
    std::memcpy(out.viewProjection, viewProjection, sizeof out.viewProjection);
    std::memcpy(out.model, model, sizeof out.model);
    std::memcpy(out.albedo, albedo, sizeof out.albedo);
    out.colorOptions[0] = srgb;
    out.colorOptions[1] = metallic;
    out.colorOptions[2] = roughness;
    out.colorOptions[3] = pbr;
    out.options[0] = nearest ? 1.0f : 0.0f;
    out.options[1] = out.options[2] = out.options[3] = 0.0f;
}

void WriteDrawConstants(float* out, const float* viewProjection, const float* model,
                        const float* albedo, float srgb, float metallic, float roughness, float pbr,
                        bool nearest) {
    LuxDraw values;
    FillDrawConstants(values, viewProjection, model, albedo, srgb, metallic, roughness, pbr,
                      nearest);
    std::memcpy(out, &values, offsetof(LuxDraw, materialOptions));
}

void BindDescriptors(LuxForgeDevice* device, Cmd* command, uint32_t index, DescriptorSet* set) {
    cmdBindDescriptorSet(command, index, set);
    ++device->frameStats.descriptorBinds;
#if defined(LUX_FORGE_TESTING) && defined(LUX_FORGE_NVIDIA_DLSS)
    if (set && set == device->dlss.set && index == device->frameSlot)
        ++g_DlssMotionBindings;
#endif
    if (set == device->lightSet || set == device->sceneSet || set == device->raySceneSet ||
        set == device->frames[device->frameSlot].drawSet)
        ++device->frameStats.uniformBinds;
}

int DrawTriangles(LuxForgeDevice* device, const LuxForgeVertex* vertices, uint32_t vertexCount,
                  const float* viewProjection, uint32_t texture, int depth) {
    if (!device || !device->frameOpen)
        return device ? Fail(device, "DrawTriangles outside a frame") : 0;
    if (!vertices || vertexCount == 0 || vertexCount % 3 != 0 || !viewProjection)
        return Fail(device, "DrawTriangles needs a non-empty triangle list and a matrix");
    if (texture == 0)
        texture = device->whiteTexture;
    else if (!HasTexture(device, texture))
        return Fail(device, "DrawTriangles with an unknown or destroyed texture");
    auto& frame = device->frames[device->frameSlot];
    if (frame.draws >= LuxForgeDevice::kMaxDraws)
        return Fail(device, "Too many draw calls in one frame for the Forge backend");
    const uint64_t bytes = static_cast<uint64_t>(vertexCount) * LuxForgeDevice::kVertexStride;
    if (bytes > device->maxFrameVertexBytes - device->frameStats.vertexBytes)
        return Fail(device, "Frame vertex data exceeds maxFrameVertexBytes");
    if (!EnsureVertexCapacity(device, frame, bytes))
        return 0;
    std::memcpy(static_cast<uint8_t*>(frame.vertices->pCpuMappedAddress) + frame.vertexUsed,
                vertices, static_cast<size_t>(bytes));
    const uint64_t vertexOffset = frame.vertexUsed;
    frame.vertexUsed += bytes;

    float* constants =
        reinterpret_cast<float*>(static_cast<uint8_t*>(frame.uniforms->pCpuMappedAddress) +
                                 static_cast<size_t>(frame.draws) * LuxForgeDevice::kDrawStride);
    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    static const float ones[4] = {1, 1, 1, 1};
    WriteDrawConstants(constants, viewProjection, identity, ones, 0, 0, 0, 0,
                       device->textures[texture].nearest);

    if (!device->passOpen)
        BindPass(device, false, nullptr);
    Cmd* cmd = device->element.pCmds[0];
    Pipeline* pipeline = depth ? device->pipelineDepth : device->pipeline2D;
    if (pipeline != device->boundPipeline) {
        cmdBindPipeline(cmd, pipeline);
        device->boundPipeline = pipeline;
        ++device->frameStats.pipelineBinds;
    }
    if (texture != device->boundTexture) {
        BindDescriptors(device, cmd, texture, device->textureSet);
        device->boundTexture = texture;
    }
    BindDescriptors(device, cmd, frame.draws, frame.drawSet);
    const uint32_t stride = LuxForgeDevice::kVertexStride;
    cmdBindVertexBuffer(cmd, 1, &frame.vertices, &stride, &vertexOffset);
    cmdDraw(cmd, vertexCount, 0);
    ++frame.draws;
    ++device->frameStats.drawCalls;
    device->frameStats.vertexBytes += bytes;
    return 1;
}

void Stats(const LuxForgeDevice* device, LuxForgeStats* stats) {
    if (!stats)
        return;
    *stats = {};
    if (!device)
        return;
    *stats = device->frameStats;
    stats->liveTextures = device->liveTextures;
    stats->pendingDeletes =
        static_cast<uint32_t>(device->pendingTextures.size() + device->pendingBuffers.size() +
                              device->pendingTargets.size() + device->pendingEnvironments.size());
    stats->scenePasses = device->scenePasses;
    stats->textureBytes = 0;
    for (uint32_t id = 1; id < device->textures.size(); ++id)
        if (id != device->whiteTexture)
            stats->textureBytes += device->textures[id].bytes;
    stats->sceneBytes = device->sceneBytes;
    const auto buffer = [stats](const Buffer* resource, bool live = true) {
        if (resource) {
            stats->bufferBytes += resource->mSize;
            stats->liveBuffers += live ? 1 : 0;
        }
    };
    buffer(device->captureBuffer);
    stats->bufferBytes += device->skinBindBytes;
    stats->liveBuffers += device->liveSkinBinds;
    for (const auto& slot : device->buffers) {
        buffer(slot.buffer, !slot.pendingDelete);
        if (const auto* skin = slot.skin) {
            for (auto* palette : skin->palettes)
                buffer(palette, !slot.pendingDelete);
        }
        if (const auto* ocean = slot.ocean)
            for (const auto* resource :
                 {ocean->seed, ocean->rows, ocean->columns, ocean->constants})
                buffer(resource, !slot.pendingDelete);
    }
    for (const auto& frame : device->frames) {
        buffer(frame.uniforms);
        buffer(frame.visibility.input);
        buffer(frame.visibility.indices);
        buffer(frame.visibility.arguments);
        buffer(frame.visibility.readback);
        buffer(frame.vertices);
        for (const auto* retired : frame.retired) {
            buffer(retired, false);
            ++stats->pendingDeletes;
        }
    }
    for (const auto* lights : device->lightBuffers)
        buffer(lights);
    for (const auto* uniforms : device->sceneUniforms)
        buffer(uniforms);
    if (device->fog) {
        buffer(device->fog->constants);
        buffer(device->fog->volume);
        buffer(device->fog->history);
    }
    if (const auto* cascades = device->radianceCascades) {
        buffer(cascades->constants);
        buffer(cascades->radiance[0]);
        buffer(cascades->radiance[1]);
        buffer(cascades->irradiance);
    }
#if defined(VULKAN) && defined(ENABLE_RAYTRACING)
    if (const auto* restir = device->restir) {
        buffer(restir->candidates);
        buffer(restir->output);
        buffer(restir->temporalParams);
        buffer(restir->history[0]);
        buffer(restir->history[1]);
        for (const auto& retired : restir->retired) {
            buffer(retired.candidates, false);
            buffer(retired.output, false);
            buffer(retired.history[0], false);
            buffer(retired.history[1], false);
            stats->pendingDeletes += 4;
        }
    }
#endif
    stats->validationErrors = static_cast<uint32_t>(
        std::min<uint64_t>(UINT32_MAX, g_ValidationErrors.load() - device->validationErrorBase));
    stats->validationWarnings = static_cast<uint32_t>(std::min<uint64_t>(
        UINT32_MAX, g_ValidationWarnings.load() - device->validationWarningBase));
    stats->swapchainRecreations = device->swapchainCreations ? device->swapchainCreations - 1 : 0;
}

bool IsLiveBuffer(const LuxForgeDevice* device, uint32_t id) {
    return device && id > 0 && id < device->buffers.size() && device->buffers[id].buffer &&
           !device->buffers[id].pendingDelete;
}

uint32_t TrackBuffer(LuxForgeDevice* device, const LuxForgeDevice::BufferSlot& slot) {
    if (device->freeBufferIds.empty()) {
        device->buffers.push_back(slot);
        return static_cast<uint32_t>(device->buffers.size() - 1);
    }
    const uint32_t id = device->freeBufferIds.back();
    device->freeBufferIds.pop_back();
    device->buffers[id] = slot;
    device->buffers[id].revision = ++device->resourceRevision;
    return id;
}

uint32_t CreateBuffer(LuxForgeDevice* device, int type, uint32_t sizeBytes) {
    if (!device || !device->renderer)
        return 0;
    if (sizeBytes == 0 || type < LUX_FORGE_BUFFER_VERTEX || type > LUX_FORGE_BUFFER_STREAM_VERTEX) {
        device->lastError = "Buffer needs a size and a valid type";
        return 0;
    }
    const ResourceUpload upload(device);
    BufferLoadDesc load = {};
    Buffer* buffer = nullptr;
    load.ppBuffer = &buffer;
    load.mDesc.mSize = sizeBytes;
    const bool streamed = type == LUX_FORGE_BUFFER_STREAM_VERTEX;
    load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_GPU_ONLY;
    load.mForceReset = true;
    switch (type) {
    case LUX_FORGE_BUFFER_VERTEX:
        load.mDesc.mDescriptors = DESCRIPTOR_TYPE_VERTEX_BUFFER;
        load.mDesc.mStartState = RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        MarkForgeRayGeometry(device->rayTracing, load.mDesc);
        break;
    case LUX_FORGE_BUFFER_STREAM_VERTEX:
        load.mDesc.mDescriptors = DESCRIPTOR_TYPE_VERTEX_BUFFER;
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
        load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
        load.mDesc.mStartState = RESOURCE_STATE_GENERIC_READ;
        type = LUX_FORGE_BUFFER_VERTEX;
        break;
    case LUX_FORGE_BUFFER_INDEX:
        load.mDesc.mDescriptors = DESCRIPTOR_TYPE_INDEX_BUFFER;
        load.mDesc.mStartState = RESOURCE_STATE_INDEX_BUFFER;
        MarkForgeRayGeometry(device->rayTracing, load.mDesc);
        break;
    default: // uniform/storage: no whole-buffer view (CBVs are limited to 64 KiB)
        load.mDesc.mDescriptors = UniformBufferDescriptor;
        load.mDesc.mStartState = RESOURCE_STATE_COMMON;
        break;
    }
    load.mDesc.pName = "LuxForge buffer";
    SyncToken token = 0;
    addResource(&load, &token);
    if (token)
        upload.WaitFor([&] { waitForToken(&token); });
    if (!buffer || (streamed && !buffer->pCpuMappedAddress)) {
        if (buffer)
            removeResource(buffer);
        device->lastError = "Buffer allocation failed";
        return 0;
    }
    LuxForgeDevice::BufferSlot slot{buffer, sizeBytes, type};
    slot.streamed = streamed;
    return TrackBuffer(device, slot);
}

constexpr uint32_t kOceanUniformStride = 256;
constexpr uint32_t kOceanPasses = 3;
constexpr ResourceState kOceanRead = RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr ResourceState kOceanWrite = RESOURCE_STATE_UNORDERED_ACCESS;
constexpr ResourceState kOceanVertex = RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;

struct OceanConstants {
    uint32_t shape[4];
    float params[4];
    float params2[4];
};

static_assert(sizeof(OceanConstants) == 48);
static_assert(sizeof(LuxForgeVertex) == 64);

#include "LuxSkin.inl"

bool InitOceanPipelines(LuxForgeDevice* device) {
    const auto init = [device](const char* filename, Shader*& shader, Pipeline*& pipeline,
                               PipelineDesc& desc) {
        if (pipeline)
            return true;
        if (!shader) {
            ShaderLoadDesc load = {};
            load.mComp.pFileName = filename;
            addShader(device->renderer, &load, &shader);
        }
        if (!shader)
            return false;
        desc.mType = PIPELINE_TYPE_COMPUTE;
        desc.mComputeDesc.pShaderProgram = shader;
        addPipeline(device->renderer, &desc, &pipeline);
        return pipeline != nullptr;
    };
    PipelineDesc fft = {}, assemble = {};
    PIPELINE_LAYOUT_DESC(fft, SRT_LAYOUT_DESC(LuxOceanSrt, Persistent), NULL, NULL, NULL);
    PIPELINE_LAYOUT_DESC(assemble, SRT_LAYOUT_DESC(LuxOceanAssembleSrt, Persistent), NULL, NULL,
                         NULL);
    return init("luxoceanfft.comp", device->oceanFftShader, device->oceanFftPipeline, fft) &&
           init("luxoceanassemble.comp", device->oceanAssembleShader, device->oceanAssemblePipeline,
                assemble);
}

uint32_t CreateOceanBuffer(LuxForgeDevice* device, uint32_t n, const float* modes,
                           float patchLength, float foamThreshold, float foamSoftness,
                           float foamHalfLifeSeconds) {
    if (!device || !device->renderer)
        return 0;
    if (!modes || n < 8 || n > 256 || (n & (n - 1)) != 0 || !std::isfinite(patchLength) ||
        patchLength <= 0 || !std::isfinite(foamThreshold) || !std::isfinite(foamSoftness) ||
        foamSoftness <= 0 || !std::isfinite(foamHalfLifeSeconds) || foamHalfLifeSeconds < 0)
        return Fail(device, "Invalid ocean spectrum settings");
    const ResourceUpload upload(device);
    if (!InitOceanPipelines(device))
        return Fail(device, "Ocean compute pipelines could not be created");

    LuxForgeDevice::BufferSlot slot = {};
    slot.ocean = new LuxForgeDevice::OceanBuffers;
    slot.type = LUX_FORGE_BUFFER_VERTEX;
    slot.size = (n + 1) * (n + 1) * sizeof(LuxForgeVertex);
    auto& ocean = *slot.ocean;
    ocean.resolution = n;
    ocean.patchLength = patchLength;
    ocean.foamThreshold = foamThreshold;
    ocean.foamSoftness = foamSoftness;
    ocean.foamHalfLifeSeconds = foamHalfLifeSeconds;

    SyncToken seedUpload = {};
    const auto addBuffer = [&seedUpload](Buffer*& buffer, DescriptorType usage, ResourceState state,
                                         uint32_t count, uint32_t stride, const char* name,
                                         const void* initial = nullptr) {
        BufferLoadDesc load = {};
        load.ppBuffer = &buffer;
        load.pData = initial;
        load.mDesc.mSize = static_cast<uint64_t>(count) * stride;
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_GPU_ONLY;
        load.mDesc.mDescriptors = usage;
        load.mDesc.mStartState = state;
        load.mDesc.mElementCount = count;
        load.mDesc.mStructStride = stride;
        load.mDesc.pName = name;
        addResource(&load, initial ? &seedUpload : nullptr);
    };
    constexpr auto scratchUsage =
        static_cast<DescriptorType>(DESCRIPTOR_TYPE_BUFFER | DESCRIPTOR_TYPE_RW_BUFFER);
    constexpr auto vertexUsage =
        static_cast<DescriptorType>(DESCRIPTOR_TYPE_VERTEX_BUFFER | DESCRIPTOR_TYPE_RW_BUFFER_RAW);
    addBuffer(ocean.seed, DESCRIPTOR_TYPE_BUFFER, kOceanRead, n * n * 4, 8, "LuxOcean seeds",
              modes);
    addBuffer(ocean.rows, scratchUsage, kOceanRead, n * n * 2, 8, "LuxOcean rows");
    addBuffer(ocean.columns, scratchUsage, kOceanRead, n * n * 2, 8, "LuxOcean columns");
    addBuffer(slot.buffer, vertexUsage, kOceanVertex, slot.size / 4, 4, "LuxOcean vertices");
    BufferLoadDesc constants = {};
    constants.ppBuffer = &ocean.constants;
    constants.mDesc.mSize = device->framesInFlight * kOceanPasses * kOceanUniformStride;
    constants.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    constants.mDesc.mDescriptors = UniformBufferDescriptor;
    constants.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
    constants.mDesc.mStartState = kOceanVertex;
    constants.mDesc.pName = "LuxOcean uniforms";
    addResource(&constants, nullptr);

    upload.WaitFor(waitForAllResourceLoads);
    upload.Flush(device);
    if (!ocean.seed || !ocean.rows || !ocean.columns || !slot.buffer || !ocean.constants ||
        !ocean.constants->pCpuMappedAddress) {
        ReleaseBuffer(device, slot);
        return Fail(device, "Ocean compute buffers could not be allocated");
    }

    const DescriptorSetDesc fft =
        SRT_SET_DESC(LuxOceanSrt, Persistent, device->framesInFlight * 2, 0);
    const DescriptorSetDesc assemble =
        SRT_SET_DESC(LuxOceanAssembleSrt, Persistent, device->framesInFlight, 0);
    addDescriptorSet(device->renderer, &fft, &ocean.fft);
    addDescriptorSet(device->renderer, &assemble, &ocean.assemble);
    if (!ocean.fft || !ocean.assemble) {
        ReleaseBuffer(device, slot);
        return Fail(device, "Ocean compute descriptor sets could not be allocated");
    }

    const auto bind = [&](DescriptorSet* set, uint32_t entry, uint32_t uniformIndex, Buffer* input,
                          Buffer* output, uint32_t uniformBinding, uint32_t inputBinding,
                          uint32_t outputBinding) {
        DescriptorDataRange range = {uniformIndex * kOceanUniformStride, sizeof(OceanConstants), 0};
        DescriptorData data[3] = {};
        data[0].mIndex = uniformBinding;
        data[0].ppBuffers = &ocean.constants;
        data[0].pRanges = &range;
        data[1].mIndex = inputBinding;
        data[1].ppBuffers = &input;
        data[2].mIndex = outputBinding;
        data[2].ppBuffers = &output;
        updateDescriptorSet(device->renderer, entry, set, 3, data);
    };
    for (uint32_t frame = 0; frame < device->framesInFlight; ++frame) {
        const auto first = frame * kOceanPasses;
        bind(ocean.fft, frame * 2, first, ocean.seed, ocean.rows,
             SRT_RES_IDX(LuxOceanSrt, Persistent, gOcean),
             SRT_RES_IDX(LuxOceanSrt, Persistent, gInput),
             SRT_RES_IDX(LuxOceanSrt, Persistent, gOutput));
        bind(ocean.fft, frame * 2 + 1, first + 1, ocean.rows, ocean.columns,
             SRT_RES_IDX(LuxOceanSrt, Persistent, gOcean),
             SRT_RES_IDX(LuxOceanSrt, Persistent, gInput),
             SRT_RES_IDX(LuxOceanSrt, Persistent, gOutput));
        bind(ocean.assemble, frame, first + 2, ocean.columns, slot.buffer,
             SRT_RES_IDX(LuxOceanAssembleSrt, Persistent, gOcean),
             SRT_RES_IDX(LuxOceanAssembleSrt, Persistent, gInput),
             SRT_RES_IDX(LuxOceanAssembleSrt, Persistent, gOutput));
    }
    upload.AddBytes(static_cast<uint64_t>(n) * n * 4 * 8);
    return TrackBuffer(device, slot);
}

int UpdateOceanBuffer(LuxForgeDevice* device, uint32_t id, float time) {
    if (!IsLiveBuffer(device, id) || !device->frameOpen || !device->buffers[id].ocean ||
        !std::isfinite(time))
        return device ? Fail(device, "Ocean update needs a live mesh, open frame and finite time")
                      : 0;
    auto& slot = device->buffers[id];
    auto& ocean = *slot.ocean;
    const uint64_t frame = device->frameNumber + 1;
    if (ocean.lastDispatchFrame && ocean.lastTime == time)
        return 1;
    if (ocean.lastDispatchFrame == frame || slot.lastUsedFrame == frame)
        return Fail(device, "Ocean compute must run once per frame before drawing the mesh");

    const uint32_t n = ocean.resolution;
    const uint32_t frameSlot = device->frameSlot;
    auto* uniforms = static_cast<uint8_t*>(ocean.constants->pCpuMappedAddress) +
                     frameSlot * kOceanPasses * kOceanUniformStride;
    const float foamRetention =
        ocean.lastDispatchFrame && time > ocean.lastTime && ocean.foamHalfLifeSeconds > 0
            ? std::exp2(-(time - ocean.lastTime) / ocean.foamHalfLifeSeconds)
            : 0.f;
    OceanConstants params = {
        {n, 1, 0, 0},
        {ocean.patchLength / n, ocean.patchLength, ocean.foamThreshold, ocean.foamSoftness},
        {time, 0, ocean.lastDispatchFrame ? 1.f : 0.f, foamRetention}};
    for (uint32_t pass = 0; pass < kOceanPasses; ++pass) {
        std::memcpy(uniforms + pass * kOceanUniformStride, &params, sizeof(params));
        params.shape[1] = 0;
    }

    EndPass(device);
    Cmd* cmd = device->element.pCmds[0];
    const auto transition = [cmd](Buffer* buffer, ResourceState before, ResourceState after) {
        BufferBarrier barrier = {buffer, before, after};
        cmdResourceBarrier(cmd, 1, &barrier, 0, nullptr, 0, nullptr);
    };
    const auto bind = [device, cmd](DescriptorSet* set, uint32_t index) {
        cmdBindDescriptorSet(cmd, index, set);
        ++device->frameStats.descriptorBinds;
        ++device->frameStats.uniformBinds;
    };
    // The graphics queue orders all consumers of these buffers, including earlier frames.
    transition(ocean.rows, kOceanRead, kOceanWrite);
    cmdBindPipeline(cmd, device->oceanFftPipeline);
    bind(ocean.fft, frameSlot * 2);
    cmdDispatch(cmd, n, 2, 1);
    transition(ocean.rows, kOceanWrite, kOceanRead);
    transition(ocean.columns, kOceanRead, kOceanWrite);
    bind(ocean.fft, frameSlot * 2 + 1);
    cmdDispatch(cmd, n, 2, 1);
    transition(ocean.columns, kOceanWrite, kOceanRead);
    transition(slot.buffer, kOceanVertex, kOceanWrite);
    cmdBindPipeline(cmd, device->oceanAssemblePipeline);
    bind(ocean.assemble, frameSlot);
    const uint32_t groups = (n + 8) / 8;
    cmdDispatch(cmd, groups, groups, 1);
    transition(slot.buffer, kOceanWrite, kOceanVertex);
    device->frameStats.pipelineBinds += 2;
    device->frameStats.computeDispatches += kOceanPasses;
    ocean.lastDispatchFrame = frame;
    ocean.lastTime = time;
    return 1;
}

int UpdateBuffer(LuxForgeDevice* device, uint32_t id, const void* data, uint32_t sizeBytes,
                 uint32_t offsetBytes) {
    if (!IsLiveBuffer(device, id))
        return device ? Fail(device, "UpdateBuffer on an unknown buffer") : 0;
    auto& slot = device->buffers[id];
    if (slot.ocean || slot.skin)
        return Fail(device, "Procedural vertices are generated by compute");
    if (!data || sizeBytes == 0 || static_cast<uint64_t>(offsetBytes) + sizeBytes > slot.size)
        return Fail(device, "UpdateBuffer range is outside the buffer");
    const ResourceUpload upload(device);
    // Frames still reading the buffer must finish before the copy changes it.
    // Like the Vulkan backend, an update made during a frame is visible to that whole frame
    // (the copy runs before the frame is submitted); only already submitted frames are waited for.
    const uint64_t lastSubmittedUse =
        slot.lastUsedFrame < device->frameNumber ? slot.lastUsedFrame : device->frameNumber;
    if (lastSubmittedUse > device->completedFrames) {
        const auto* begin = device->slotSubmitted;
        const auto* end = begin + device->framesInFlight;
        const auto* submitted = std::find(begin, end, lastSubmittedUse);
        if (submitted == end)
            return Fail(device, "In-flight buffer frame has no registered fence");
        auto* fence = device->cmdRing.pFences[submitted - begin][0];
        FenceStatus status = FENCE_STATUS_COMPLETE;
        getFenceStatus(device->renderer, fence, &status);
        if (status == FENCE_STATUS_INCOMPLETE)
            upload.WaitFor([&] { waitForFences(device->renderer, 1, &fence); });
        device->completedFrames = lastSubmittedUse;
    }
    if (slot.streamed) {
        std::memcpy(static_cast<uint8_t*>(slot.buffer->pCpuMappedAddress) + offsetBytes, data,
                    sizeBytes);
        upload.AddBytes(sizeBytes);
        slot.revision = ++device->resourceRevision;
        return 1;
    }
    BufferUpdateDesc update = {};
    update.pBuffer = slot.buffer;
    update.mDstOffset = offsetBytes;
    update.mSize = sizeBytes;
    update.mCurrentState = slot.type == LUX_FORGE_BUFFER_INDEX ? RESOURCE_STATE_INDEX_BUFFER
                           : slot.type == LUX_FORGE_BUFFER_VERTEX
                               ? RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER
                               : RESOURCE_STATE_COMMON;
#if defined(DIRECT3D12)
    if (device->rayTracing &&
        (slot.type == LUX_FORGE_BUFFER_VERTEX || slot.type == LUX_FORGE_BUFFER_INDEX))
        update.mCurrentState |= RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
#endif
    beginUpdateResource(&update);
    if (!update.pMappedData)
        return Fail(device, "UpdateBuffer could not map upload memory");
    std::memcpy(update.pMappedData, data, sizeBytes);
    endUpdateResource(&update);
    upload.FinishUpdate(device, sizeBytes);
    upload.AddBytes(sizeBytes);
    slot.revision = ++device->resourceRevision;
    if (slot.type == LUX_FORGE_BUFFER_VERTEX || slot.type == LUX_FORGE_BUFFER_INDEX)
        UpdateForgeRayBuffer(device->rayTracing, slot.buffer, slot.type, slot.size, data, sizeBytes,
                             offsetBytes, device->frameNumber + (device->frameOpen ? 1 : 0));
    return 1;
}

void DestroyBuffer(LuxForgeDevice* device, uint32_t id) {
    if (!IsLiveBuffer(device, id))
        return;
    if (auto* skin = device->buffers[id].skin; skin && --skin->bind->live == 0)
        --device->liveSkinBinds;
    device->buffers[id].pendingDelete = true;
    device->pendingBuffers.push_back({device->frameNumber + (device->frameOpen ? 1u : 0u), id});
}

int HasBuffer(const LuxForgeDevice* device, uint32_t id) {
    return IsLiveBuffer(device, id) ? 1 : 0;
}

template <class Constants>
void WritePointLight(Constants& out, uint32_t i, const LuxForgePointLight& p) {
    std::copy_n(p.position, 3, out.pointPositionRadius[i]);
    out.pointPositionRadius[i][3] = p.radius;
    std::copy_n(p.color, 3, out.pointColorIntensity[i]);
    out.pointColorIntensity[i][3] = p.intensity;
    std::copy_n(p.directionOuter, 4, out.pointDirectionOuter[i]);
    std::copy_n(p.photometry, 4, out.pointPhotometry[i]);
}

int SetLighting(LuxForgeDevice* device, const LuxForgeLighting* lighting) {
    if (!device || !device->frameOpen)
        return device ? Fail(device, "SetLighting outside a frame") : 0;
    if (!lighting)
        return Fail(device, "SetLighting needs lighting");
    if (device->lightBlocksUsed >= LuxForgeDevice::kMaxLightBlocks)
        return Fail(device, "Too many SetLighting calls in one frame for the Forge backend");
    const uint32_t block = device->lightBlocksUsed++;
    LuxLights out{};
    float dx = lighting->direction[0], dy = lighting->direction[1], dz = lighting->direction[2];
    const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (length > 0)
        dx /= length, dy /= length, dz /= length;
    device->sun = {dx,
                   dy,
                   dz,
                   lighting->color[0],
                   lighting->color[1],
                   lighting->color[2],
                   lighting->intensity};
    out.direction[0] = dx;
    out.direction[1] = dy;
    out.direction[2] = dz;
    std::copy_n(lighting->color, 3, out.colorIntensity);
    out.colorIntensity[3] = lighting->intensity;
    const uint32_t count =
        lighting->points ? (lighting->pointCount < 16 ? lighting->pointCount : 16) : 0;
    device->pointLighting.count = count;
    out.count[0] = count;
    std::copy_n(lighting->camera, 3, out.camera);
    out.camera[3] = lighting->pbr ? 1.0f : 0.0f;
    uint32_t shadowMask = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& p = lighting->points[i];
        device->pointLighting.lights[i] = p;
        if (p.castsShadow && p.radius > 0 && p.intensity > 0)
            shadowMask |= 1u << i;
        WritePointLight(out, i, p);
    }
    out.count[1] = shadowMask;
    auto* mapped =
        static_cast<uint8_t*>(device->lightBuffers[device->frameSlot]->pCpuMappedAddress);
    std::memcpy(mapped + static_cast<size_t>(block) * LuxForgeDevice::kLightStride, &out,
                sizeof(out));
    device->pointShadowMask = shadowMask;
    device->currentLight = block;
    return 1;
}

int DrawIndexed(LuxForgeDevice* device, uint32_t vertexBuffer, uint32_t indexBuffer,
                uint32_t indexCount, const float* viewProjection, const float* model,
                const float* albedo, uint32_t texture, float metallic, float roughness, int pbr) {
    if (!device || !device->frameOpen)
        return device ? Fail(device, "DrawIndexed outside a frame") : 0;
    if (!IsLiveBuffer(device, vertexBuffer) || !IsLiveBuffer(device, indexBuffer) ||
        device->buffers[vertexBuffer].type != LUX_FORGE_BUFFER_VERTEX ||
        device->buffers[indexBuffer].type != LUX_FORGE_BUFFER_INDEX)
        return Fail(device, "DrawIndexed needs a live vertex buffer and index buffer");
    const auto* ocean = device->buffers[vertexBuffer].ocean;
    if (ocean && !ocean->lastDispatchFrame)
        return Fail(device, "Ocean vertices have not been generated");
    if (indexCount == 0 || indexCount % 3 != 0 ||
        static_cast<uint64_t>(indexCount) * 4 > device->buffers[indexBuffer].size ||
        !viewProjection || !model || !albedo)
        return Fail(device, "DrawIndexed arguments are invalid");
    const uint32_t textureId = texture ? texture : device->whiteTexture;
    if (texture && !HasTexture(device, texture))
        return Fail(device, "DrawIndexed with an unknown or destroyed texture");
    if (device->buffers[vertexBuffer].skin)
        FlushSkinJobs(device);
    auto& frame = device->frames[device->frameSlot];
    if (frame.draws >= LuxForgeDevice::kMaxDraws)
        return Fail(device, "Too many draw calls in one frame for the Forge backend");
    float* constants =
        reinterpret_cast<float*>(static_cast<uint8_t*>(frame.uniforms->pCpuMappedAddress) +
                                 static_cast<size_t>(frame.draws) * LuxForgeDevice::kDrawStride);
    const float metal = std::isfinite(metallic) ? (metallic < 0   ? 0
                                                   : metallic > 1 ? 1
                                                                  : metallic)
                                                : 0.0f;
    const float rough = std::isfinite(roughness) ? (roughness < .045f ? .045f
                                                    : roughness > 1   ? 1
                                                                      : roughness)
                                                 : .5f;
    WriteDrawConstants(constants, viewProjection, model, albedo,
                       texture && device->textures[textureId].srgb ? 1.0f : 0.0f, metal, rough,
                       pbr ? 1.0f : 0.0f, device->textures[textureId].nearest);
    if (!device->passOpen)
        BindPass(device, false, nullptr);
    Cmd* cmd = device->element.pCmds[0];
    if (device->pipelineMesh != device->boundPipeline) {
        cmdBindPipeline(cmd, device->pipelineMesh);
        device->boundPipeline = device->pipelineMesh;
        ++device->frameStats.pipelineBinds;
    }
    if (textureId != device->boundTexture) {
        BindDescriptors(device, cmd, textureId, device->textureSet);
        device->boundTexture = textureId;
    }
    BindDescriptors(device, cmd, frame.draws, frame.drawSet);
    BindDescriptors(device, cmd,
                    device->frameSlot * LuxForgeDevice::kMaxLightBlocks + device->currentLight,
                    device->lightSet);
    Buffer* vertices = device->buffers[vertexBuffer].buffer;
    const uint32_t stride = LuxForgeDevice::kVertexStride;
    const uint64_t offset = 0;
    cmdBindVertexBuffer(cmd, 1, &vertices, &stride, &offset);
    cmdBindIndexBuffer(cmd, device->buffers[indexBuffer].buffer, INDEX_TYPE_UINT32, 0);
    cmdDrawIndexed(cmd, indexCount, 0, 0);
    const uint64_t thisFrame = device->frameNumber + 1;
    device->buffers[vertexBuffer].lastUsedFrame = thisFrame;
    device->buffers[indexBuffer].lastUsedFrame = thisFrame;
    ++frame.draws;
    ++device->frameStats.drawCalls;
    return 1;
}

int DeviceLost(const LuxForgeDevice*) {
    return ResetRequested() ? 1 : 0;
}

void Size(const LuxForgeDevice* device, uint32_t* width, uint32_t* height) {
    const bool ready = device && device->swapChain && device->depth;
    if (width)
        *width = ready ? device->width : 0;
    if (height)
        *height = ready ? device->height : 0;
}

void GetInfo(const LuxForgeDevice* device, LuxForgeInfo* info) {
    if (!info)
        return;
    std::memset(info, 0, sizeof(*info));
#ifdef LUX_FORGE_NVIDIA_DLSS
    info->dlss = g_NgxDlssAvailable;
#endif
    info->maxVSyncInterval = kMaxVSyncInterval;
#if defined(DIRECT3D12)
    std::snprintf(info->apiName, sizeof(info->apiName), "Direct3D 12");
#elif defined(METAL)
    std::snprintf(info->apiName, sizeof(info->apiName), "Metal");
#else
    std::snprintf(info->apiName, sizeof(info->apiName), "Vulkan");
#endif
    if (!device || !device->renderer)
        return;
    std::snprintf(info->deviceName, sizeof(info->deviceName), "%s",
                  device->renderer->pGpu->mGpuVendorPreset.mGpuName);
    info->framesInFlight = device->framesInFlight;
    info->validation = device->validation ? 1 : 0;
    info->gpuTimestamps = device->timingQueries ? 1 : 0;
    info->rayTracing = device->rayTracing != nullptr;
    // Desktop Metal and D3D12 both guarantee 16384-wide 2D textures. Vulkan exposes its
    // native limit directly; the public texture API supports at most 16384 on every backend.
    info->maxTextureSize = 16384;
#if defined(VULKAN)
    const auto& properties = device->renderer->pGpu->mVk.mGpuProperties.properties;
    info->apiVersion = properties.apiVersion;
    info->driverVersion = properties.driverVersion;
    info->maxTextureSize = std::min(info->maxTextureSize, properties.limits.maxImageDimension2D);
#elif defined(DIRECT3D12)
    info->apiVersion = static_cast<uint32_t>(device->renderer->pGpu->mFeatureLevel);
    info->maxTextureSize =
        std::min(info->maxTextureSize, uint32_t(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION));
#endif
}

const char* LastError(const LuxForgeDevice* device) {
    return device ? device->lastError.c_str() : "";
}

// ---------------------------------------------------------------------------------------------
// HDR scene renderer: port of Engine/Renderer/Vulkan/VulkanScene3D.cpp. Each renderScene call
// draws the shadow map, then sky and lit meshes into an RGBA16F target, then tone maps that
// target onto the swap chain.

constexpr TinyImageFormat kHdrFormat = TinyImageFormat_R16G16B16A16_SFLOAT;
constexpr TinyImageFormat kDepthFormat = TinyImageFormat_D32_SFLOAT;

void Transition(Cmd* cmd, LuxForgeDevice::SceneTarget& target, ResourceState state) {
    if (target.state == state)
        return;
    RenderTargetBarrier barrier = {target.target, target.state, state};
    cmdResourceBarrier(cmd, 0, nullptr, 0, nullptr, 1, &barrier);
    target.state = state;
}

// The target is released once every frame up to its last use has finished.
void RetireTarget(LuxForgeDevice* device, LuxForgeDevice::SceneTarget& target) {
    if (!target.target)
        return;
    device->pendingTargets.push_back({target.lastUsedFrame, target.target, target.bytes});
    target = {};
}

bool AddSceneTarget(LuxForgeDevice* device, LuxForgeDevice::SceneTarget& target, uint32_t width,
                    uint32_t height, TinyImageFormat format, uint32_t bytesPerPixel,
                    const char* name, bool unorderedAccess = false) {
    const bool depth = TinyImageFormat_HasDepth(format);
    RenderTargetDesc desc = {};
    desc.mWidth = width;
    desc.mHeight = height;
    desc.mDepth = 1;
    desc.mArraySize = 1;
    desc.mMipLevels = 1;
    desc.mSampleCount = SAMPLE_COUNT_1;
    desc.mFormat = format;
    desc.mFlags = TEXTURE_CREATION_FLAG_FORCE_2D; // a height of 1 would otherwise make a 1D texture
    desc.mStartState = depth ? RESOURCE_STATE_DEPTH_WRITE : RESOURCE_STATE_RENDER_TARGET;
    if (depth)
        desc.mClearValue.depth = 1.0f, desc.mClearValue.stencil = 0;
    desc.mDescriptors = unorderedAccess ? DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE
                                        : DESCRIPTOR_TYPE_TEXTURE;
    desc.pName = name;
    addRenderTarget(device->renderer, &desc, &target.target);
    if (!target.target)
        return false;
    target.state = desc.mStartState;
    target.lastUsedFrame = 0;
    target.bytes = static_cast<uint64_t>(width) * height * bytesPerPixel;
    device->sceneBytes += target.bytes;
    return true;
}

void RetirePostTargets(LuxForgeDevice* device) {
    auto& post = device->post;
    for (auto& level : post.pyramid)
        RetireTarget(device, level);
    for (auto& level : post.upsample)
        RetireTarget(device, level);
    RetireTarget(device, post.fogColor);
    for (auto& history : post.exposure) {
        for (auto& target : history.values)
            RetireTarget(device, target);
        history = LuxForgeDevice::PostState::Exposure{};
    }
    post.frame = 0;
}

void ShutdownPost(LuxForgeDevice* device) {
    auto& post = device->post;
    RetirePostTargets(device);
    if (post.meterPipeline)
        removePipeline(device->renderer, post.meterPipeline);
    if (post.meterShader)
        removeShader(device->renderer, post.meterShader);
    if (post.meterSet)
        removeDescriptorSet(device->renderer, post.meterSet);
    if (post.histogram)
        removeResource(post.histogram);
    if (post.set)
        removeDescriptorSet(device->renderer, post.set);
    for (auto* pipeline : post.pipelines)
        if (pipeline)
            removePipeline(device->renderer, pipeline);
    for (auto* shader : post.shaders)
        if (shader)
            removeShader(device->renderer, shader);
    if (post.constants)
        removeResource(post.constants);
    post = LuxForgeDevice::PostState{};
}

void RetireRayTemporal(LuxForgeDevice* device, LuxForgeDevice::RayTemporalState& temporal) {
    for (unsigned i = 0; i < 2; ++i) {
        RetireTarget(device, temporal.lighting[i]);
        RetireTarget(device, temporal.guide[i]);
    }
    temporal.frame = 0;
    temporal.index = 0;
}

void RetireWaterTargets(LuxForgeDevice* device) {
    RetireTarget(device, device->waterHdr);
    RetireTarget(device, device->waterDepth);
    RetireRayTemporal(device, device->waterTemporal);
}

void RetireTemporal(LuxForgeDevice* device) {
    RetireRayTemporal(device, device->diffuseTemporal);
    auto& temporal = device->temporal;
    for (unsigned i = 0; i < 2; ++i) {
        RetireTarget(device, temporal.color[i]);
        RetireTarget(device, temporal.depth[i]);
    }
    RetireTarget(device, temporal.motion);
    RetireTarget(device, temporal.blurred);
    RetireTarget(device, temporal.tiles);
    RetireTarget(device, temporal.neighbors);
    RetireTarget(device, temporal.overlay);
    temporal.taaFrame = 0;
    temporal.previousObjects.clear();
    temporal.frame = 0;
}

void ReleaseEnvironment(LuxForgeDevice* device, uint32_t id) {
    auto& slot = device->environments[id];
    for (Texture* map : slot.maps)
        if (map)
            removeResource(map);
    device->sceneBytes -= slot.bytes;
    slot = {};
    device->freeEnvironmentIds.push_back(id);
}

void CollectSceneGarbage(LuxForgeDevice* device, bool everything) {
    size_t kept = 0;
    for (const auto& pending : device->pendingTargets) {
        if (everything || pending.frame <= device->completedFrames) {
            removeRenderTarget(device->renderer, pending.target);
            device->sceneBytes -= pending.bytes;
        } else
            device->pendingTargets[kept++] = pending;
    }
    device->pendingTargets.resize(kept);
    kept = 0;
    for (const auto& pending : device->pendingEnvironments) {
        if (everything || pending.frame <= device->completedFrames)
            ReleaseEnvironment(device, pending.id);
        else
            device->pendingEnvironments[kept++] = pending;
    }
    device->pendingEnvironments.resize(kept);
}

// Start of a frame: release targets the scene no longer needs. The shadow map goes as soon as a
// frame rendered the scene with shadows off (issue #36: turning shadows off must free it).
void BeginSceneFrame(LuxForgeDevice* device) {
    device->scenePasses = 0;
    const uint64_t last = device->frameNumber; // last submitted frame
#if defined(DIRECT3D12)
    const auto slot = device->frameSlot;
    device->sceneSet = device->raySceneSet = nullptr;
    for (auto& page : device->scenePages[slot])
        if (page.set && last >= page.lastUse + LuxForgeDevice::kSceneIdleFrames) {
            removeDescriptorSet(device->renderer, page.set);
            page = {};
        }
    for (uint32_t i = 0; i < LuxForgeDevice::kMaterialBanks; ++i) {
        auto& bank = device->materialSets[slot][i];
        if (bank && last >= device->materialLastUse[slot][i] + LuxForgeDevice::kSceneIdleFrames) {
            removeDescriptorSet(device->renderer, bank);
            bank = nullptr;
        }
    }
#endif
    if (device->post.frame && last - device->post.frame >= LuxForgeDevice::kSceneIdleFrames)
        RetirePostTargets(device);
    if (device->screen.color.target &&
        last - device->screen.color.lastUsedFrame >= LuxForgeDevice::kSceneIdleFrames)
        RetireScreen(device);
    if (device->diffuseTemporal.lighting[0].target && last >= device->diffuseTemporal.frame &&
        last - device->diffuseTemporal.frame >= LuxForgeDevice::kSceneIdleFrames)
        RetireRayTemporal(device, device->diffuseTemporal);
    if (device->temporal.motion.target && last >= device->temporal.frame &&
        last - device->temporal.frame >= LuxForgeDevice::kSceneIdleFrames)
        RetireTemporal(device);
    if (device->shadow.target && device->shadow.lastUsedFrame < last &&
        (device->lastShadowlessFrame == last ||
         last - device->shadow.lastUsedFrame >= LuxForgeDevice::kSceneIdleFrames)) {
        device->shadowPageCacheValid = false;
        RetireTarget(device, device->shadow);
    }
    if (device->waterHdr.target &&
        last - device->waterHdr.lastUsedFrame >= LuxForgeDevice::kSceneIdleFrames)
        RetireWaterTargets(device);
    else if (device->waterTemporal.lighting[0].target && last >= device->waterTemporal.frame &&
             last - device->waterTemporal.frame >= LuxForgeDevice::kSceneIdleFrames)
        RetireRayTemporal(device, device->waterTemporal);
    if (device->hdr.target &&
        last - device->hdr.lastUsedFrame >= LuxForgeDevice::kSceneIdleFrames) {
        RetireTarget(device, device->hdr);
        RetireTarget(device, device->sceneDepth);
    }
}

void MeshVertexLayout(VertexLayout& layout) {
    layout = {};
    layout.mBindingCount = 1;
    layout.mBindings[0].mStride = LuxForgeDevice::kVertexStride;
    layout.mAttribCount = 5;
    const ShaderSemantic semantics[5] = {SEMANTIC_POSITION, SEMANTIC_COLOR, SEMANTIC_TEXCOORD0,
                                         SEMANTIC_NORMAL, SEMANTIC_TEXCOORD1};
    const TinyImageFormat formats[5] = {
        TinyImageFormat_R32G32B32_SFLOAT, TinyImageFormat_R32G32B32A32_SFLOAT,
        TinyImageFormat_R32G32_SFLOAT, TinyImageFormat_R32G32B32_SFLOAT,
        TinyImageFormat_R32G32B32A32_SFLOAT};
    const uint32_t offsets[5] = {offsetof(LuxForgeVertex, position),
                                 offsetof(LuxForgeVertex, color), offsetof(LuxForgeVertex, uv),
                                 offsetof(LuxForgeVertex, normal),
                                 offsetof(LuxForgeVertex, uvBounds)};
    for (uint32_t i = 0; i < layout.mAttribCount; ++i) {
        layout.mAttribs[i].mSemantic = semantics[i];
        layout.mAttribs[i].mFormat = formats[i];
        layout.mAttribs[i].mBinding = 0;
        layout.mAttribs[i].mLocation = i;
        layout.mAttribs[i].mOffset = offsets[i];
    }
}

Shader* LoadShader(LuxForgeDevice* device, const char* vertex, const char* fragment) {
    ShaderLoadDesc load = {};
    load.mVert.pFileName = vertex;
    load.mFrag.pFileName = fragment;
    Shader* shader = nullptr;
    addShader(device->renderer, &load, &shader);
    return shader;
}

void ShutdownSkyCache(LuxForgeDevice* device);

#include "LuxScreenLighting.inl"

BlendStateDesc SceneBlendState() {
    BlendStateDesc blend = {};
    blend.mSrcFactors[0] = BC_SRC_ALPHA;
    blend.mDstFactors[0] = BC_ONE_MINUS_SRC_ALPHA;
    blend.mBlendModes[0] = BM_ADD;
    blend.mSrcAlphaFactors[0] = BC_ONE;
    blend.mDstAlphaFactors[0] = BC_ONE_MINUS_SRC_ALPHA;
    blend.mBlendAlphaModes[0] = BM_ADD;
    blend.mColorWriteMasks[0] = COLOR_MASK_ALL;
    blend.mRenderTargetMask = BLEND_STATE_TARGET_0;
    return blend;
}

#include "LuxScenePipelineCache.inl"

template <size_t N>
bool CreateMaterialPipelines(LuxForgeDevice* device, PipelineDesc desc, Shader* shader,
                             Pipeline* (&pipelines)[N], [[maybe_unused]] const char* family,
                             uint32_t targetCount = 1, uint32_t variants = UINT32_MAX) {
    static_assert(N <= 32 && N % 4 == 0);
    uint32_t missing = 0;
    for (size_t variant = 0; variant < N; ++variant) {
        const uint32_t bit = 1u << variant;
        if ((variants & bit) && !pipelines[variant])
            missing |= bit;
    }
    if (!missing)
        return true;

#if defined(DIRECT3D12) && !defined(DISABLE_PIPELINE_LIBRARY)
    ScenePipelineCache cache(device->renderer, family, kHdrFormat);
    desc.pCache = cache.Get();
    constexpr std::array names{"LuxCachedMaterial0", "LuxCachedMaterial1", "LuxCachedMaterial2",
                               "LuxCachedMaterial3", "LuxCachedMaterial4", "LuxCachedMaterial5",
                               "LuxCachedMaterial6", "LuxCachedMaterial7"};
    static_assert(N <= names.size());
#endif
    VertexLayout layout;
    MeshVertexLayout(layout);
    DepthStateDesc depth = {};
    depth.mDepthTest = true;
    depth.mDepthFunc = CMP_LEQUAL;
    RasterizerStateDesc raster = {};
    BlendStateDesc blend = SceneBlendState();
    TinyImageFormat formats[] = {kHdrFormat, kHdrFormat, kHdrFormat};
    auto& graphics = desc.mGraphicsDesc;
    graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;
    graphics.mSampleCount = SAMPLE_COUNT_1;
    graphics.mDepthStencilFormat = kDepthFormat;
    graphics.mRenderTargetCount = targetCount;
    graphics.pColorFormats = formats;
    graphics.pShaderProgram = shader;
    graphics.pVertexLayout = &layout;
    graphics.pRasterizerState = &raster;
    graphics.pDepthState = &depth;
    for (uint32_t mode = 0; mode < N / 4; ++mode) {
        depth.mDepthWrite = mode == 0;
        graphics.pBlendState = mode == 0 ? nullptr : &blend;
        for (uint32_t sided = 0; sided < 2; ++sided) {
            raster.mCullMode = sided ? CULL_MODE_NONE : CULL_MODE_BACK;
            for (uint32_t mirrored = 0; mirrored < 2; ++mirrored) {
                raster.mFrontFace = mirrored ? FRONT_FACE_CW : FRONT_FACE_CCW;
                const uint32_t variant = (mode * 2 + sided) * 2 + mirrored;
                if (!(missing & (1u << variant)))
                    continue;
#if defined(DIRECT3D12) && !defined(DISABLE_PIPELINE_LIBRARY)
                desc.pName = names[variant];
#endif
                addPipeline(device->renderer, &desc, &pipelines[variant]);
                if (!pipelines[variant])
                    return false;
#if defined(LUX_FORGE_TESTING) && defined(DIRECT3D12)
                if (targetCount == 1)
                    ++g_SingleTargetPipelines;
#endif
            }
        }
    }
#if defined(DIRECT3D12) && !defined(DISABLE_PIPELINE_LIBRARY)
    cache.Save();
#endif
    return true;
}

#if defined(VULKAN) || defined(DIRECT3D12)
bool InitRayScene(LuxForgeDevice* device) {
    if (!device->raySceneInitAttempted) {
        device->raySceneInitAttempted = true;
        device->shaderRayScene = LoadShader(device, "luxscene.vert", "luxscene_rt.frag");
        if (!device->shaderRayScene)
            return false;
#if defined(DIRECT3D12)
        device->raySceneSet = device->sceneSet;
#else
        const auto entries = device->framesInFlight * LuxForgeDevice::kMaxScenePasses *
                             LuxForgeDevice::kSceneDescriptors;
        const DescriptorSetDesc setDesc = SRT_SET_DESC(LuxRaySceneSrt, Persistent, entries, 0);
        addDescriptorSet(device->renderer, &setDesc, &device->raySceneSet);
#endif
    }
    return device->raySceneSet != nullptr;
}

struct RayMaterialVariants {
    uint32_t general = 0;
    uint32_t matteBlend = 0;
};

bool CreateRayMaterialPipelines(LuxForgeDevice* device, RayMaterialVariants variants) {
    if (!variants.general && !variants.matteBlend)
        return true;
    PipelineDesc desc = {};
    desc.mType = PIPELINE_TYPE_GRAPHICS;
    PIPELINE_LAYOUT_DESC(
        desc, SRT_LAYOUT_DESC(LuxRaySceneSrt, Persistent), SRT_LAYOUT_DESC(LuxSceneSrt, PerFrame),
        SRT_LAYOUT_DESC(LuxSceneSrt, PerBatch), SRT_LAYOUT_DESC(LuxSceneSrt, PerDraw));
#if defined(DIRECT3D12)
    if (variants.matteBlend &&
        (!device->shaderRayMatteBlend ||
         !CreateMaterialPipelines(device, desc, device->shaderRayMatteBlend,
                                  device->rayMatteBlendPipelines, "scene-ray-matte-blend", 1,
                                  variants.matteBlend)))
        variants.general |= variants.matteBlend;
#endif
    return !variants.general ||
           CreateMaterialPipelines(device, desc, device->shaderRayScene,
                                   device->rayMaterialPipelines, "scene-ray", 1, variants.general);
}

bool PrepareRayTemporal(LuxForgeDevice* device, LuxForgeDevice::RayTemporalState& temporal,
                        uint32_t variants, const char* shader, const char* family) {
#if defined(LUX_FORGE_TESTING) && defined(DIRECT3D12)
    if (&temporal == &device->waterTemporal && g_FailWaterHistory.exchange(false))
        return false;
#endif
    if (!temporal.attempted) {
        temporal.attempted = true;
        temporal.shader = LoadShader(device, "luxscene.vert", shader);
    }
    if (!temporal.shader || temporal.pipelineFailed)
        return false;
    PipelineDesc desc = {};
    desc.mType = PIPELINE_TYPE_GRAPHICS;
    PIPELINE_LAYOUT_DESC(
        desc, SRT_LAYOUT_DESC(LuxRaySceneSrt, Persistent), SRT_LAYOUT_DESC(LuxSceneSrt, PerFrame),
        SRT_LAYOUT_DESC(LuxSceneSrt, PerBatch), SRT_LAYOUT_DESC(LuxSceneSrt, PerDraw));
    if (!CreateMaterialPipelines(device, desc, temporal.shader, temporal.pipelines, family, 3,
                                 variants)) {
        temporal.pipelineFailed = true;
        return false;
    }
    if (temporal.lighting[0].target)
        return true;
    for (unsigned i = 0; i < 2; ++i) {
        if (!AddSceneTarget(device, temporal.lighting[i], device->width, device->height, kHdrFormat,
                            8, "LuxForge ray lighting history") ||
            !AddSceneTarget(device, temporal.guide[i], device->width, device->height, kHdrFormat, 8,
                            "LuxForge ray surface guide")) {
            RetireRayTemporal(device, temporal);
            return false;
        }
    }
    return true;
}
#endif

// Shaders, pipelines, descriptor set and constant buffers; created on first use. A failure is
// remembered so later frames fail fast (the engine then falls back to the plain mesh path).
bool InitScene(LuxForgeDevice* device) {
    if (device->pipelineTone)
        return true;
    if (device->sceneInitAttempted)
        return Fail(device, device->sceneInitError.c_str());
    device->sceneInitAttempted = true;
    const auto failed = [device](const char* reason) {
        device->sceneInitError = reason;
        return Fail(device, reason);
    };
    device->shaderScene = LoadShader(device, "luxscene.vert", "luxscene.frag");
    device->shaderShadow = LoadShader(device, "luxshadow.vert", "luxshadow.frag");
    device->shaderOpaqueShadow = LoadShader(device, "luxshadow.vert", nullptr);
    device->shadowClearShader = LoadShader(device, "luxfullscreen.vert", nullptr);
    device->shaderSky = LoadShader(device, "luxfullscreen.vert", "luxsky.frag");
    device->shaderTone = LoadShader(device, "luxfullscreen.vert", "luxtone.frag");
    device->shaderOpaqueCopy = LoadShader(device, "luxfullscreen.vert", "luxopaquecopy.frag");
    if (!device->shaderScene || !device->shaderShadow || !device->shaderOpaqueShadow ||
        !device->shadowClearShader || !device->shaderSky || !device->shaderTone ||
        !device->shaderOpaqueCopy)
        return failed("LuxForge HDR scene shader files are missing next to the renderer library");

#if !defined(DIRECT3D12)
    const uint32_t entries = device->framesInFlight * LuxForgeDevice::kMaxScenePasses *
                             LuxForgeDevice::kSceneDescriptors;
    const DescriptorSetDesc setDesc = SRT_SET_DESC(LuxSceneSrt, Persistent, entries, 0);
    addDescriptorSet(device->renderer, &setDesc, &device->sceneSet);
    if (!device->sceneSet)
        return failed("Scene descriptor set could not be created");
#endif
    for (uint32_t sampling = 0; sampling < 4; ++sampling) {
        SamplerDesc sampler = {};
        sampler.mMinFilter = FILTER_LINEAR;
        sampler.mMagFilter = FILTER_LINEAR;
        sampler.mMipMapMode = MIPMAP_MODE_LINEAR;
        sampler.mAddressU = sampler.mAddressV = sampler.mAddressW =
            (sampling & 1) ? ADDRESS_MODE_REPEAT : ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.mMaxAnisotropy = (sampling & 2) ? 16.f : 0.f;
#if defined(VULKAN)
        const auto* gpu = device->renderer->pGpu;
        sampler.mMaxAnisotropy =
            gpu->mSamplerAnisotropySupported
                ? std::min(sampler.mMaxAnisotropy,
                           gpu->mVk.mGpuProperties.properties.limits.maxSamplerAnisotropy)
                : 0.f;
#endif
        device->materialAnisotropy = std::max(device->materialAnisotropy, sampler.mMaxAnisotropy);
        addSampler(device->renderer, &sampler, &device->materialSamplers[sampling]);
        if (!device->materialSamplers[sampling])
            return failed("Material sampler could not be created");
    }
    for (uint32_t frame = 0; frame < device->framesInFlight; ++frame) {
#if !defined(DIRECT3D12)
        DescriptorSetDesc materialDesc =
            SRT_SET_DESC(LuxSceneSrt, PerBatch, LuxForgeDevice::kMaterialBankSize, 0);
        for (auto& bank : device->materialSets[frame]) {
            addDescriptorSet(device->renderer, &materialDesc, &bank);
            if (!bank)
                return failed("Material descriptors could not be created");
        }
#endif
        BufferLoadDesc load = {};
        load.ppBuffer = &device->sceneUniforms[frame];
        load.mDesc.mSize = static_cast<uint64_t>(LuxForgeDevice::kMaxScenePasses) *
                           LuxForgeDevice::kSceneStride * kSceneUniformBanks;
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
        load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
        load.mDesc.mDescriptors = UniformBufferDescriptor; // per-pass CBVs below
        load.mDesc.pName = "LuxForge scene constants";
        addResource(&load, nullptr);
        waitForAllResourceLoads();
        Buffer* uniforms = device->sceneUniforms[frame];
        if (!uniforms || !uniforms->pCpuMappedAddress)
            return failed("Scene constant buffer could not be created");
#if !defined(DIRECT3D12)
        for (uint32_t pass = 0; pass < LuxForgeDevice::kMaxScenePasses; ++pass) {
            DescriptorDataRange range = {pass * LuxForgeDevice::kSceneStride,
                                         LuxForgeDevice::kSceneStride, 0};
            DescriptorData param = {};
            param.mIndex = SRT_RES_IDX(LuxSceneSrt, Persistent, gScene);
            param.ppBuffers = &uniforms;
            param.pRanges = &range;
            const uint32_t entry = (frame * LuxForgeDevice::kMaxScenePasses + pass) *
                                   LuxForgeDevice::kSceneDescriptors;
            for (uint32_t index = 0; index < LuxForgeDevice::kSceneDescriptors; ++index)
                updateDescriptorSet(device->renderer, entry + index, device->sceneSet, 1, &param);
        }
#endif
    }

    VertexLayout layout;
    MeshVertexLayout(layout);
    DepthStateDesc noDepth = {};
    DepthStateDesc depthTest = {};
    depthTest.mDepthTest = true;
    depthTest.mDepthWrite = true;
    depthTest.mDepthFunc = CMP_LEQUAL;
    RasterizerStateDesc raster = {};
    raster.mCullMode = CULL_MODE_NONE;
    TinyImageFormat hdrFormat = kHdrFormat;
    TinyImageFormat swapFormat =
        static_cast<TinyImageFormat>(device->swapChain->ppRenderTargets[0]->mFormat);

    PipelineDesc desc = {};
    desc.mType = PIPELINE_TYPE_GRAPHICS;
    PIPELINE_LAYOUT_DESC(
        desc, SRT_LAYOUT_DESC(LuxSceneSrt, Persistent), SRT_LAYOUT_DESC(LuxSceneSrt, PerFrame),
        SRT_LAYOUT_DESC(LuxSceneSrt, PerBatch), SRT_LAYOUT_DESC(LuxSceneSrt, PerDraw));
    GraphicsPipelineDesc& graphics = desc.mGraphicsDesc;
    graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;
    graphics.mSampleCount = SAMPLE_COUNT_1;
    graphics.mDepthStencilFormat = kDepthFormat;
    graphics.pRasterizerState = &raster;
    graphics.pBlendState = nullptr;

    graphics.mRenderTargetCount = 1;
    graphics.pColorFormats = &hdrFormat;
    raster.mFrontFace = FRONT_FACE_CCW;
    BlendStateDesc materialBlend = SceneBlendState();

    graphics.pShaderProgram = device->shaderSky;
    graphics.pVertexLayout = nullptr;
    graphics.pDepthState = &noDepth;
    addPipeline(device->renderer, &desc, &device->pipelineSky);

    graphics.mRenderTargetCount = 0;
    graphics.pColorFormats = nullptr;
    graphics.pShaderProgram = device->shaderShadow;
    graphics.pVertexLayout = &layout;
    graphics.pDepthState = &depthTest;
    addPipeline(device->renderer, &desc, &device->pipelineShadow);
    graphics.pShaderProgram = device->shaderOpaqueShadow;
    addPipeline(device->renderer, &desc, &device->pipelineOpaqueShadow);

    DepthStateDesc copyDepth = depthTest;
    copyDepth.mDepthFunc = CMP_ALWAYS;
    graphics.pVertexLayout = nullptr;
    graphics.pDepthState = &copyDepth;
    graphics.pShaderProgram = device->shadowClearShader;
    addPipeline(device->renderer, &desc, &device->shadowClearPipeline);
    graphics.mRenderTargetCount = 1;
    graphics.pColorFormats = &hdrFormat;
    graphics.pShaderProgram = device->shaderOpaqueCopy;
    graphics.pVertexLayout = nullptr;
    graphics.pDepthState = &copyDepth;
    addPipeline(device->renderer, &desc, &device->pipelineOpaqueCopy);

    graphics.pColorFormats = &swapFormat;
    graphics.pBlendState = &materialBlend;
    graphics.pShaderProgram = device->shaderTone;
    graphics.pVertexLayout = nullptr;
    graphics.pDepthState = &noDepth;
    addPipeline(device->renderer, &desc, &device->pipelineTone);
    if (!device->pipelineSky || !device->pipelineShadow || !device->pipelineOpaqueShadow ||
        !device->shadowClearPipeline || !device->pipelineTone || !device->pipelineOpaqueCopy) {
        // pipelineTone doubles as "initialised": make sure it is unset after a partial failure.
        if (device->pipelineTone)
            removePipeline(device->renderer, device->pipelineTone);
        device->pipelineTone = nullptr;
        return failed("Scene pipelines could not be created");
    }
    for (uint32_t id = 255; id >= 1; --id)
        device->freeEnvironmentIds.push_back(id);
    return true;
}

void ShutdownScene(LuxForgeDevice* device) {
#ifdef LUX_FORGE_NVIDIA_DLSS
    ShutdownDlss(device);
#endif
    ShutdownSkyCache(device);
    ShutdownScreen(device);
    ShutdownPost(device);
    auto& temporal = device->temporal;
    RetireTemporal(device);
    if (temporal.set)
        removeDescriptorSet(device->renderer, temporal.set);
    for (auto* pipeline : {temporal.pipeline, temporal.compositePipeline, temporal.motionPipeline,
                           temporal.blurPipeline, temporal.tilePipeline, temporal.neighborPipeline})
        if (pipeline)
            removePipeline(device->renderer, pipeline);
    for (auto* shader : {temporal.shader, temporal.compositeShader, temporal.motionShader,
                         temporal.blurShader, temporal.tileShader, temporal.neighborShader})
        if (shader)
            removeShader(device->renderer, shader);
    if (temporal.constants)
        removeResource(temporal.constants);
    temporal = {};
    ShutdownFog(device);
    ShutdownRadianceCascades(device);
    ShutdownRestir(device);
    if (device->raySceneSet && device->raySceneSet != device->sceneSet)
        removeDescriptorSet(device->renderer, device->raySceneSet);
    for (auto* pipeline : device->rayMaterialPipelines)
        if (pipeline)
            removePipeline(device->renderer, pipeline);
    if (device->shaderRayScene)
        removeShader(device->renderer, device->shaderRayScene);
#if defined(DIRECT3D12)
    for (auto* pipeline : device->rayMatteBlendPipelines)
        if (pipeline)
            removePipeline(device->renderer, pipeline);
    if (device->shaderRayMatteBlend)
        removeShader(device->renderer, device->shaderRayMatteBlend);
#endif
    const auto releaseRayTemporal = [&](LuxForgeDevice::RayTemporalState& state) {
        for (auto* pipeline : state.pipelines)
            if (pipeline)
                removePipeline(device->renderer, pipeline);
        if (state.shader)
            removeShader(device->renderer, state.shader);
        state = {};
    };
    releaseRayTemporal(device->waterTemporal);
    releaseRayTemporal(device->diffuseTemporal);
    for (auto& frame : device->materialSets)
        for (auto*& bank : frame) {
            if (bank)
                removeDescriptorSet(device->renderer, bank);
            bank = nullptr;
        }
    for (auto*& sampler : device->materialSamplers) {
        if (sampler)
            removeSampler(device->renderer, sampler);
        sampler = nullptr;
    }
    for (size_t id = 1; id < device->environments.size(); ++id)
        if (device->environments[id].maps[0] || device->environments[id].maps[3])
            ReleaseEnvironment(device, static_cast<uint32_t>(id));
    device->pendingEnvironments.clear();
    RetireWaterTargets(device);
    RetireTarget(device, device->hdr);
    RetireTarget(device, device->sceneDepth);
    RetireTarget(device, device->shadow);
    for (const auto& pending : device->pendingTargets) {
        removeRenderTarget(device->renderer, pending.target);
        device->sceneBytes -= pending.bytes;
    }
    device->pendingTargets.clear();
    for (Buffer*& uniforms : device->sceneUniforms)
        if (uniforms) {
            removeResource(uniforms);
            uniforms = nullptr;
        }
#if defined(DIRECT3D12)
    for (auto& slot : device->scenePages)
        for (auto& page : slot) {
            if (page.set)
                removeDescriptorSet(device->renderer, page.set);
            page = {};
        }
#else
    if (device->sceneSet)
        removeDescriptorSet(device->renderer, device->sceneSet);
#endif
    device->sceneSet = nullptr;
    device->raySceneSet = nullptr;
    for (Pipeline*& pipeline : device->materialPipelines) {
        if (pipeline)
            removePipeline(device->renderer, pipeline);
        pipeline = nullptr;
    }
    for (Pipeline*& pipeline : device->screenDepthPipelines) {
        if (pipeline)
            removePipeline(device->renderer, pipeline);
        pipeline = nullptr;
    }
    for (Pipeline** pipeline :
         {&device->shadowClearPipeline, &device->pipelineShadow, &device->pipelineOpaqueShadow,
          &device->pipelineSky, &device->pipelineTone, &device->pipelineOpaqueCopy})
        if (*pipeline) {
            removePipeline(device->renderer, *pipeline);
            *pipeline = nullptr;
        }
    for (Shader** shader :
         {&device->shadowClearShader, &device->shaderScene, &device->shaderScreenDepth,
          &device->shaderShadow, &device->shaderOpaqueShadow, &device->shaderSky,
          &device->shaderTone, &device->shaderOpaqueCopy})
        if (*shader) {
            removeShader(device->renderer, *shader);
            *shader = nullptr;
        }
}

bool IsLiveEnvironment(const LuxForgeDevice* device, uint32_t id) {
    return device && id > 0 && id < device->environments.size() &&
           device->environments[id].maps[0] && !device->environments[id].pendingDelete;
}

Texture* UploadEnvironmentImage(LuxForgeDevice* device, const LuxForgeEnvironmentImage& image,
                                uint64_t& bytes, const ResourceUpload& upload) {
    TextureDesc desc = {};
    desc.mWidth = image.size;
    desc.mHeight = image.size;
    desc.mDepth = 1;
    desc.mArraySize = image.layers;
    desc.mMipLevels = image.levels;
    desc.mSampleCount = SAMPLE_COUNT_1;
    desc.mFormat = TinyImageFormat_R32G32B32A32_SFLOAT;
    desc.mStartState = RESOURCE_STATE_SHADER_RESOURCE;
    desc.mDescriptors = image.layers == 6 ? DESCRIPTOR_TYPE_TEXTURE_CUBE : DESCRIPTOR_TYPE_TEXTURE;
    // Without this a 1-texel-high image becomes a 1D texture (and samples as zero in 2D shaders).
    desc.mFlags = TEXTURE_CREATION_FLAG_FORCE_2D;
    desc.pName = "LuxForge environment";
    Texture* texture = nullptr;
    TextureLoadDesc load = {};
    load.pDesc = &desc;
    load.ppTexture = &texture;
    addResource(&load, nullptr);
    upload.WaitFor(waitForAllResourceLoads);
    if (!texture)
        return nullptr;
    TextureUpdateDesc update = {
        texture, 0, image.levels, 0, image.layers, RESOURCE_STATE_SHADER_RESOURCE};
    beginUpdateResource(&update);
    uint64_t source = 0; // in floats
    for (uint32_t level = 0; level < image.levels; ++level) {
        const uint32_t side = image.size >> level ? image.size >> level : 1;
        const size_t rowFloats = static_cast<size_t>(side) * 4;
        for (uint32_t layer = 0; layer < image.layers; ++layer) {
            TextureSubresourceUpdate sub = update.getSubresourceUpdateDesc(level, layer);
            for (uint32_t row = 0; row < sub.mRowCount && row < side; ++row)
                std::memcpy(sub.pMappedData + static_cast<size_t>(row) * sub.mDstRowStride,
                            image.pixels + source +
                                (static_cast<size_t>(layer) * side + row) * rowFloats,
                            rowFloats * sizeof(float));
        }
        source += static_cast<uint64_t>(side) * side * image.layers * 4;
    }
    endUpdateResource(&update);
    bytes += source * sizeof(float);
    return texture;
}

uint32_t CreateEnvironment(LuxForgeDevice* device, const LuxForgeEnvironmentImage* images) {
    if (!device || !device->renderer)
        return 0;
    if (!InitScene(device))
        return 0;
    if (!images) {
        device->lastError = "createEnvironment needs four images";
        return 0;
    }
    for (uint32_t i = 0; i < 4; ++i) {
        const auto& image = images[i];
        uint64_t floats = 0;
        bool valid = image.pixels && image.size >= 1 && image.size <= 4096 && image.levels >= 1 &&
                     image.levels <= 13 && (image.size >> (image.levels - 1)) >= 1 &&
                     image.layers == (i < 3 ? 6u : 1u);
        for (uint32_t level = 0; valid && level < image.levels; ++level) {
            const uint64_t side = image.size >> level;
            floats += side * side * image.layers * 4;
        }
        if (!valid || floats != image.floatCount) {
            device->lastError =
                "Environment image has an invalid size, level count, layer count or pixel count";
            return 0;
        }
    }
    if (device->freeEnvironmentIds.empty()) {
        device->lastError = "Too many live environments for the Forge backend";
        return 0;
    }
    const ResourceUpload upload(device);
    LuxForgeDevice::EnvironmentSlot slot;
    for (uint32_t i = 0; i < 4; ++i) {
        slot.maps[i] = UploadEnvironmentImage(device, images[i], slot.bytes, upload);
        if (!slot.maps[i]) {
            for (Texture* map : slot.maps)
                if (map)
                    removeResource(map);
            device->lastError = "Environment texture creation failed";
            return 0;
        }
    }
    upload.Flush(device);
    upload.AddBytes(slot.bytes);
    const uint32_t id = device->freeEnvironmentIds.back();
    device->freeEnvironmentIds.pop_back();
    if (id >= device->environments.size())
        device->environments.resize(id + 1);
    device->environments[id] = slot;
    device->sceneBytes += slot.bytes;
    return id;
}

void DestroyEnvironment(LuxForgeDevice* device, uint32_t id) {
    if (!IsLiveEnvironment(device, id))
        return;
    device->environments[id].pendingDelete = true;
    device->pendingEnvironments.push_back(
        {device->frameNumber + (device->frameOpen ? 1u : 0u), id});
    // Every scene renderer owns an environment, including its neutral fallback. Once the last
    // owner is gone, the shared scene targets have no future users. Retire them at their actual
    // last-use fences instead of keeping them for the normal idle-cache interval.
    const bool hasOwner = std::any_of(
        device->environments.begin(), device->environments.end(),
        [](const auto& environment) { return environment.maps[0] && !environment.pendingDelete; });
    if (!hasOwner) {
        RetireScreen(device);
        RetireTemporal(device);
        RetirePostTargets(device);
        RetireWaterTargets(device);
        RetireTarget(device, device->hdr);
        RetireTarget(device, device->sceneDepth);
        device->shadowPageCacheValid = false;
        RetireTarget(device, device->shadow);
    }
}

// Draw resources stay valid for the frame being recorded even after destroyBuffer/destroyTexture
// (their release waits for this frame), so only the slot contents are checked.
bool WaterDraw(const LuxForgeSceneDraw& draw) {
    return draw.water[3] > 1.0f;
}

bool SceneDrawUsable(const LuxForgeDevice* device, const LuxForgeSceneDraw& draw) {
    for (float value : draw.water)
        if (!std::isfinite(value) || value < 0.0f)
            return false;
    for (float value : draw.model)
        if (!std::isfinite(value))
            return false;
    for (float value : draw.emissive)
        if (!std::isfinite(value) || value < 0 || value > 65504)
            return false;
    for (float value : draw.albedo)
        if (!std::isfinite(value))
            return false;
    const auto buffer = [device](uint32_t id, int type) -> const LuxForgeDevice::BufferSlot* {
        if (id == 0 || id >= device->buffers.size() || !device->buffers[id].buffer ||
            device->buffers[id].type != type ||
            (device->buffers[id].ocean && !device->buffers[id].ocean->lastDispatchFrame) ||
            (device->buffers[id].skin && !device->buffers[id].skin->frame))
            return nullptr;
        return &device->buffers[id];
    };
    for (const auto texture :
         {draw.normalTexture, draw.metallicTexture, draw.roughnessTexture, draw.occlusionTexture,
          draw.terrainColor, draw.terrainNormal, draw.terrainRoughness, draw.emissiveTexture,
          draw.heightTexture, draw.terrainHeight})
        if (texture &&
            (texture > LuxForgeDevice::kMaxTextures || !device->textures[texture].texture))
            return false;
    for (uint32_t texture : draw.surfaceMaps)
        if (texture &&
            (texture > LuxForgeDevice::kMaxTextures || !device->textures[texture].texture))
            return false;
    if (draw.cullIndex > LuxForgeDevice::kMaxDraws)
        return false;
    if (!std::isfinite(draw.triplanarScale) || draw.triplanarScale < 0 ||
        draw.triplanarScale > 512 ||
        (draw.triplanarScale > 0 &&
         (draw.alphaMode != 0 || WaterDraw(draw) || draw.terrainColor || draw.parallaxDepth > 0)))
        return false;
    if (!std::isfinite(draw.parallaxDepth) || draw.parallaxDepth < 0 || draw.parallaxDepth > 1 ||
        !std::isfinite(draw.heightBlend) || draw.heightBlend < 0 || draw.heightBlend > 1)
        return false;
    constexpr uint32_t samplingMask =
        7u | LUX_FORGE_SAMPLING_UNLIT | LUX_FORGE_SAMPLING_TERRAIN_PALETTE |
        LUX_FORGE_NORMAL_VARIANCE | LUX_FORGE_LAYER_NORMAL_VARIANCE |
        LUX_FORGE_SAMPLING_WATER_SPECULAR_AA | LUX_FORGE_SAMPLING_SPECULAR_AA |
        LUX_FORGE_GPU_INSTANCING | LUX_FORGE_SAMPLING_GRAINS;
    if ((draw.sampling & ~samplingMask) != 0 || !std::isfinite(draw.normalScale) ||
        draw.normalScale < 0 || draw.normalScale > 16 || !std::isfinite(draw.occlusionStrength) ||
        draw.occlusionStrength < 0 || draw.occlusionStrength > 1)
        return false;
    const auto* index = buffer(draw.indexBuffer, LUX_FORGE_BUFFER_INDEX);
    return buffer(draw.vertexBuffer, LUX_FORGE_BUFFER_VERTEX) && index && draw.indexCount > 0 &&
           draw.indexCount % 3 == 0 && static_cast<uint64_t>(draw.indexCount) * 4 <= index->size &&
           (draw.texture == 0 || (draw.texture <= LuxForgeDevice::kMaxTextures &&
                                  device->textures[draw.texture].texture));
}

bool MirroredTransform(const float* m) {
    // The FBX importer corrects geometry-local reflections. Hierarchy/world reflections
    // remain part of the model matrix and reverse triangle winding once more.
    const double determinant = double(m[0]) * (double(m[5]) * m[10] - double(m[9]) * m[6]) -
                               double(m[4]) * (double(m[1]) * m[10] - double(m[9]) * m[2]) +
                               double(m[8]) * (double(m[1]) * m[6] - double(m[5]) * m[2]);
    return determinant < 0.0;
}

enum class SceneLayer : uint8_t { Opaque, Water, Blend, ShadowOnly };

struct SceneMesh {
    const LuxForgeSceneDraw* draw;
    SceneLayer layer;
    uint32_t skinStream = 0;
    const LuxForgeDevice::SkinBind* bind = nullptr;
#if defined(DIRECT3D12)
    bool matteBlend = false;
#endif
    float blendDistance = 0;
    uint32_t material = 0;
    uint32_t instances = 1;
    uint32_t indirect = UINT32_MAX;
    uint32_t shadowIndirect = UINT32_MAX;
};

struct SceneDrawList {
    std::vector<SceneMesh> meshes;
    size_t opaqueEnd = 0;
    size_t waterEnd = 0;
    size_t colorEnd = 0;
};

SceneDrawList CollectSceneDraws(const LuxForgeDevice* device, const LuxForgeScene& scene,
                                const LuxForgeSceneDraw* draws, uint32_t drawCount,
                                uint32_t budget) {
    SceneDrawList list;
    auto& visible = list.meshes;
    visible.reserve(drawCount);
    bool needsSorting = false;
    for (uint32_t i = 0; i < drawCount; ++i) {
        const auto& draw = draws[i];
        if (draw.alphaMode > 2 || !std::isfinite(draw.alphaCutoff) || draw.alphaCutoff < 0 ||
            draw.alphaCutoff > 1 || !SceneDrawUsable(device, draw))
            continue;
        const SceneLayer layer = draw.shadowOnly       ? SceneLayer::ShadowOnly
                                 : WaterDraw(draw)     ? SceneLayer::Water
                                 : draw.alphaMode == 2 ? SceneLayer::Blend
                                                       : SceneLayer::Opaque;
        SceneMesh mesh{&draw, layer};
        if (layer == SceneLayer::Blend) {
            for (unsigned axis = 0; axis < 3; ++axis) {
                const float delta = draw.model[12 + axis] - scene.camera[axis];
                mesh.blendDistance += delta * delta;
            }
        }
        needsSorting |= layer != SceneLayer::Opaque;
        visible.push_back(mesh);
    }
    if (needsSorting)
        std::stable_sort(
            visible.begin(), visible.end(), [](const SceneMesh& a, const SceneMesh& b) {
                if (a.layer != b.layer)
                    return a.layer < b.layer;
                return a.layer == SceneLayer::Blend && a.blendDistance > b.blendDistance;
            });
    if (visible.size() > budget)
        visible.resize(budget); // excess objects are skipped
    const auto firstLayer = [&visible](SceneLayer layer) {
        return static_cast<size_t>(std::lower_bound(visible.begin(), visible.end(), layer,
                                                    [](const SceneMesh& mesh, SceneLayer key) {
                                                        return mesh.layer < key;
                                                    }) -
                                   visible.begin());
    };
    list.opaqueEnd = firstLayer(SceneLayer::Water);
    list.waterEnd = firstLayer(SceneLayer::Blend);
    list.colorEnd = firstLayer(SceneLayer::ShadowOnly);
    return list;
}

void BindPipeline(LuxForgeDevice* device, Cmd* cmd, Pipeline* pipeline) {
    cmdBindPipeline(cmd, pipeline);
    ++device->frameStats.pipelineBinds;
}

uint32_t MaterialPipelineVariant(const LuxForgeSceneDraw& draw) {
    const uint32_t mode = draw.alphaMode == 2 && !WaterDraw(draw) ? 1 : 0;
    return (mode * 2 + (draw.doubleSided ? 1 : 0)) * 2 + (MirroredTransform(draw.model) ? 1 : 0);
}

#if defined(DIRECT3D12)
bool CanShadeMatteBlend(const LuxForgeScene& scene, const LuxDraw& material) {
    return !scene.postDebugView && !scene.temporalDebugView && material.colorOptions[1] == 0.f &&
           material.colorOptions[2] == 1.f && material.options[3] == 0.f &&
           material.lobes[0] == 0.f && material.specular[3] == 0.f && material.relief[2] == 0.f &&
           material.relief[3] == 0.f && material.projectionOptions[0] == 0.f &&
           material.surfaceWeather[0] == 0.f && material.surfaceWeather[1] == 0.f &&
           material.surfaceWeather[3] == 0.f && material.foliage[1] == 0.f &&
           material.foliage[2] == 0.f && material.foliage[3] == 0.f;
}

Shader* LoadMatteBlendShader(LuxForgeDevice* device) {
#if defined(LUX_FORGE_TESTING)
    if (g_FailMatteBlend.exchange(false))
        return nullptr;
#endif
    // The Forge asserts on a missing shader in debug builds. Older packages may lack this variant.
    constexpr char name[] = "luxscene_rt_matte_blend.frag";
    const std::string path = std::string("DIRECT3D12/") + name;
    FileStream stream{};
    if (!fsOpenStreamFromPath(RD_SHADER_BINARIES, path.c_str(), FM_READ, &stream))
        return nullptr;
    const bool present = fsGetStreamFileSize(&stream) > 0;
    fsCloseStream(&stream);
    return present ? LoadShader(device, "luxscene.vert", name) : nullptr;
}

RayMaterialVariants PrepareRayBlends(LuxForgeDevice* device, const SceneDrawList& list) {
    RayMaterialVariants variants;
    for (size_t i = list.waterEnd; i < list.colorEnd; ++i) {
        const auto& mesh = list.meshes[i];
        auto& mask = mesh.matteBlend ? variants.matteBlend : variants.general;
        mask |= 1u << MaterialPipelineVariant(*mesh.draw);
    }
    if (variants.matteBlend && !device->shaderRayMatteBlend &&
        device->frameNumber >= device->matteBlendRetryFrame) {
        device->shaderRayMatteBlend = LoadMatteBlendShader(device);
        if (!device->shaderRayMatteBlend) {
            if (!device->matteBlendRetryFrame)
                std::fprintf(stderr,
                             "[LuxForge] Matte blend shader unavailable, using general DXR\n");
            device->matteBlendRetryFrame = device->frameNumber + 60;
        }
    }
    return variants;
}
#endif

Pipeline* MaterialPipeline(LuxForgeDevice* device, const SceneMesh& mesh, bool rayTracing,
                           bool waterTemporal = false, Pipeline* const* variants = nullptr) {
    const uint32_t variant = MaterialPipelineVariant(*mesh.draw);
    if (variants)
        return variants[variant];
    if (waterTemporal)
        return device->waterTemporal.pipelines[variant];
#if defined(DIRECT3D12)
    if (rayTracing && mesh.matteBlend && device->rayMatteBlendPipelines[variant])
        return device->rayMatteBlendPipelines[variant];
#endif
    return rayTracing ? device->rayMaterialPipelines[variant] : device->materialPipelines[variant];
}

#include "LuxVisibility.inl"

void DrawIndexedInstances(LuxForgeDevice* device, Cmd* cmd, uint32_t indexCount, uint32_t count,
                          uint32_t indirect) {
    if (indirect != UINT32_MAX) {
        auto& visibility = device->frames[device->frameSlot].visibility;
        cmdExecuteIndirect(cmd, INDIRECT_DRAW_INDEX, 1, visibility.arguments,
                           sizeof(IndirectDrawIndexArguments) * indirect, nullptr, 0);
        ++device->frameStats.indirectDrawCalls;
        ++device->frameStats.instancedDrawCalls;
        device->frameStats.instancedObjects += count;
    } else if (count == 1) {
        cmdDrawIndexed(cmd, indexCount, 0, 0);
    } else {
        cmdDrawIndexedInstanced(cmd, indexCount, 0, count, 0, 0);
        ++device->frameStats.instancedDrawCalls;
        device->frameStats.instancedObjects += count;
    }
    ++device->frameStats.drawCalls;
}

Pipeline* DrawSceneMeshes(LuxForgeDevice* device, Cmd* cmd, const std::vector<SceneMesh>& draws,
                          uint32_t firstDraw, size_t begin, size_t end, Pipeline* pipeline,
                          uint32_t sceneEntry, bool shadowPass, bool rayTracing = false,
                          uint32_t shadowPages = LUX_VIRTUAL_SHADOW_ALL_PAGES,
                          bool waterTemporal = false, Pipeline* const* variants = nullptr) {
    const uint32_t stride = LuxForgeDevice::kVertexStride;
    const uint64_t offset = 0;
    uint32_t boundMaterial = UINT32_MAX, boundVertices = 0, boundIndices = 0;
    for (size_t i = begin; i < end; ++i) {
        const auto& mesh = draws[i];
        const auto& draw = *mesh.draw;
        const auto indirect = shadowPass ? mesh.shadowIndirect : mesh.indirect;
        const auto limit = static_cast<uint32_t>(std::min<size_t>(mesh.instances, end - i));
        uint32_t count = limit;
        if (shadowPass && indirect == UINT32_MAX) {
            if (draw.alphaMode == 2 || WaterDraw(draw) || !(draw.shadowPageMask & shadowPages))
                continue;
            count = 1;
            while (count < limit && (draws[i + count].draw->shadowPageMask & shadowPages))
                ++count;
        }
        // LOD coverage varies per instance, including candidates compacted by the GPU.
        const bool opaqueShadow =
            shadowPass &&
            std::none_of(draws.begin() + i, draws.begin() + i + count, [](const SceneMesh& m) {
                return m.draw->alphaMode == 1 || m.draw->lodTransition != 0;
            });
        Pipeline* next =
            shadowPass ? (opaqueShadow ? device->pipelineOpaqueShadow : device->pipelineShadow)
                       : MaterialPipeline(device, mesh, rayTracing, waterTemporal, variants);
#if defined(LUX_FORGE_TESTING) && defined(DIRECT3D12)
        if (!shadowPass && rayTracing && mesh.matteBlend &&
            next == device->rayMatteBlendPipelines[MaterialPipelineVariant(draw)])
            ++g_MatteBlendDraws;
#endif
        if (next != pipeline) {
            BindPipeline(device, cmd, next);
            if (shadowPass)
                BindDescriptors(device, cmd, sceneEntry, device->sceneSet);
            pipeline = next;
            // The Forge can reset vertex binding bookkeeping on pipeline swaps.
            boundMaterial = UINT32_MAX;
            boundVertices = boundIndices = 0;
        }
        if (!opaqueShadow && mesh.material != boundMaterial) {
            BindDescriptors(
                device, cmd, mesh.material % LuxForgeDevice::kMaterialBankSize,
                device->materialSets[device->frameSlot]
                                    [mesh.material / LuxForgeDevice::kMaterialBankSize]);
            boundMaterial = mesh.material;
        }
        BindDescriptors(device, cmd, firstDraw + static_cast<uint32_t>(i),
                        device->frames[device->frameSlot].drawSet);
        if (draw.vertexBuffer != boundVertices) {
            Buffer* vertices = device->buffers[draw.vertexBuffer].buffer;
            cmdBindVertexBuffer(cmd, 1, &vertices, &stride, &offset);
            boundVertices = draw.vertexBuffer;
        }
        if (draw.indexBuffer != boundIndices) {
            cmdBindIndexBuffer(cmd, device->buffers[draw.indexBuffer].buffer, INDEX_TYPE_UINT32, 0);
            boundIndices = draw.indexBuffer;
        }
        DrawIndexedInstances(device, cmd, draw.indexCount, count, indirect);
        i += count - 1;
    }
    return pipeline;
}

void DrawColorMeshes(LuxForgeDevice* device, Cmd* cmd, const std::vector<SceneMesh>& draws,
                     uint32_t firstDraw, size_t begin, size_t end, uint32_t entry, bool rayTracing,
                     bool waterTemporal = false, Pipeline* const* variants = nullptr) {
    if (begin == end)
        return;
    auto* pipeline = MaterialPipeline(device, draws[begin], rayTracing, waterTemporal, variants);
    BindPipeline(device, cmd, pipeline);
    BindDescriptors(device, cmd, entry, rayTracing ? device->raySceneSet : device->sceneSet);
    BindDescriptors(device, cmd,
                    device->frameSlot * LuxForgeDevice::kMaxLightBlocks + device->currentLight,
                    device->lightSet);
    DrawSceneMeshes(device, cmd, draws, firstDraw, begin, end, pipeline, entry, false, rayTracing,
                    LUX_VIRTUAL_SHADOW_ALL_PAGES, waterTemporal, variants);
}

void WriteSceneMaterial(LuxForgeDevice* device, uint32_t materialIndex,
                        const std::array<uint32_t, 16>& ids) {
    Texture* textures[16] = {};
    DescriptorData params[16] = {};
    const uint32_t bindings[16] = {SRT_RES_IDX(LuxSceneSrt, PerBatch, gTexture),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gNormalTexture),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gMetallicTexture),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gRoughnessTexture),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gOcclusionTexture),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gTerrainColor),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gTerrainNormal),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gTerrainRoughness),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gEmissiveTexture),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gHeightTexture),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gTerrainHeight),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gThickness),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gCoatNormal),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gDetailColor),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gDetailNormal),
                                   SRT_RES_IDX(LuxSceneSrt, PerBatch, gDetailRoughness)};
    for (uint32_t map = 0; map < ids.size(); ++map) {
        textures[map] = device->textures[ids[map] ? ids[map] : device->whiteTexture].texture;
        params[map].mIndex = bindings[map];
        params[map].ppTextures = &textures[map];
    }
    updateDescriptorSet(
        device->renderer, materialIndex % LuxForgeDevice::kMaterialBankSize,
        device->materialSets[device->frameSlot][materialIndex / LuxForgeDevice::kMaterialBankSize],
        static_cast<uint32_t>(ids.size()), params);
}

#include "LuxPost.inl"
#include "LuxSkyCache.inl"

// The fog composite can write a linear HDR post-processing target.
#include "LuxFog.inl"
#include "LuxRadianceCascades.inl"
#include "LuxRestir.inl"
#include "LuxTemporal.inl"
#ifdef LUX_FORGE_NVIDIA_DLSS
#include "LuxDlss.inl"
#endif
#include "LuxVirtualShadow.inl"

#include "LuxWaterTemporal.inl"

#include "LuxScenePasses.inl"

uint8_t* WriteSceneConstants(LuxForgeDevice* device, const LuxForgeScene& scene, uint32_t pass,
                             bool shadows, bool customWaterEnvironment,
                             const VirtualShadowPlan& shadowPlan, bool dlss) {
    LuxSceneData constants{};
    constants.materialRasterScale[0] = constants.materialRasterScale[1] = 1.f;
    constants.materialRasterScale[2] = std::tan(scene.shadowLightAngularRadius);
#ifdef LUX_FORGE_NVIDIA_DLSS
    if (dlss) {
        constants.materialRasterScale[0] = float(device->width) / device->dlss.width;
        constants.materialRasterScale[1] = float(device->height) / device->dlss.height;
    }
#else
    (void)dlss;
#endif
    std::memcpy(constants.coastalArc, scene.coastalArc, sizeof scene.coastalArc);
    std::memcpy(constants.previousCoastalArc, device->temporal.coastalArc, sizeof scene.coastalArc);
    std::memcpy(constants.camera, scene.camera, sizeof constants.camera);
    std::memcpy(constants.environment, scene.environment, sizeof constants.environment);
    std::memcpy(constants.options, scene.options, sizeof constants.options);
    std::memcpy(constants.right, scene.right, sizeof constants.right);
    std::memcpy(constants.up, scene.up, sizeof constants.up);
    std::memcpy(constants.forward, scene.forward, sizeof constants.forward);
    std::memcpy(constants.shadowMatrix, scene.shadowMatrix, sizeof constants.shadowMatrix);
    const auto* m = scene.shadowMatrix;
    constants.shadowMetrics[3] = static_cast<float>(scene.postDebugView);
    const float density = std::hypot(m[0], m[4], m[8]);
    if (density > 0 && scene.shadowResolution) {
        constants.shadowMetrics[0] = 2.f / (density * scene.shadowResolution);
        constants.shadowMetrics[1] = std::hypot(m[2], m[6], m[10]);
    }
    std::memcpy(constants.shadowCascades, scene.shadowCascades, sizeof constants.shadowCascades);
    std::memcpy(constants.shadowOptions, scene.shadowOptions, sizeof constants.shadowOptions);
    if (!shadows)
        constants.shadowOptions[0] = 0.f;
    constants.frameSize[0] = static_cast<float>(device->width);
    constants.frameSize[1] = static_cast<float>(device->height);
    constants.frameSize[2] = 1.f / constants.frameSize[0];
    constants.frameSize[3] = 1.f / constants.frameSize[1];
    std::memcpy(constants.rayOptions, scene.rayOptions, sizeof constants.rayOptions);
    std::memcpy(constants.waterReflection, scene.waterReflection, sizeof constants.waterReflection);
    std::memcpy(constants.solarSource, scene.solarSource, sizeof constants.solarSource);
    std::memcpy(constants.skyLighting, scene.skyLighting, sizeof constants.skyLighting);
    constants.skyLighting[2] = scene.skyLighting[2] > 0.f ? scene.skyLighting[2] : 1.f;
    constants.skyLighting[3] = device->materialAnisotropy;
    std::memcpy(constants.atmosphere, scene.atmosphere, sizeof constants.atmosphere);
    std::memcpy(constants.wind, scene.wind, sizeof constants.wind);
    std::memcpy(constants.foliageContacts, scene.foliageContacts, sizeof scene.foliageContacts);
    std::memcpy(constants.previousContacts, device->temporal.foliageContacts,
                sizeof scene.foliageContacts);
    std::memcpy(constants.weatherOrigin, scene.weatherOrigin, sizeof constants.weatherOrigin);
    constants.waterReflection[0] = customWaterEnvironment ? 1.f : 0.f;
    if (scene.waterReflection[3] >= 1.f && scene.shoreRunup > 0.f &&
        std::isfinite(scene.shoreRunup) && std::isfinite(scene.temporalOrigin[0]) &&
        std::isfinite(scene.temporalOrigin[2])) {
        constants.coastalLocal[0] =
            static_cast<float>(scene.temporalOrigin[0] - scene.coastalArc[0]);
        constants.coastalLocal[1] =
            static_cast<float>(scene.temporalOrigin[2] - scene.coastalArc[1]);
        constants.coastalLocal[2] = scene.forward[3];
        constants.coastalLocal[3] = scene.waterReflection[3] - 1.f;
        constants.coastalShore[0] = std::clamp(scene.shoreRunup, 0.f, 1.f);
        constants.coastalShore[1] = static_cast<float>(std::fmod(scene.temporalOrigin[0], 256.));
        constants.coastalShore[2] = static_cast<float>(std::fmod(scene.temporalOrigin[2], 256.));
        if (scene.hasShorelineLevel && std::isfinite(scene.relativeShorelineLevel)) {
            constants.coastalShore[3] = 1.f;
            constants.coastalLocal[2] = scene.relativeShorelineLevel;
            std::memcpy(constants.coastalView, scene.coastalView, sizeof scene.coastalView);
            std::memcpy(constants.coastalExtinction, scene.coastalExtinction,
                        sizeof scene.coastalExtinction);
            std::memcpy(constants.coastalScatter, scene.coastalScatter,
                        sizeof scene.coastalScatter);
        }
    }
    std::memcpy(constants.virtualShadowPages, shadowPlan.packed.data(),
                sizeof constants.virtualShadowPages);
    auto* destination =
        static_cast<uint8_t*>(device->sceneUniforms[device->frameSlot]->pCpuMappedAddress) +
        static_cast<size_t>(pass) * LuxForgeDevice::kSceneStride;
    std::memcpy(destination, &constants, sizeof constants);
    return destination;
}

bool CompatibleInstances(const SceneMesh& a, const SceneMesh& b) {
    const auto& x = *a.draw;
    const auto& y = *b.draw;
    return ((!x.cullIndex && !y.cullIndex) || (x.cullIndex && y.cullIndex == x.cullIndex + 1)) &&
           a.material == b.material && a.layer == b.layer &&
           (x.vertexBuffer == y.vertexBuffer || (a.bind && a.bind == b.bind)) &&
           x.indexBuffer == y.indexBuffer && x.indexCount == y.indexCount &&
           x.previousVertexBuffer == y.previousVertexBuffer &&
           bool(x.motionInstance) == bool(y.motionInstance) &&
           MirroredTransform(x.model) == MirroredTransform(y.model);
}

uint32_t WriteSceneDraws(LuxForgeDevice* device, const LuxForgeScene& scene,
                         std::vector<SceneMesh>& visible, uint64_t thisFrame, bool temporal) {
    auto& frame = device->frames[device->frameSlot];
    const uint32_t firstDraw = frame.draws;
    uint32_t materialIndex = firstDraw;
    std::array<uint32_t, 16> lastMaps{};
    constexpr size_t materialStart = offsetof(LuxDraw, colorOptions);
    constexpr size_t materialBytes = offsetof(LuxDraw, instancePadding) - materialStart;
    std::array<uint8_t, materialBytes> previousMaterial{};
    bool canContinue = false;
    for (size_t i = 0; i < visible.size(); ++i) {
        auto& mesh = visible[i];
        const auto& draw = *mesh.draw;
        const uint32_t texture = draw.texture ? draw.texture : device->whiteTexture;
        LuxDraw block{};
        const float metal =
            std::isfinite(draw.metallic) ? std::clamp(draw.metallic, 0.f, 1.f) : 0.f;
        const float rough =
            std::isfinite(draw.roughness) ? std::clamp(draw.roughness, .045f, 1.f) : .5f;
        FillDrawConstants(block, scene.viewProjection, draw.model, draw.albedo, 1.f, metal, rough,
                          1.f, device->textures[texture].nearest);
        block.options[1] = WaterDraw(draw) ? 0.f : static_cast<float>(draw.alphaMode);
        block.options[2] = draw.alphaCutoff;
        block.options[3] =
            static_cast<float>((draw.normalTexture ? 1 : 0) | (draw.metallicTexture ? 2 : 0) |
                               (draw.roughnessTexture ? 4 : 0) | (draw.occlusionTexture ? 8 : 0) |
                               (draw.terrainColor ? 16 : 0) | (draw.terrainNormal ? 32 : 0) |
                               (draw.terrainRoughness ? 64 : 0) |
                               ((draw.sampling & LUX_FORGE_SAMPLING_UNLIT) ? 128 : 0) |
                               ((draw.sampling & LUX_FORGE_SAMPLING_TERRAIN_PALETTE) ? 256 : 0) |
                               ((draw.sampling & LUX_FORGE_NORMAL_VARIANCE) ? 512 : 0) |
                               ((draw.sampling & LUX_FORGE_LAYER_NORMAL_VARIANCE) ? 1024 : 0) |
                               ((draw.sampling & LUX_FORGE_SAMPLING_GRAINS) ? 2048 : 0));
        std::copy_n(draw.emissive, 3, block.emissive);
        block.emissive[3] = draw.emissiveTexture ? 1.f : 0.f;
        block.projectionOptions[0] = draw.triplanarScale;
        block.projectionOptions[2] = (draw.sampling & LUX_FORGE_SAMPLING_SPECULAR_AA) ? 1.f : 0.f;
        block.projectionOptions[1] =
            (draw.sampling & LUX_FORGE_SAMPLING_WATER_SPECULAR_AA) ? 1.f : 0.f;
        std::copy_n(draw.lobes, 4, block.lobes);
        std::copy_n(draw.optics, 4, block.optics);
        std::copy_n(draw.specular, 4, block.specular);
        block.lod[1] = static_cast<float>(device->temporal.origin[0] - scene.temporalOrigin[0]);
        block.lod[2] = static_cast<float>(device->temporal.origin[2] - scene.temporalOrigin[2]);
        block.relief[0] = draw.parallaxDepth;
        block.relief[1] = draw.heightBlend;
        block.relief[2] = draw.heightTexture ? 1.f : 0.f;
        block.relief[3] = draw.terrainHeight ? 1.f : 0.f;
        block.materialOptions[0] = draw.normalScale;
        block.materialOptions[1] = draw.occlusionStrength;
        block.materialOptions[2] = static_cast<float>(draw.sampling & 3u);
        block.materialOptions[3] = draw.doubleSided ? 1.f : 0.f;
        std::memcpy(block.water, draw.water, sizeof block.water);
        const auto* baseTexture = device->textures[texture].texture;
        std::memcpy(block.surfaceWeather, draw.surfaceWeather, sizeof block.surfaceWeather);
        std::memcpy(block.foliage, draw.foliage, sizeof block.foliage);
#if defined(DIRECT3D12)
        mesh.matteBlend = mesh.layer == SceneLayer::Blend && CanShadeMatteBlend(scene, block);
#endif
        block.textureOptions[3] = draw.subsurfaceThickness;
        block.textureOptions[0] = static_cast<float>(baseTexture->mWidth);
        block.textureOptions[1] = static_cast<float>(baseTexture->mHeight);
        const uint64_t seed =
            draw.motionInstance ^ (uint64_t(draw.indexBuffer) * 0x9e3779b97f4a7c15ull);
        if (scene.temporalDebugView == 5u && draw.alphaMode == 2u && !WaterDraw(draw))
            block.previousCoast[3] = 1.f;
        if (scene.postDebugView == 3u)
            block.previousCoast[3] = 2.f + float(baseTexture->mMipLevels);
        if (draw.sampling & 4u)
            block.textureOptions[2] = temporal ? 2.f : 1.f;
        if (device->buffers[draw.vertexBuffer].ocean && WaterDraw(draw) &&
            scene.waterReflection[3] >= 1.f && scene.forward[3] > 0.f) {
            block.coastalBreaker[0] = static_cast<float>(scene.temporalOrigin[0]);
            block.coastalBreaker[1] = static_cast<float>(scene.temporalOrigin[2]);
            block.coastalBreaker[2] = scene.forward[3];
            block.coastalBreaker[3] = scene.waterReflection[3] - 1.f;
        }
        const std::array<uint32_t, 16> maps = {
            draw.texture,          draw.normalTexture,  draw.metallicTexture, draw.roughnessTexture,
            draw.occlusionTexture, draw.terrainColor,   draw.terrainNormal,   draw.terrainRoughness,
            draw.emissiveTexture,  draw.heightTexture,  draw.terrainHeight,   draw.surfaceMaps[0],
            draw.surfaceMaps[1],   draw.surfaceMaps[2], draw.surfaceMaps[3],  draw.surfaceMaps[4]};
        // Consecutive meshes with the same maps can bind one immutable descriptor entry.
        // Object parameters and the map-presence mask still come from each draw's block.
        if (i == 0 || maps != lastMaps) {
            materialIndex = firstDraw + static_cast<uint32_t>(i);
            WriteSceneMaterial(device, materialIndex, maps);
            lastMaps = maps;
        }
        mesh.material = materialIndex;
        const auto& slot = device->buffers[draw.vertexBuffer];
        const bool eligible = (draw.sampling & LUX_FORGE_GPU_INSTANCING) && draw.alphaMode != 2 &&
                              !WaterDraw(draw) && !slot.ocean && !slot.streamed &&
                              draw.triplanarScale == 0;
        if (eligible) {
            const auto* material = reinterpret_cast<const uint8_t*>(&block) + materialStart;
            if (canContinue && CompatibleInstances(visible[i - 1], mesh) &&
                std::memcmp(previousMaterial.data(), material, materialBytes) == 0)
                visible[i - 1].instances = 2;
            else
                std::memcpy(previousMaterial.data(), material, materialBytes);
        }
        canContinue = eligible;
        block.visibility[2] = float(mesh.skinStream);
        block.lod[0] = draw.lodTransition;
        block.lod[3] = float((seed ^ (seed >> 32)) & 0xffffffu);
        block.projectionOptions[3] = float(firstDraw + i);
        auto* destination = static_cast<uint8_t*>(frame.uniforms->pCpuMappedAddress) +
                            static_cast<size_t>(firstDraw + i) * LuxForgeDevice::kDrawStride;
        std::memcpy(destination, &block, offsetof(LuxDraw, instancePadding));
        device->buffers[draw.vertexBuffer].lastUsedFrame = thisFrame;
        device->buffers[draw.indexBuffer].lastUsedFrame = thisFrame;
    }
    for (size_t i = visible.size(); i > 1; --i)
        if (visible[i - 2].instances > 1)
            visible[i - 2].instances = 1 + visible[i - 1].instances;
    frame.draws += static_cast<uint32_t>(visible.size());
    return firstDraw;
}

#ifdef LUX_FORGE_NVIDIA_DLSS
struct SceneRasterSize {
    LuxForgeDevice* device;
    uint32_t width, height;

    ~SceneRasterSize() {
        Restore();
    }

    void Restore() const {
        device->width = width;
        device->height = height;
    }
};
#endif

#if defined(DIRECT3D12)
void BindSkinStreams(LuxForgeDevice* device, std::vector<SceneMesh>& visible, uint32_t pass) {
    auto& page = device->scenePages[device->frameSlot][pass];
    Buffer* buffers[LUX_SKIN_STREAMS];
    std::array<uint64_t, LUX_SKIN_STREAMS> allocations{};
    uint32_t count = 0;
    for (auto& mesh : visible) {
        const auto& draw = *mesh.draw;
        if (!(draw.sampling & LUX_FORGE_GPU_INSTANCING) || draw.alphaMode == 2 || WaterDraw(draw))
            continue;
        const auto& slot = device->buffers[draw.vertexBuffer];
        if (!slot.skin || slot.skin->bind->live < 2)
            continue;
        buffers[count] = slot.buffer;
        allocations[count] = slot.skin->allocation;
        mesh.skinStream = ++count;
        mesh.bind = slot.skin->bind.get();
        if (count == LUX_SKIN_STREAMS)
            break;
    }
    if (!count || allocations == page.skinAllocations)
        return;
    std::fill(buffers + count, buffers + LUX_SKIN_STREAMS, buffers[0]);
    DescriptorData streams{};
    streams.mIndex = SRT_RES_IDX(LuxSceneSrt, Persistent, gSkinStreams);
    streams.ppBuffers = buffers;
    streams.mCount = LUX_SKIN_STREAMS;
    for (uint32_t i = 0; i < page.entries; ++i)
        updateDescriptorSet(device->renderer, i, page.set, 1, &streams);
    page.skinAllocations = allocations;
}

bool PrepareSceneDescriptors(LuxForgeDevice* device, uint32_t firstDraw, uint32_t count,
                             uint32_t entries) {
    const auto slot = device->frameSlot;
    const auto pass = device->scenePasses;
    auto& page = device->scenePages[slot][pass];
    auto& materials = device->materialSets[slot];
    constexpr auto capacity = LuxForgeDevice::kMaterialBankSize;
    const auto first = firstDraw / capacity;
    const auto end = count ? (firstDraw + count + capacity - 1) / capacity : first;
    std::bitset<LuxForgeDevice::kMaterialBanks> created;
    const auto rollback = [&] {
        for (auto i = first; i < end; ++i)
            if (created.test(i)) {
                removeDescriptorSet(device->renderer, materials[i]);
                materials[i] = nullptr;
            }
    };
    for (auto i = first; i < end; ++i) {
        if (materials[i])
            continue;
        const DescriptorSetDesc desc = SRT_SET_DESC(LuxSceneSrt, PerBatch, capacity, 0);
        addDescriptorSet(device->renderer, &desc, &materials[i]);
        if (!materials[i]) {
            rollback();
            return Fail(device, "Material descriptor heap exhausted");
        }
        created.set(i);
    }
    if (page.entries < entries) {
        DescriptorSetDesc desc = SRT_SET_DESC(LuxSceneSrt, Persistent, entries, 0);
        if (device->rayTracing)
            desc = DescriptorSetDesc SRT_SET_DESC(LuxRaySceneSrt, Persistent, entries, 0);
#if defined(LUX_FORGE_TESTING)
        if (g_ExhaustSceneSamplers.exchange(false))
            desc.mMaxSets = 513;
#endif
        DescriptorSet* next = nullptr;
        addDescriptorSet(device->renderer, &desc, &next);
        if (!next) {
            rollback();
            return Fail(device, "Scene descriptor heap exhausted");
        }
        if (page.set)
            removeDescriptorSet(device->renderer, page.set);
        page.skinAllocations.fill(0);
        page.set = next;
        page.entries = entries;
        DescriptorDataRange range{pass * LuxForgeDevice::kSceneStride, LuxForgeDevice::kSceneStride,
                                  0};
        DescriptorData param{};
        param.mIndex = SRT_RES_IDX(LuxSceneSrt, Persistent, gScene);
        param.ppBuffers = &device->sceneUniforms[slot];
        param.pRanges = &range;
        for (uint32_t i = 0; i < entries; ++i)
            updateDescriptorSet(device->renderer, i, page.set, 1, &param);
    }
    page.lastUse = device->frameNumber + 1;
    for (auto i = first; i < end; ++i)
        device->materialLastUse[slot][i] = page.lastUse;
    device->sceneSet = page.set;
    device->raySceneSet = device->shaderRayScene ? page.set : nullptr;
    return true;
}
#endif

int RenderScene(LuxForgeDevice* device, const LuxForgeScene* input, const LuxForgeSceneDraw* draws,
                uint32_t drawCount, uint32_t* drawn) {
    if (drawn)
        *drawn = 0;
    if (!device || !device->frameOpen)
        return device ? Fail(device, "renderScene outside a frame") : 0;
    if (!input || (drawCount && !draws))
        return Fail(device, "renderScene needs a scene and its draws");
    FlushSkinJobs(device);
    if (!InitScene(device))
        return 0;
    if (device->scenePasses >= LuxForgeDevice::kMaxScenePasses)
        return Fail(device, "Too many 3D scene passes in one frame");
    const LuxForgeScene* scene = input;
    if (!IsLiveEnvironment(device, scene->environmentMap))
        return Fail(device, "renderScene with an unknown or destroyed environment");
    const uint32_t resolution = scene->shadowResolution;
    const bool shadows = resolution != 0;
    if (shadows && (resolution < 16 || resolution > 16384))
        return Fail(device, "Shadow resolution must be 16..16384");
    bool dlss = false;
#ifdef LUX_FORGE_NVIDIA_DLSS
    const SceneRasterSize rasterSize{device, device->width, device->height};
    if (device->scenePasses == 0 && scene->dlss && scene->temporalView &&
        scene->temporalDebugView == 0 && g_NgxDlssAvailable) {
        EndPass(device);
        dlss = PrepareDlss(device, device->element.pCmds[0], scene->dlss) &&
               PrepareDlssTargets(device);
        if (dlss) {
            device->width = device->dlss.renderWidth;
            device->height = device->dlss.renderHeight;
        }
    }
#endif
    if (device->hdr.target && (device->hdr.target->mWidth != device->width ||
                               device->hdr.target->mHeight != device->height)) {
        RetireTarget(device, device->hdr);
        RetireTarget(device, device->sceneDepth);
        RetireTemporal(device);
        RetirePostTargets(device);
        RetireWaterTargets(device);
    }
    if (!device->hdr.target &&
        (!AddSceneTarget(device, device->hdr, device->width, device->height, kHdrFormat, 8,
                         "LuxForge HDR") ||
         !AddSceneTarget(device, device->sceneDepth, device->width, device->height, kDepthFormat, 4,
                         "LuxForge scene depth"))) {
        RetireTarget(device, device->hdr);
        return Fail(device, "HDR render target could not be created");
    }
    auto& frame = device->frames[device->frameSlot];
    const uint32_t budget = LuxForgeDevice::kMaxDraws - frame.draws;
    auto drawList = CollectSceneDraws(device, *scene, draws, drawCount, budget);
    auto& visible = drawList.meshes;
    const size_t opaqueEnd = drawList.opaqueEnd;
    const size_t waterEnd = drawList.waterEnd;
    const size_t colorEnd = drawList.colorEnd;
    const auto variantsFor = [&](size_t begin, size_t end) {
        uint32_t mask = 0;
        for (size_t i = begin; i < end; ++i)
            mask |= 1u << MaterialPipelineVariant(*visible[i].draw);
        return mask;
    };
    const uint32_t opaqueVariants = variantsFor(0, opaqueEnd);
    const uint32_t waterVariants = variantsFor(opaqueEnd, waterEnd);
    const uint32_t blendVariants = variantsFor(waterEnd, colorEnd);
    PipelineDesc material = {};
    material.mType = PIPELINE_TYPE_GRAPHICS;
    PIPELINE_LAYOUT_DESC(
        material, SRT_LAYOUT_DESC(LuxSceneSrt, Persistent), SRT_LAYOUT_DESC(LuxSceneSrt, PerFrame),
        SRT_LAYOUT_DESC(LuxSceneSrt, PerBatch), SRT_LAYOUT_DESC(LuxSceneSrt, PerDraw));

    auto shadowPlan = PlanVirtualShadow(device, *scene, visible, colorEnd);
    shadowPlan.cascaded = shadows && scene->shadowCascades[3][3] > 0.f;
    shadowPlan.denseCascadeMasks = shadowPlan.cascaded && !scene->virtualShadows;
    const bool screenSnapshot =
        opaqueEnd && (scene->gtaoRadius > 0.f || scene->contactShadowDistance > 0.f ||
                      scene->hierarchicalReflections);
    const bool water = opaqueEnd < waterEnd;
#if defined(DIRECT3D12)
    const uint32_t entries = shadowPlan.cascaded ? LuxForgeDevice::kSceneDescriptors
                             : screenSnapshot    ? 4u
                             : water             ? 3u
                                                 : 2u;
    if (!PrepareSceneDescriptors(device, frame.draws, static_cast<uint32_t>(visible.size()),
                                 entries))
        return 0;
#endif
    if (shadowPlan.cascaded)
        shadowPlan.atlasWidth = shadowPlan.atlasHeight = 2 * scene->shadowResolution;
    if (shadows &&
        (!device->shadow.target || device->shadow.target->mWidth != shadowPlan.atlasWidth ||
         device->shadow.target->mHeight != shadowPlan.atlasHeight)) {
        device->shadowPageCacheValid = false;
        RetireTarget(device, device->shadow);
        if (!AddSceneTarget(device, device->shadow, shadowPlan.atlasWidth, shadowPlan.atlasHeight,
                            kDepthFormat, 4, "LuxForge shadow map"))
            return Fail(device, "Shadow map could not be created");
    }
    if (water && !device->waterHdr.target &&
        (!AddSceneTarget(device, device->waterHdr, device->width, device->height, kHdrFormat, 8,
                         "LuxForge water HDR composition") ||
         !AddSceneTarget(device, device->waterDepth, device->width, device->height, kDepthFormat, 4,
                         "LuxForge water depth composition"))) {
        RetireWaterTargets(device);
        return Fail(device, "Water composition targets could not be created");
    }

    const uint64_t thisFrame = device->frameNumber + 1;
    const uint32_t pass = device->scenePasses++;
    const bool debugTemporal = scene->temporalDebugView != 0;
    const bool requestTaa = !dlss && (scene->temporalAntialiasing || scene->dlss || debugTemporal);
    const bool requestBlur =
        !dlss && !debugTemporal && (scene->motionBlurShutter > 0.f || scene->shutterSeconds > 0.f);
    const bool trackMotion =
        scene->temporalView && pass == 0 && (requestTaa || requestBlur || dlss) &&
        PrepareTemporal(device, requestTaa, waterEnd < colorEnd || debugTemporal, requestBlur,
                        !water);
    const bool temporal = trackMotion && requestTaa;
    const bool blur = trackMotion && requestBlur && device->temporal.blurred.target;
    const bool compositeBlend = (temporal || blur) && waterEnd < colorEnd;
    std::array<float, 2> jitter{};
    LuxForgeScene jittered;
    if (temporal || (trackMotion && dlss)) {
        jittered = *scene;
        const auto sample = TemporalJitter(thisFrame - 1, dlss ? scene->dlss : 0);
        const float jitterScale = water ? .55f : 1.f;
        jitter = {sample[0] * (2.f * jitterScale) / device->width,
                  sample[1] * (2.f * jitterScale) / device->height};
        for (unsigned col = 0; col < 4; ++col) {
            auto* column = jittered.viewProjection + col * 4;
            column[0] += jitter[0] * column[3];
            column[1] += jitter[1] * column[3];
        }
        scene = &jittered;
    }
    if (!shadows)
        device->lastShadowlessFrame = thisFrame;

    const bool customWaterEnvironment = water && scene->waterReflection[0] > 0 &&
                                        IsLiveEnvironment(device, scene->waterEnvironmentMap);
    [[maybe_unused]] auto* sceneUniforms = WriteSceneConstants(
        device, *scene, pass, shadows, customWaterEnvironment, shadowPlan, dlss);
    device->frameStats.waterReflectionPasses += customWaterEnvironment ? 1u : 0u;

    // The opaque entry binds stand-ins for both targets being written.
    // Water and the copy read the finished opaque targets. Tone maps the final HDR image.
    const auto& environment = device->environments[scene->environmentMap];
    Texture* textures[8] = {environment.maps[1],
                            environment.maps[2],
                            environment.maps[0],
                            environment.maps[3],
                            shadows ? device->shadow.target->pTexture : environment.maps[3],
                            environment.maps[3],
                            environment.maps[3],
                            customWaterEnvironment
                                ? device->environments[scene->waterEnvironmentMap].maps[2]
                                : environment.maps[2]};
    const uint32_t indices[8] = {SRT_RES_IDX(LuxSceneSrt, Persistent, gDiffuseEnv),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gSpecularEnv),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gSkyEnv),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gBrdfLut),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gShadowMap),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gHdrImage),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gOpaqueDepth),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gWaterSpecularEnv)};
    const bool skyNeeded = scene->atmosphere[0] > 0.f || scene->skyLighting[1] > 0.f;
    if (skyNeeded && !PrepareSkyCache(device))
        return Fail(device, "Sky radiance capture resources could not be created");
    Texture* skyTextures[6]{};
    const unsigned outputs[] = {1, 2, 3, 5, 6, 7};
    for (unsigned i = 0; i < 6; ++i) {
        const bool enabled = i < 2    ? scene->skyLighting[0] > 0.f
                             : i == 2 ? scene->skyLighting[1] > 0.f
                                      : scene->atmosphere[0] > 0.f;
        skyTextures[i] = enabled ? device->skyCache.stages[outputs[i]].output.target->pTexture
                                 : environment.maps[3];
    }
#if defined(DIRECT3D12)
    constexpr uint32_t commonDescriptors = 20;
    constexpr uint32_t rayDescriptors = 9;
#else
    constexpr uint32_t commonDescriptors = 19;
    constexpr uint32_t rayDescriptors = 8;
#endif
    DescriptorData params[commonDescriptors + rayDescriptors] = {};
    params[18].mIndex = SRT_RES_IDX(LuxSceneSrt, Persistent, gSceneDraws);
    params[18].ppBuffers = &frame.uniforms;
#if defined(DIRECT3D12)
    params[19].mIndex = SRT_RES_IDX(LuxSceneSrt, Persistent, gVisibleDraws);
    params[19].ppBuffers = frame.visibility.indices ? &frame.visibility.indices : &frame.uniforms;
    BindSkinStreams(device, visible, pass);
#endif
    for (uint32_t i = 0; i < 8; ++i) {
        params[i].mIndex = indices[i];
        params[i].ppTextures = &textures[i];
    }
    const uint32_t skySlots[] = {SRT_RES_IDX(LuxSceneSrt, Persistent, gSkySH),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gSkyGloss),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gCloudShadow),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gAirOptics),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gSkyView),
                                 SRT_RES_IDX(LuxSceneSrt, Persistent, gAerial)};
    for (unsigned i = 0; i < 6; ++i) {
        params[12 + i].mIndex = skySlots[i];
        params[12 + i].ppTextures = &skyTextures[i];
    }
    const uint32_t samplerBindings[4] = {
        SRT_RES_IDX(LuxSceneSrt, Persistent, gMaterialClamp),
        SRT_RES_IDX(LuxSceneSrt, Persistent, gMaterialRepeat),
        SRT_RES_IDX(LuxSceneSrt, Persistent, gMaterialAnisotropicClamp),
        SRT_RES_IDX(LuxSceneSrt, Persistent, gMaterialAnisotropicRepeat)};
    for (uint32_t sampler = 0; sampler < 4; ++sampler) {
        params[8 + sampler].mIndex = samplerBindings[sampler];
        params[8 + sampler].ppSamplers = &device->materialSamplers[sampler];
    }
#if defined(DIRECT3D12)
    constexpr uint32_t entry = 0;
#else
    const uint32_t entry = (device->frameSlot * LuxForgeDevice::kMaxScenePasses + pass) *
                           LuxForgeDevice::kSceneDescriptors;
#endif
    const uint32_t toneEntry = entry + 1;
    const uint32_t waterEntry = entry + 2;
    const uint32_t captureEntry = entry + 3;
    if (shadowPlan.cascaded) {
        for (unsigned cascade = 0; cascade < 3; ++cascade) {
            const auto offset = (LuxForgeDevice::kMaxScenePasses * (5 + cascade) + pass) *
                                LuxForgeDevice::kSceneStride;
            auto* buffer = device->sceneUniforms[device->frameSlot];
            auto* dst = static_cast<uint8_t*>(buffer->pCpuMappedAddress) + offset;
            std::memcpy(dst, sceneUniforms, sizeof(LuxSceneData));
            float cropped[16];
            const auto& crop = scene->shadowCascades[cascade];
            for (unsigned col = 0; col < 4; ++col) {
                const auto* m = scene->shadowMatrix + col * 4;
                cropped[col * 4] = m[0] * crop[0] + m[3] * crop[1];
                cropped[col * 4 + 1] = m[1] * crop[0] + m[3] * crop[2];
                cropped[col * 4 + 2] = m[2];
                cropped[col * 4 + 3] = m[3];
            }
            std::memcpy(dst + offsetof(LuxSceneData, shadowMatrix), cropped, sizeof cropped);
            DescriptorDataRange range{offset, LuxForgeDevice::kSceneStride, 0};
            DescriptorData shadowParams[7] = {};
            uint32_t shadowBindings = 6;
            std::copy_n(params + 8, 4, shadowParams);
            shadowParams[5] = params[18];
#if defined(DIRECT3D12)
            shadowParams[shadowBindings++] = params[19];
#endif
            shadowParams[4].mIndex = SRT_RES_IDX(LuxSceneSrt, Persistent, gScene);
            shadowParams[4].ppBuffers = &buffer;
            shadowParams[4].pRanges = &range;
            updateDescriptorSet(device->renderer, entry + 4 + cascade, device->sceneSet,
                                shadowBindings, shadowParams);
        }
    }
    // Rotate subpixel integration only when this view has temporal reconstruction.
    if (temporal) {
        const float phase = float((thisFrame - 1) % 8) * 0.125f;
        std::memcpy(sceneUniforms + offsetof(LuxSceneData, shadowMetrics) + 2 * sizeof(float),
                    &phase, sizeof phase);
    }
    const bool hierarchy = screenSnapshot && scene->hierarchicalReflections;
    if (screenSnapshot && !PrepareScreen(device, hierarchy))
        return Fail(device,
                    "Screen lighting targets or depth reduction pipeline could not be created");
    Pipeline* const* captureVariants = nullptr;
    if (screenSnapshot && !hierarchy) {
        if (!device->shaderScreenDepth)
            device->shaderScreenDepth =
                LoadShader(device, "luxscene.vert", "luxscene_screen_depth.frag");
        if (device->shaderScreenDepth &&
            CreateMaterialPipelines(device, material, device->shaderScreenDepth,
                                    device->screenDepthPipelines, "screen-depth", 1,
                                    opaqueVariants))
            captureVariants = device->screenDepthPipelines;
    }
    WriteScreenBlock(device, pass, ScreenBlock::Surface,
                     {screenSnapshot ? std::clamp(scene->gtaoRadius, 0.f, 100.f) : 0.f,
                      screenSnapshot ? std::clamp(scene->contactShadowDistance, 0.f, 100.f) : 0.f,
                      hierarchy ? 1.f : 0.f, ShadowPenumbraScale(*scene)});
    const auto setSurface = [&](uint32_t index, DescriptorSet* set) {
        SetScreenInputs(device, index, set, pass, screenSnapshot, hierarchy, environment.maps[3],
                        ScreenBlock::Surface);
    };
    setSurface(entry, device->sceneSet);
    if (water)
        setSurface(waterEntry, device->sceneSet);
    if (screenSnapshot) {
        WriteScreenBlock(device, pass, ScreenBlock::Capture,
                         {0.f, 0.f, hierarchy ? 0.f : -1.f, 0.f});
        SetScreenInputs(device, captureEntry, device->sceneSet, pass, false, false,
                        environment.maps[3], ScreenBlock::Capture);
        updateDescriptorSet(device->renderer, captureEntry, device->sceneSet, commonDescriptors,
                            params);
    }
    updateDescriptorSet(device->renderer, entry, device->sceneSet, commonDescriptors, params);
    if (water) {
        textures[5] = device->hdr.target->pTexture;
        textures[6] = device->sceneDepth.target->pTexture;
        updateDescriptorSet(device->renderer, waterEntry, device->sceneSet, commonDescriptors,
                            params);
    }

    const uint32_t firstDraw =
        WriteSceneDraws(device, *scene, visible, thisFrame, temporal || (trackMotion && dlss));

    Cmd* cmd = device->element.pCmds[0];
    EndPass(device);
#if defined(DIRECT3D12)
    if (pass == 0 && frame.visibility.set)
        DispatchVisibility(device, cmd, *input, drawList, firstDraw,
                           shadows && !shadowPlan.virtualResolution);
#endif
    if (skyNeeded)
        UpdateSkyCache(device, *scene, pass, environment.maps[3]);
    bool rayTracing = false;
    bool waterRayTracing = false;
    AccelerationStructure* fogRays = nullptr;
    WaterTemporalFrame waterTemporal;
    bool diffuseTemporal = false;
#if defined(VULKAN) || defined(DIRECT3D12)
#if defined(VULKAN)
    const bool cascades = scene->cascadeOptions[0] > 0;
    const bool rayFog =
        scene->rayTracedFog && (scene->fogColorDensity[3] > 0 || scene->fogMedia[3] > 0);
    constexpr uint32_t supportedEffects = 191u;
#else
    constexpr bool cascades = false;
    constexpr bool rayFog = false;
    constexpr uint32_t supportedEffects = LUX_DXR_SCENE_EFFECTS;
#endif
    constexpr uint32_t waterOnlyEffects = 4u | 128u;
    const uint32_t requestedEffects =
        scene->rayOptions[0] >= 1.f && scene->rayOptions[0] <= 191.f
            ? static_cast<uint32_t>(scene->rayOptions[0]) & supportedEffects
            : 0u;
    const uint32_t effects = water ? requestedEffects : requestedEffects & ~waterOnlyEffects;
    const bool pointShadows = device->pointShadowMask && (opaqueEnd || waterEnd < colorEnd);

    const bool surfaceRays = (opaqueVariants || blendVariants) &&
                             ((effects & ~waterOnlyEffects) || cascades || pointShadows);
    const bool waterRays = water && (effects & (1u | waterOnlyEffects));
    const bool rayShading =
        (surfaceRays || waterRays) && device->rayTracing && InitRayScene(device);
    if (device->rayTracing && (rayShading || rayFog)) {
        std::vector<ForgeRayDraw> rayDraws;
        rayDraws.reserve(visible.size());
#if defined(DIRECT3D12)
        std::array<uint32_t, LUX_RAY_MATERIAL_TEXTURE_COUNT> rayTextureIds{};
        std::array<Texture*, LUX_RAY_MATERIAL_TEXTURE_COUNT> rayTextures;
        rayTextures.fill(environment.maps[3]);
        size_t rayTextureCount = 0;
        const char* fallbackTint = (std::getenv)("LUX_FORGE_DIAG_DISABLE_RAY_MATERIAL_TEXTURES");
        const bool textureRayHits =
            rayShading && (!fallbackTint || std::strcmp(fallbackTint, "1") != 0);
        const auto rayTexture = [&](uint32_t id) -> uint32_t {
            if (!id || !textureRayHits)
                return 0;
            const auto used = rayTextureIds.begin() + rayTextureCount;
            const auto found = std::find(rayTextureIds.begin(), used, id);
            if (found != used)
                return static_cast<uint32_t>(found - rayTextureIds.begin()) + 1u;
            if (rayTextureCount == rayTextureIds.size())
                return 0;
            rayTextureIds[rayTextureCount] = id;
            rayTextures[rayTextureCount++] = device->textures[id].texture;
            return static_cast<uint32_t>(rayTextureCount);
        };
#endif
        for (const auto& mesh : visible) {
            const auto& draw = *mesh.draw;
            const auto& slot = device->buffers[draw.vertexBuffer];
            if (slot.ocean || slot.skin || slot.streamed)
                continue;
            if (!WaterDraw(draw) && draw.alphaMode == 1 && draw.texture &&
                !device->textures[draw.texture].fullyOpaque)
                continue;
            uint32_t materialTextures = 0;
#if defined(DIRECT3D12)
            if (draw.alphaMode <= 1 && !WaterDraw(draw)) {
                const uint32_t base = rayTexture(draw.texture);
                const uint32_t emissive = rayTexture(draw.emissiveTexture);
                const uint32_t roughness = rayTexture(draw.roughnessTexture);
                const auto& baseTexture =
                    device->textures[draw.texture ? draw.texture : device->whiteTexture];
                materialTextures = base | (emissive << 8) | (roughness << 16) |
                                   ((draw.sampling & 1u) << 24) |
                                   (uint32_t(baseTexture.nearest) << 25);
            }
#endif
            rayDraws.push_back(
                {&draw, slot.buffer, device->buffers[draw.indexBuffer].buffer,
                 draw.texture ? device->textures[draw.texture].rayTint.data() : nullptr,
                 draw.emissiveTexture ? device->textures[draw.emissiveTexture].rayTint.data()
                                      : nullptr,
                 materialTextures});
        }
        const auto instanceSlot = device->frameSlot * LuxForgeDevice::kMaxScenePasses + pass;
        auto result =
            BuildForgeRayScene(device->rayTracing, cmd, thisFrame, device->completedFrames,
                               instanceSlot, rayDraws.data(), rayDraws.size(), device->frameStats);
        device->frameStats.accelerationStructureBuilds += result.builds;
        device->frameStats.rayInstanceBufferAllocations += result.instanceBufferAllocations;
        device->frameStats.rayInstanceBufferReuses += result.instanceBufferReuses;
        if (rayFog)
            fogRays = result.scene;
        bool diffuseReady = false;
        bool rayPipelinesReady = true;
        RayMaterialVariants rayVariants{surfaceRays ? blendVariants : 0};
#if defined(DIRECT3D12)
        if (result.scene && rayShading && rayVariants.general)
            rayVariants = PrepareRayBlends(device, drawList);
        std::future<bool> overlayJob;
        if (result.scene && rayShading && (effects & 8u) && scene->rayDenoiser && opaqueEnd &&
            scene->rayOptions[3] > 0.f && (temporal || (trackMotion && dlss))) {
            const char* spatial = (std::getenv)("LUX_FORGE_DIAG_DISABLE_DIFFUSE_HISTORY");
            if (!spatial || std::strcmp(spatial, "1") != 0) {
                // Both overlay caches are independent of the two history libraries.
                if (blendVariants && !device->diffuseTemporal.attempted) {
                    try {
                        overlayJob = std::async(std::launch::async, [device, rayVariants] {
#if defined(LUX_FORGE_TESTING)
                            ++g_RayPipelineJobs;
#endif
                            return CreateRayMaterialPipelines(device, rayVariants);
                        });
                    } catch (const std::exception&) {
                        // The synchronous path below also covers worker allocation failure.
                    }
                }
                diffuseReady =
                    PrepareRayTemporal(device, device->diffuseTemporal, opaqueVariants,
                                       "luxscene_diffuse_temporal.frag", "diffuse-temporal");
            }
        }
#endif
        const bool waterReady =
            result.scene && rayShading && waterRays && pass == 0 &&
            scene->waterReflectionTemporal && (effects & 128u) &&
            PrepareRayTemporal(device, device->waterTemporal, waterVariants,
                               "luxscene_water_temporal.frag", "water-temporal");
#if defined(DIRECT3D12)
        // Join before any fallback can touch the same scene-ray cache or pipeline array.
        if (overlayJob.valid()) {
            try {
                rayPipelinesReady = overlayJob.get();
                rayVariants = {};
            } catch (const std::exception&) {
                rayPipelinesReady = false;
            }
        }
#endif
        if (surfaceRays && !diffuseReady)
            rayVariants.general |= opaqueVariants;
        if (waterRays && !waterReady)
            rayVariants.general |= waterVariants;
        if (result.scene && rayShading && rayPipelinesReady &&
            CreateRayMaterialPipelines(device, rayVariants)) {
            uint32_t activeEffects = effects;
#if defined(VULKAN) && defined(ENABLE_RAYTRACING)
            const bool denoise = scene->rayDenoiser && (effects & (2u | 8u | 32u));
            auto* restir = (effects & 48u) || denoise
                               ? DispatchRestir(device, *input, pass, result, environment.maps[2])
                               : nullptr;
            if (!restir)
                activeEffects &= ~48u;
            else if (denoise)
                activeEffects |= 256u;
            auto* cascade =
                cascades ? RenderRadianceCascades(device, *scene, pass, result) : nullptr;
            if (cascade)
                activeEffects |= 64u;
            Buffer* restirLighting = restir ? restir : result.instances;
            Buffer* cascadeLighting = cascade ? cascade : result.instances;
#else
            if (scene->rayDenoiser && (effects & 8u) && scene->rayOptions[3] > 0.f && opaqueEnd) {
                activeEffects |= LUX_DXR_DIFFUSE_FILTER;
                ++device->frameStats.rayDenoiserPasses;
            }
            Buffer* restirLighting = result.instances;
            Buffer* cascadeLighting = result.instances;
#endif
            uint32_t shaderEffects = activeEffects;
#if defined(DIRECT3D12)
            if (scene->rayDenoiser && (effects & 2u))
                shaderEffects |= LUX_DXR_SPECULAR_FILTER;
            // A changing sampling phase must not invalidate water reflection history.
            if ((activeEffects & LUX_DXR_DIFFUSE_FILTER) && (temporal || (trackMotion && dlss)))
                shaderEffects |= static_cast<uint32_t>((thisFrame - 1) % 256) << 11u;
#endif
            const float encodedEffects = static_cast<float>(shaderEffects);
            std::memcpy(sceneUniforms + offsetof(LuxSceneData, rayOptions), &encodedEffects,
                        sizeof encodedEffects);
            DescriptorDataRange range = {pass * LuxForgeDevice::kSceneStride,
                                         LuxForgeDevice::kSceneStride, 0};
            auto* rayParams = params + commonDescriptors;
            rayParams[0].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gScene);
            rayParams[0].ppBuffers = &device->sceneUniforms[device->frameSlot];
            rayParams[0].pRanges = &range;
            rayParams[1].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gRayScene);
            rayParams[1].ppAccelerationStructures = &result.scene;
            rayParams[2].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gRayInstances);
            rayParams[2].ppBuffers = &result.instances;
            rayParams[3].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gRayTriangles);
            rayParams[3].ppBuffers = &result.triangles;
            rayParams[4].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gRestirLighting);
            rayParams[4].ppBuffers = &restirLighting;
            rayParams[5].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gCascadeIrradiance);
            rayParams[5].ppBuffers = &cascadeLighting;
            auto* previousLighting = device->textures[device->whiteTexture].texture;
            auto* previousGuide = previousLighting;
            rayParams[6].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gPreviousRayLighting);
            rayParams[6].ppTextures = &previousLighting;
            rayParams[7].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gPreviousRayGuide);
            rayParams[7].ppTextures = &previousGuide;
#if defined(DIRECT3D12)
            diffuseTemporal = diffuseReady;
            if (diffuseTemporal &&
                PrepareDiffuseHistory(device, *scene, thisFrame, sceneUniforms)) {
                const auto& state = device->diffuseTemporal;
                previousLighting = state.lighting[state.index].target->pTexture;
                previousGuide = state.guide[state.index].target->pTexture;
            }
            rayParams[8].mIndex = SRT_RES_IDX(LuxRaySceneSrt, Persistent, gRayMaterialTextures);
            rayParams[8].ppTextures = rayTextures.data();
            rayParams[8].mCount = static_cast<uint32_t>(rayTextures.size());
#endif
            const bool sharedSet = device->raySceneSet == device->sceneSet;
            if (!sharedSet) {
                setSurface(entry, device->raySceneSet);
                if (water)
                    setSurface(waterEntry, device->raySceneSet);
            }
            const auto writeRayInputs = [&](uint32_t index) {
                updateDescriptorSet(device->renderer, index, device->raySceneSet,
                                    sharedSet ? rayDescriptors : commonDescriptors + rayDescriptors,
                                    sharedSet ? rayParams : params);
            };
            textures[5] = textures[6] = environment.maps[3];
            writeRayInputs(entry);
            if (water) {
                textures[5] = device->hdr.target->pTexture;
                textures[6] = device->sceneDepth.target->pTexture;
                previousLighting = previousGuide = device->textures[device->whiteTexture].texture;
                if (waterReady) {
                    PrepareWaterTemporalFrame(device, *scene, thisFrame, activeEffects,
                                              sceneUniforms, waterTemporal);
                    if (waterTemporal.historyValid) {
                        const auto& state = device->waterTemporal;
                        previousLighting = state.lighting[state.index].target->pTexture;
                        previousGuide = state.guide[state.index].target->pTexture;
                    }
                }
                writeRayInputs(waterEntry);
            }
            rayTracing = pointShadows || (activeEffects & ~waterOnlyEffects) != 0;
            waterRayTracing = water && (activeEffects & (1u | waterOnlyEffects)) != 0;
            device->frameStats.rayTracedPasses += rayTracing || waterRayTracing ? 1u : 0u;
        }
    }
#endif
    // The screen snapshot can still need raster color even when the main pass uses rays.
    uint32_t rasterVariants = rayTracing ? 0 : opaqueVariants | blendVariants;
    if (screenSnapshot && !captureVariants)
        rasterVariants |= opaqueVariants;
    if (!waterRayTracing)
        rasterVariants |= waterVariants;
    if (rasterVariants &&
        !CreateMaterialPipelines(device, material, device->shaderScene, device->materialPipelines,
                                 "scene", 1, rasterVariants))
        return Fail(device, "Material pipeline could not be created");

    const ScenePass recording{device, cmd, drawList, firstDraw, thisFrame};
    if (shadows) {
        TrackVirtualShadowPages(device, *scene, visible, shadowPlan, temporal);
        DrawShadowPass(recording, entry, shadowPlan);
    }
    {
        const GpuStageTiming timing(device, cmd, GpuTimingStage::SceneColor);
        bool reuseDepth = false;
        if (screenSnapshot) {
            DrawHdrPass(recording, captureEntry, false, true, false, device->screen.color,
                        device->screen.depth, captureVariants);
#if defined(DIRECT3D12)
            if (rayTracing) {
                Transition(cmd, device->screen.depth, RESOURCE_STATE_COPY_SOURCE);
                Transition(cmd, device->sceneDepth, RESOURCE_STATE_COPY_DEST);
                cmd->mDx.pCmdList->CopyResource(
                    device->sceneDepth.target->pTexture->mDx.pResource,
                    device->screen.depth.target->pTexture->mDx.pResource);
                reuseDepth = true;
                ++device->frameStats.rayDepthReusePasses;
            }
#endif
            Transition(cmd, device->screen.depth, RESOURCE_STATE_SHADER_RESOURCE);
            if (hierarchy)
                BuildDepthHierarchy(device, cmd, pass, thisFrame);
        }
        DrawHdrPass(recording, entry, scene->options[3] > 0.5f, water || compositeBlend, rayTracing,
                    device->hdr, device->sceneDepth, nullptr, diffuseTemporal, reuseDepth);
    }
    if (water) {
        const GpuStageTiming timing(device, cmd, GpuTimingStage::Composite);
        DrawWaterPass(recording, waterEntry, waterRayTracing, rayTracing, compositeBlend,
                      waterTemporal);
        if (waterTemporal.active)
            RecordWaterTemporal(device, *scene, thisFrame, waterTemporal);
    }

    Texture* resolved = nullptr;
    const bool fogEnabled = scene->fogColorDensity[3] > 0 || scene->fogMedia[3] > 0;
    bool fogBeforeUpscale = false;
    if (trackMotion) {
        const GpuStageTiming timing(device, cmd, GpuTimingStage::Temporal);
        auto& currentColor = water ? device->waterHdr : device->hdr;
        auto& currentDepth = water ? device->waterDepth : device->sceneDepth;
        DrawObjectMotion(device, cmd, *scene, currentDepth, visible, firstDraw, entry, thisFrame);
        bool validView = false;
        const bool taaHistory =
            WriteTemporalConstants(device, *scene, jitter, thisFrame, water, &validView);
        resolved = currentColor.target->pTexture;
#ifdef LUX_FORGE_NVIDIA_DLSS
        if (dlss) {
            auto& fogTarget = device->dlss.fogColor;
            if (fogEnabled &&
                (fogTarget.target ||
                 AddSceneTarget(device, fogTarget, device->width, device->height, kHdrFormat, 8,
                                "LuxForge DLSS fog HDR")) &&
                RenderFog(device, *scene, pass, water, shadows, fogRays, shadowPlan.packed.data(),
                          resolved, &fogTarget)) {
                resolved = fogTarget.target->pTexture;
                fogBeforeUpscale = true;
            }
            Texture* waterResponse =
                waterTemporal.active
                    ? device->waterTemporal.lighting[waterTemporal.output].target->pTexture
                    : nullptr;
            if (auto* output = ResolveDlss(device, cmd, *scene, resolved, currentDepth,
                                           water ? &device->sceneDepth : nullptr, jitter, validView,
                                           thisFrame, waterResponse))
                resolved = output;
        }
#endif
        auto* composite = (compositeBlend || debugTemporal) && !blur
                              ? (water ? &device->hdr : &device->temporal.overlay)
                              : nullptr;
        if (temporal)
            resolved = ResolveTemporal(device, cmd, currentColor, currentDepth,
                                       water ? &device->sceneDepth : nullptr, composite, taaHistory,
                                       thisFrame);
        if (blur) {
            resolved = BlurMotion(device, cmd, resolved ? resolved : currentColor.target->pTexture,
                                  currentDepth, thisFrame);
            if (compositeBlend)
                composite = &device->temporal.blurred;
        }
        if (composite) {
            Transition(cmd, *composite, RESOURCE_STATE_RENDER_TARGET);
            if (!debugTemporal || scene->temporalDebugView == 5u)
                DrawResolvedOverlays(recording, entry, currentDepth, *composite, rayTracing);
            else
                Transition(cmd, *composite, RESOURCE_STATE_SHADER_RESOURCE);
            composite->lastUsedFrame = thisFrame;
            resolved = composite->target->pTexture;
        }
        SaveTemporalView(device, *scene, jitter, thisFrame);
    }

#ifdef LUX_FORGE_NVIDIA_DLSS
    if (dlss && !resolved)
        resolved = (water ? device->waterHdr : device->hdr).target->pTexture;
    rasterSize.Restore();
#endif
    // Tone mapping onto the swap chain (keeps its contents and the main depth buffer).
    const GpuStageTiming timing(device, cmd, GpuTimingStage::Post);
    const bool fogSpatialAA = fogEnabled && (static_cast<uint32_t>(scene->options[2]) & 2u);
    const bool postEnabled =
        fogSpatialAA || scene->postEffects[0] > 0 || scene->postEffects[2] > 0 ||
        scene->physicalCocFraction > 0 || scene->autoExposure > 0 || scene->localExposure > 0 ||
        scene->lensFlareStrength > 0 ||
        std::any_of(std::begin(scene->optics), std::end(scene->optics),
                    [](float v) { return v != 0; }) ||
        ((scene->gradingTexture || scene->gradingTextureB) && scene->gradingStrength > 0) ||
        scene->gradeControls[3] > 0 || scene->meterResponse[2] != 0 || scene->postDebugView != 0;
    uint32_t postLevels = 0;
    if (postEnabled && PreparePost(device, *scene, pass, postLevels)) {
        auto* fogTarget = fogEnabled && !dlss ? &device->post.fogColor : nullptr;
        auto& color = water ? device->waterHdr : device->hdr;
        auto& depth = water ? device->waterDepth : device->sceneDepth;
        Texture* source = resolved ? resolved : color.target->pTexture;
        if (fogTarget && RenderFog(device, *scene, pass, water, shadows, fogRays,
                                   shadowPlan.packed.data(), resolved, fogTarget))
            source = fogTarget->target->pTexture;
        RenderPost(device, *scene, pass, postLevels, source, depth);
    } else if (dlss || fogBeforeUpscale ||
               !RenderFog(device, *scene, pass, water, shadows, fogRays, shadowPlan.packed.data(),
                          resolved)) {
        textures[5] =
            resolved ? resolved : (water ? device->waterHdr : device->hdr).target->pTexture;
        textures[6] = environment.maps[3];
        updateDescriptorSet(device->renderer, toneEntry, device->sceneSet, commonDescriptors,
                            params);
        DrawTonePass(recording, toneEntry);
    }
    if (drawn)
        *drawn = static_cast<uint32_t>(visible.size());
    return 1;
}

const LuxForgeApi g_Api = {LUX_FORGE_API_VERSION,
                           Create,
                           Destroy,
                           GetInfo,
                           LastError,
                           BeginFrame,
                           Clear,
                           EndFrame,
                           Resize,
                           SetVSyncInterval,
                           WaitIdle,
                           RequestCapture,
                           ReadCapture,
                           FramesPresented,
                           DeviceLost,
                           Size,
                           CreateTexture,
                           DestroyTexture,
                           HasTexture,
                           DrawTriangles,
                           Stats,
                           CreateBuffer,
                           UpdateBuffer,
                           DestroyBuffer,
                           HasBuffer,
                           SetLighting,
                           DrawIndexed,
                           CreateEnvironment,
                           DestroyEnvironment,
                           RenderScene,
                           CreateOceanBuffer,
                           UpdateOceanBuffer,
                           CreateSkinBuffer,
                           UpdateSkinBuffer,
                           PrepareVisibility,
                           CreateSkinInstance};
} // namespace

extern "C" LUX_FORGE_EXPORT const LuxForgeApi* LuxForgeGetApi(void) {
    return &g_Api;
}

#if defined(LUX_FORGE_TESTING)
extern "C" LUX_FORGE_EXPORT void LuxForgeTestFailNextVisibility() {
    g_FailVisibility.store(true);
}

extern "C" LUX_FORGE_EXPORT void LuxForgeTestFailNextSwapChainCreation() {
    g_FailNextSwapChainCreation.store(true);
}

#if defined(DIRECT3D12)
extern "C" LUX_FORGE_EXPORT ID3D12Fence* LuxForgeTestHoldNextSlot(LuxForgeDevice* device,
                                                                  uint64_t* value) {
    if (!device || device->frameOpen || !value || !WaitIdle(device))
        return nullptr;
    auto& ring = device->cmdRing;
    const auto index = (ring.mPoolIndex + 1) % ring.mPoolCount;
    auto* fence = ring.pFences[index][0];
    *value = ++fence->mDx.mFenceValue;
    return fence->mDx.pFence;
}

extern "C" LUX_FORGE_EXPORT void LuxForgeTestFailNextSkinBatch() {
    g_FailSkinBatch.store(true);
}

extern "C" LUX_FORGE_EXPORT uint32_t LuxForgeTestSingleTargetPipelines() {
    return g_SingleTargetPipelines.load();
}

extern "C" LUX_FORGE_EXPORT void LuxForgeTestExhaustSceneSamplers() {
    g_ExhaustSceneSamplers.store(true);
}

extern "C" LUX_FORGE_EXPORT uint32_t LuxForgeTestDlssMotionBindings() {
    return g_DlssMotionBindings.load();
}

extern "C" LUX_FORGE_EXPORT uint32_t LuxForgeTestRayPipelineJobs() {
    return g_RayPipelineJobs.load();
}

extern "C" LUX_FORGE_EXPORT uint32_t LuxForgeTestMatteBlendDraws() {
    return g_MatteBlendDraws.load();
}

extern "C" LUX_FORGE_EXPORT void LuxForgeTestFailNextMatteBlend() {
    g_FailMatteBlend.store(true);
}

extern "C" LUX_FORGE_EXPORT void LuxForgeTestFailNextWaterHistory() {
    g_FailWaterHistory.store(true);
}

extern "C" LUX_FORGE_EXPORT void LuxForgeTestFailDeviceCheckAfterDepthTarget() {
    g_FailDeviceCheckAfterDepthTarget.store(true);
}
#endif

// Exercises the real Forge log callbacks and ABI counters without submitting invalid GPU work.
extern "C" LUX_FORGE_EXPORT void LuxForgeTestValidationLog(int warning) {
    if (warning < 0)
        LOGF(eERROR, "LuxForge diagnostic probe: unrelated application error");
    else
        LOGF(warning ? eWARNING : eERROR, "[VUID-LuxForge-Test] synthetic validation probe");
}
#endif
