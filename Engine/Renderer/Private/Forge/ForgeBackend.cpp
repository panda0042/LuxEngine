#include "ForgeBackend.hpp"

#include "ColorGradingCube.hpp"
#include "LuxForgeApi.h"
#include "Renderer3D/ShadowProjection.hpp"
#include <LuxEngine/Environment/EnvironmentMap.hpp>
#include <LuxEngine/Platform/Window.hpp>
#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <mutex>
#include <numbers>
#include <thread>
#include <type_traits>
#include <vector>

#if defined(__APPLE__)
#include <SDL3/SDL_metal.h>
#endif

namespace LuxEngine::Forge {
namespace {
const std::string SurfaceLostError = "The rendering window was closed";

std::array<float, 16> GpuMatrix(const Mat4& matrix) {
    std::array<float, 16> result;
    std::transform(std::begin(matrix.elements), std::end(matrix.elements), result.begin(),
                   [](double v) { return static_cast<float>(v); });
    return result;
}

void CopyMatrix(float* destination, const Mat4& matrix) {
    const auto packed = GpuMatrix(matrix);
    std::copy(packed.begin(), packed.end(), destination);
}
} // namespace

struct ForgeLibrary {
    SDL_SharedObject* module = nullptr;
#if defined(__APPLE__)
    SDL_MetalView metalView = nullptr;
#endif
    const LuxForgeApi* api = nullptr;
    LuxForgeDevice* device = nullptr;

    ~ForgeLibrary() {
        if (api && device)
            api->destroy(device);
#if defined(__APPLE__)
        if (metalView)
            SDL_Metal_DestroyView(metalView);
#endif
        if (module)
            SDL_UnloadObject(module);
    }
};

ForgeBackend::ForgeBackend() = default;

ForgeBackend::~ForgeBackend() {
    Shutdown();
}

bool ForgeBackend::Fail(GpuStatus status, const std::string& message) {
    lastFailure_ = status;
    lastError_ = message;
    if (status == GpuStatus::DeviceLost || status == GpuStatus::Error)
        status_ = status;
    return false;
}

bool ForgeBackend::Reject(const std::string& message) {
    lastError_ = message;
    return false;
}

bool ForgeBackend::ForgeFailure() {
    const std::string message =
        lib_ ? lib_->api->lastError(lib_->device) : "Forge backend not running";
    if (lib_ && lib_->api->deviceLost(lib_->device))
        return Fail(GpuStatus::DeviceLost, message);
    return Reject(message);
}

bool ForgeBackend::Initialize(Window& window, const GpuDeviceConfig& config) {
    Shutdown();
    auto lib = std::make_unique<ForgeLibrary>();
#if defined(_WIN32)
    constexpr const char* libraryName = "LuxForge.dll";
#elif defined(__APPLE__)
    constexpr const char* libraryName = "libLuxForge.dylib";
#else
    constexpr const char* libraryName = "libLuxForge.so";
#endif
    const char* base = SDL_GetBasePath();
    if (!base)
        return Fail(GpuStatus::Error, "The executable directory is unavailable");
    const std::string libraryPath = std::string(base) + libraryName;
    lib->module = SDL_LoadObject(libraryPath.c_str());
    if (!lib->module)
        return Fail(GpuStatus::Error,
                    "The Forge renderer could not be loaded: " + std::string(SDL_GetError()));
    const auto getApi =
        reinterpret_cast<LuxForgeGetApiFn>(SDL_LoadFunction(lib->module, "LuxForgeGetApi"));
    lib->api = getApi ? getApi() : nullptr;
    if (!lib->api || lib->api->version != LUX_FORGE_API_VERSION)
        return Fail(GpuStatus::Error, "The Forge renderer does not match this engine build");
    SDL_Window* sdl = window.GetNativeHandle();
    if (!sdl)
        return Fail(GpuStatus::Error, "The rendering window is unavailable");
    const auto properties = SDL_GetWindowProperties(sdl);
    LuxForgeInitDesc desc = {};
#if defined(_WIN32)
    desc.windowType = LUX_FORGE_WINDOW_WIN32;
    desc.nativeWindow =
        SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#elif defined(__APPLE__)
    (void)properties;
    lib->metalView = SDL_Metal_CreateView(sdl);
    desc.windowType = LUX_FORGE_WINDOW_METAL;
    desc.nativeWindow = lib->metalView;
#else
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver && std::strcmp(driver, "wayland") == 0) {
        desc.windowType = LUX_FORGE_WINDOW_WAYLAND;
        desc.nativeDisplay =
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        desc.nativeWindow =
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    } else {
        desc.windowType = LUX_FORGE_WINDOW_X11;
        desc.nativeDisplay =
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        desc.nativeWindowId = static_cast<uint64_t>(
            SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    }
#endif
    uint32 width = 0, height = 0;
    window.GetFramebufferSize(width, height);

    desc.width = width;
    desc.height = height;
    desc.framesInFlight = std::clamp(config.framesInFlight, 1u, 8u);
    desc.vsync = config.vsync ? 1 : 0;
    desc.validation = config.validation == GpuValidation::Off ? 0 : 1;
    desc.maxFrameVertexBytes = config.maxFrameVertexBytes;
    desc.disableRayInstancePool = config.disableRayInstancePool;
    desc.gpuTimeoutNs = config.gpuTimeoutNs;
    char error[512] = {};
    lib->device = lib->api->create(&desc, error, sizeof(error));
    if (!lib->device)
        return Fail(GpuStatus::Error, std::string("The Forge failed to start: ") + error);

    LuxForgeInfo forgeInfo = {};
    lib->api->getInfo(lib->device, &forgeInfo);
    info_ = {};
    info_.deviceName = forgeInfo.deviceName;
    info_.deviceType = std::string("The Forge / ") + forgeInfo.apiName;
    info_.framesInFlight = forgeInfo.framesInFlight;
    info_.validation = forgeInfo.validation != 0;
    info_.apiVersion = forgeInfo.apiVersion;
    info_.driverVersion = forgeInfo.driverVersion;
    info_.maxTextureSize = forgeInfo.maxTextureSize;
    info_.gpuTimestamps = forgeInfo.gpuTimestamps != 0;
    info_.rayTracing = forgeInfo.rayTracing != 0;
    info_.rayTracingCompute = info_.rayTracing && std::string_view(forgeInfo.apiName) == "Vulkan";
    info_.dlss = forgeInfo.dlss != 0;
    info_.maxVSyncInterval = forgeInfo.maxVSyncInterval;

    auto release = CreateRef<std::function<void()>>([this] { ReleaseSurface(); });
    window.TrackSurfaceRelease(release);
    lib_ = std::move(lib);
    surfaceRelease_ = std::move(release);
    window_ = &window;
    status_ = GpuStatus::Ready;
    lastError_.clear();
    frameStats_ = {};
    counters_ = {};
    return true;
}

void ForgeBackend::Shutdown() {
    surfaceRelease_.reset();
    textures_.clear();
    buffers_.clear();
    lib_.reset();
    window_ = nullptr;
    frameOpen_ = false;
    resizePending_ = false;
    if (status_ != GpuStatus::Uninitialized)
        status_ = GpuStatus::Uninitialized;
}

void ForgeBackend::ReleaseSurface() noexcept {
    Shutdown();
    status_ = lastFailure_ = GpuStatus::SurfaceLost;
}

bool ForgeBackend::Usable() const {
    return lib_ && lib_->device && status_ == GpuStatus::Ready;
}

GpuStatus ForgeBackend::GetStatus() const {
    return status_;
}

GpuStatus ForgeBackend::GetLastFailure() const {
    return lastFailure_;
}

const std::string& ForgeBackend::GetLastError() const {
    return status_ == GpuStatus::SurfaceLost ? SurfaceLostError : lastError_;
}

const GpuDeviceInfo& ForgeBackend::GetInfo() const {
    return info_;
}

GpuFrameStats ForgeBackend::GetFrameStats() const {
    auto frame = frameStats_;
    if (frameOpen_)
        CollectFrameStats(frame);
    return frame;
}

void ForgeBackend::CollectFrameStats(GpuFrameStats& frame) const {
    LuxForgeStats stats = {};
    lib_->api->stats(lib_->device, &stats);
    frame.drawCalls = stats.drawCalls;
    frame.instancedDrawCalls = stats.instancedDrawCalls;
    frame.instancedObjects = stats.instancedObjects;
    frame.indirectDrawCalls = stats.indirectDrawCalls;
    frame.cullingCandidates = stats.cullingCandidates;
    frame.completedCullingCandidates = stats.completedCullingCandidates;
    frame.completedVisibleInstances = stats.completedVisibleInstances;
    frame.pipelineBinds = stats.pipelineBinds;
    frame.descriptorBinds = stats.descriptorBinds;
    frame.uniformBinds = stats.uniformBinds;
    frame.computeDispatches = stats.computeDispatches;
    frame.rayTracedPasses = stats.rayTracedPasses;
    frame.accelerationStructureBuilds = stats.accelerationStructureBuilds;
    frame.rayInstanceBufferAllocations = stats.rayInstanceBufferAllocations;
    frame.rayInstanceBufferReuses = stats.rayInstanceBufferReuses;
    frame.rayTriangleBufferAllocations = stats.rayTriangleBufferAllocations;
    frame.rayTriangleRangeReuses = stats.rayTriangleRangeReuses;
    frame.rayTriangleBudgetMisses = stats.rayTriangleBudgetMisses;
    frame.volumetricFogPasses = stats.volumetricFogPasses;
    frame.rayVolumetricFogPasses = stats.rayVolumetricFogPasses;
    frame.waterReflectionPasses = stats.waterReflectionPasses;
    frame.waterTemporalResolvePasses = stats.waterTemporalResolvePasses;
    frame.waterTemporalHistoryPasses = stats.waterTemporalHistoryPasses;
    frame.temporalResolvePasses = stats.temporalResolvePasses;
    frame.dlssPasses = stats.dlssPasses;
    frame.dlssRenderWidth = stats.dlssRenderWidth;
    frame.dlssRenderHeight = stats.dlssRenderHeight;
    frame.temporalHistoryPasses = stats.temporalHistoryPasses;
    frame.restirPasses = stats.restirPasses;
    frame.temporalRestirPasses = stats.temporalRestirPasses;
    frame.objectMotionDraws = stats.objectMotionDraws;
    frame.skinningDispatches = stats.skinningDispatches;
    frame.deformedMotionDraws = stats.deformedMotionDraws;
    frame.waterMotionDraws = stats.waterMotionDraws;
    frame.rayDenoiserPasses = stats.rayDenoiserPasses;
    frame.rayDiffuseResolvePasses = stats.rayDiffuseResolvePasses;
    frame.rayDiffuseHistoryPasses = stats.rayDiffuseHistoryPasses;
    frame.rayDepthReusePasses = stats.rayDepthReusePasses;
    frame.radianceCascadePasses = stats.radianceCascadePasses;
    frame.virtualShadowPages = stats.virtualShadowPages;
    frame.reusedShadowPages = stats.reusedShadowPages;
    frame.requestedShadowPages = stats.requestedShadowPages;
    frame.vertexBytes = stats.vertexBytes;
    frame.uploadBytes = stats.uploadBytes;
    frame.cpuWaitMs = stats.cpuWaitMs;
    frame.uploadWaitMs = stats.uploadWaitMs;
    frame.uploadCpuMs = stats.uploadCpuMs;
    frame.gpuTimingFrame = stats.gpuTimingFrame;
    frame.gpuTimeMs = stats.gpuTimeMs;
    frame.gpuShadowTimeMs = stats.gpuShadowTimeMs;
    frame.gpuSceneColorTimeMs = stats.gpuSceneColorTimeMs;
    frame.gpuCompositeTimeMs = stats.gpuCompositeTimeMs;
    frame.gpuTemporalTimeMs = stats.gpuTemporalTimeMs;
    frame.gpuPostTimeMs = stats.gpuPostTimeMs;
}

GpuDeviceCounters ForgeBackend::GetCounters() const {
    auto counters = counters_;
    if (lib_ && lib_->device) {
        LuxForgeStats stats = {};
        lib_->api->stats(lib_->device, &stats);
        counters.swapchainRecreations = stats.swapchainRecreations;
        counters.validationErrors = stats.validationErrors;
        counters.validationWarnings = stats.validationWarnings;
    }
    return counters;
}

GpuMemoryStats ForgeBackend::GetMemoryStats() const {
    GpuMemoryStats memory;
    if (lib_ && lib_->device) {
        LuxForgeStats stats = {};
        lib_->api->stats(lib_->device, &stats);
        memory.liveTextures = stats.liveTextures;
        memory.liveBuffers = stats.liveBuffers;
        memory.pendingDestructions = stats.pendingDeletes;
        memory.allocationBytes = stats.sceneBytes + stats.textureBytes + stats.bufferBytes;
    }
    return memory;
}

GpuDevice::FrameStart ForgeBackend::BeginFrame() {
    if (!Usable())
        return GpuDevice::FrameStart::Error;
    if (frameOpen_) {
        Reject("BeginFrame called while a frame is open");
        return GpuDevice::FrameStart::Error;
    }
    // DXGI flip-model swap chains never report "out of date", so follow the window size here.
    if (window_) {
        uint32 width = 0, height = 0;
        window_->GetFramebufferSize(width, height);
        if (width == 0 || height == 0 || window_->IsMinimized()) {
            ++counters_.framesSkipped;
            return GpuDevice::FrameStart::Skipped;
        }
        uint32_t currentWidth = 0, currentHeight = 0;
        lib_->api->size(lib_->device, &currentWidth, &currentHeight);
        if (resizePending_ || width != currentWidth || height != currentHeight) {
            if (!lib_->api->resize(lib_->device, width, height)) {
                ForgeFailure();
                return GpuDevice::FrameStart::Error;
            }
            resizePending_ = false;
        }
    }
    const int start = lib_->api->beginFrame(lib_->device);
    if (start == LUX_FORGE_FRAME_TIMEOUT) {
        Fail(GpuStatus::Timeout, lib_->api->lastError(lib_->device));
        return GpuDevice::FrameStart::Error;
    }
    if (start == LUX_FORGE_FRAME_ERROR) {
        ForgeFailure();
        return GpuDevice::FrameStart::Error;
    }
    if (start == LUX_FORGE_FRAME_SKIPPED) {
        ++counters_.framesSkipped;
        return GpuDevice::FrameStart::Skipped;
    }
    if (lastFailure_ == GpuStatus::Timeout) {
        lastFailure_ = GpuStatus::Ready;
        lastError_.clear();
    }
    frameOpen_ = true;
    const uint64 index = frameStats_.frameIndex + 1;
    frameStats_ = {};
    frameStats_.frameIndex = index;
    return GpuDevice::FrameStart::Ready;
}

bool ForgeBackend::Clear(float r, float g, float b, float a) {
    if (!Usable())
        return false;
    if (!frameOpen_)
        return Reject("Clear called outside a frame");
    return lib_->api->clear(lib_->device, r, g, b, a) != 0 || ForgeFailure();
}

static_assert(std::is_standard_layout_v<RenderVertex>);
static_assert(sizeof(RenderVertex) == sizeof(LuxForgeVertex));
static_assert(alignof(RenderVertex) == alignof(LuxForgeVertex));
static_assert(offsetof(RenderVertex, position) == offsetof(LuxForgeVertex, position));
static_assert(offsetof(RenderVertex, uv) == offsetof(LuxForgeVertex, uv));
static_assert(offsetof(RenderVertex, color) == offsetof(LuxForgeVertex, color));
static_assert(offsetof(RenderVertex, normal) == offsetof(LuxForgeVertex, normal));
static_assert(offsetof(RenderVertex, uvBounds) == offsetof(LuxForgeVertex, uvBounds));

bool ForgeBackend::DrawTexturedTriangles(std::span<const RenderVertex> vertices,
                                         const Mat4& viewProjection, uint64 texture, bool depth) {
    if (!Usable())
        return false;
    if (!frameOpen_)
        return Reject("DrawTriangles called outside a frame");
    if (vertices.empty() || vertices.size() % 3 != 0 || vertices.size() > 0xFFFFFFFFu)
        return Reject("DrawTriangles needs a non-empty triangle list");
    if (texture && !textures_.count(texture))
        return Reject("DrawTriangles with a texture that is not live");
    if (!lib_->api->drawTriangles(
            lib_->device, reinterpret_cast<const LuxForgeVertex*>(vertices.data()),
            static_cast<uint32_t>(vertices.size()), GpuMatrix(viewProjection).data(),
            static_cast<uint32_t>(texture), depth ? 1 : 0))
        return ForgeFailure();
    return true;
}

bool ForgeBackend::SetLighting(const GpuLighting& lighting) {
    if (!Usable())
        return false;
    if (!frameOpen_)
        return Reject("SetLighting called outside a frame");
    lighting_ = lighting;
    lightPoints_.assign(lighting.points.begin(), lighting.points.end());
    lighting_.points = lightPoints_;
    LuxForgePointLight points[16] = {};
    const size_t count = std::min<size_t>(lighting.points.size(), 16);
    for (size_t i = 0; i < count; ++i) {
        const GpuPointLight& p = lighting.points[i];
        points[i] = {{static_cast<float>(p.position.x), static_cast<float>(p.position.y),
                      static_cast<float>(p.position.z)},
                     p.radius,
                     {static_cast<float>(p.color.x), static_cast<float>(p.color.y),
                      static_cast<float>(p.color.z)},
                     p.intensity,
                     p.castsShadow ? 1u : 0u,
                     {static_cast<float>(p.direction.x), static_cast<float>(p.direction.y),
                      static_cast<float>(p.direction.z), p.outerConeCos},
                     {p.innerConeCos, p.inverseSquare ? 1.f : 0.f, 0.f, 0.f}};
    }
    LuxForgeLighting desc = {};
    desc.direction[0] = lighting.direction.x, desc.direction[1] = lighting.direction.y,
    desc.direction[2] = lighting.direction.z;
    desc.color[0] = lighting.color.x, desc.color[1] = lighting.color.y,
    desc.color[2] = lighting.color.z;
    desc.intensity = lighting.intensity;
    desc.camera[0] = lighting.camera.x, desc.camera[1] = lighting.camera.y,
    desc.camera[2] = lighting.camera.z;
    desc.pbr = lighting.pbr ? 1 : 0;
    desc.pointCount = static_cast<uint32_t>(count);
    desc.points = points;
    return lib_->api->setLighting(lib_->device, &desc) != 0 || ForgeFailure();
}

bool ForgeBackend::DrawIndexed(uint64 vertexBuffer, uint64 indexBuffer, uint32 indexCount,
                               const Mat4& viewProjection, const Mat4& model, const Vec4& albedo,
                               uint64 texture, float metallic, float roughness, bool pbr) {
    if (!Usable())
        return false;
    if (!frameOpen_)
        return Reject("DrawIndexed called outside a frame");
    if (!buffers_.count(vertexBuffer) || !buffers_.count(indexBuffer))
        return Reject("DrawIndexed with a buffer that is not live");
    if (texture && !textures_.count(texture))
        return Reject("DrawIndexed with a texture that is not live");
    const float colour[4] = {albedo.x, albedo.y, albedo.z, albedo.w};
    if (!lib_->api->drawIndexed(lib_->device, static_cast<uint32_t>(vertexBuffer),
                                static_cast<uint32_t>(indexBuffer), indexCount,
                                GpuMatrix(viewProjection).data(), GpuMatrix(model).data(), colour,
                                static_cast<uint32_t>(texture), metallic, roughness, pbr ? 1 : 0))
        return ForgeFailure();
    return true;
}

bool ForgeBackend::EndFrame() {
    if (!Usable())
        return false;
    if (!frameOpen_)
        return Reject("EndFrame called without BeginFrame");
    frameOpen_ = false;
    const bool submitted = lib_->api->endFrame(lib_->device) != 0;
    CollectFrameStats(frameStats_);
    if (!submitted)
        return ForgeFailure();
    ++counters_.framesSubmitted;
    ++counters_.submissions;
    frameStats_.submissions = 1;
    return true;
}

bool ForgeBackend::SetVSyncInterval(uint32 interval) {
    if (!Usable())
        return false;
    if (frameOpen_)
        return Reject("SetVSyncInterval called during a frame");
    if (interval > info_.maxVSyncInterval)
        return Reject("VSync interval is not supported by the backend");
    return lib_->api->setVSync(lib_->device, static_cast<int>(interval)) != 0 || ForgeFailure();
}

void ForgeBackend::NotifyResize() {
    resizePending_ = true;
}

bool ForgeBackend::FlushUploads() {
    return Usable();
}

bool ForgeBackend::WaitIdle() {
    if (!Usable())
        return false;
    if (frameOpen_)
        return Reject("WaitIdle called during a frame");
    return lib_->api->waitIdle(lib_->device) != 0 || ForgeFailure();
}

bool ForgeBackend::RequestFrameCapture() {
    return Usable() && lib_->api->requestCapture(lib_->device) != 0;
}

bool ForgeBackend::ReadFrameCapture(GpuFrameCapture& capture) {
    if (!Usable())
        return false;
    uint32_t width = 0, height = 0;
    size_t size = 0;
    if (!lib_->api->readCapture(lib_->device, &width, &height, nullptr, 0, &size))
        return ForgeFailure();
    capture.rgba.resize(size);
    if (!lib_->api->readCapture(lib_->device, &width, &height, capture.rgba.data(), size, &size))
        return ForgeFailure();
    capture.width = width;
    capture.height = height;
    if (!frameOpen_)
        CollectFrameStats(frameStats_);
    return true;
}

bool ForgeBackend::CreateBuffer(BufferType type, uint32 sizeBytes, uint64& handle) {
    if (!Usable())
        return false;
    int forgeType = LUX_FORGE_BUFFER_VERTEX;
    switch (type) {
    case BufferType::Vertex:
        forgeType = LUX_FORGE_BUFFER_VERTEX;
        break;
    case BufferType::Index:
        forgeType = LUX_FORGE_BUFFER_INDEX;
        break;
    case BufferType::Uniform:
        forgeType = LUX_FORGE_BUFFER_UNIFORM;
        break;
    case BufferType::Storage:
        forgeType = LUX_FORGE_BUFFER_STORAGE;
        break;
    case BufferType::StreamVertex:
        forgeType = LUX_FORGE_BUFFER_STREAM_VERTEX;
        break;
    default:
        return Reject("Unknown GPU buffer type");
    }
    const uint32_t id = lib_->api->createBuffer(lib_->device, forgeType, sizeBytes);
    if (!id)
        return ForgeFailure();
    handle = id;
    buffers_.insert(handle);
    return true;
}

bool ForgeBackend::CreateOceanBuffer(uint32 resolution, std::span<const float> modes,
                                     float patchLength, float foamThreshold, float foamSoftness,
                                     float foamHalfLifeSeconds, uint64& handle) {
    if (!Usable() || modes.size() != static_cast<size_t>(resolution) * resolution * 8)
        return false;
    const auto id =
        lib_->api->createOceanBuffer(lib_->device, resolution, modes.data(), patchLength,
                                     foamThreshold, foamSoftness, foamHalfLifeSeconds);
    if (!id)
        return ForgeFailure();
    handle = id;
    buffers_.insert(handle);
    return true;
}

bool ForgeBackend::CreateSkinBuffer(uint32 vertices, uint32 bones, std::span<const float> seed,
                                    uint64& handle) {
    if (!Usable() || seed.size() % 4 || seed.size() / 4 > UINT32_MAX)
        return false;
    const auto id = lib_->api->createSkinBuffer(lib_->device, vertices, bones, seed.data(),
                                                uint32(seed.size() / 4));
    if (!id)
        return false;
    buffers_.insert(id);
    handle = id;
    return true;
}

bool ForgeBackend::CreateSkinInstance(uint64 source, uint64& handle) {
    if (!Usable() || !buffers_.count(source))
        return false;
    const auto id = lib_->api->createSkinInstance(lib_->device, uint32(source));
    if (!id)
        return false;
    buffers_.insert(id);
    handle = id;
    return true;
}

bool ForgeBackend::UpdateSkinBuffer(uint64 handle, std::span<const float> palette) {
    return Usable() && frameOpen_ && buffers_.count(handle) && palette.size() % 16 == 0 &&
           lib_->api->updateSkinBuffer(lib_->device, uint32(handle), palette.data(),
                                       uint32(palette.size() / 16));
}

bool ForgeBackend::UpdateOceanBuffer(uint64 handle, float timeSeconds) {
    if (!Usable())
        return false;
    if (!frameOpen_ || !buffers_.count(handle))
        return Reject("Updating an ocean requires a live mesh and an open frame");
    return lib_->api->updateOceanBuffer(lib_->device, static_cast<uint32_t>(handle), timeSeconds) !=
               0 ||
           ForgeFailure();
}

bool ForgeBackend::UpdateBuffer(uint64 handle, const void* data, uint32 sizeBytes,
                                uint32 offsetBytes) {
    if (!Usable())
        return false;
    if (!buffers_.count(handle))
        return Reject("UpdateBuffer on a buffer that is not live");
    return lib_->api->updateBuffer(lib_->device, static_cast<uint32_t>(handle), data, sizeBytes,
                                   offsetBytes) != 0 ||
           ForgeFailure();
}

void ForgeBackend::DestroyBuffer(uint64 handle) {
    if (!lib_ || !buffers_.erase(handle))
        return;
    lib_->api->destroyBuffer(lib_->device, static_cast<uint32_t>(handle));
}

bool ForgeBackend::HasBuffer(uint64 handle) const {
    return buffers_.count(handle) != 0;
}

bool ForgeBackend::CreateTexture(uint32 width, uint32 height,
                                 std::span<const void* const> mipPixels, TextureFilter filter,
                                 TextureColorSpace colorSpace, uint64& handle) {
    if (!Usable())
        return false;
    const uint32_t id = lib_->api->createTexture(
        lib_->device, width, height, mipPixels.data(), filter == TextureFilter::Nearest ? 1 : 0,
        colorSpace == TextureColorSpace::Srgb ? 1 : 0, static_cast<uint32>(mipPixels.size()));
    if (!id)
        return ForgeFailure();
    handle = id;
    textures_.insert(handle);
    return true;
}

void ForgeBackend::DestroyTexture(uint64 handle) {
    if (!lib_ || !textures_.erase(handle))
        return;
    lib_->api->destroyTexture(lib_->device, static_cast<uint32_t>(handle));
}

bool ForgeBackend::HasTexture(uint64 handle) const {
    return textures_.count(handle) != 0;
}

namespace {
// Background preparation of an environment map. The worker thread owns the job through a
// shared_ptr, so a renderer that goes away just abandons it and never waits (issue #38).
struct EnvironmentJob {
    std::string path;
    uint64 revision = 0;
    uint32 faceSize = 0;
    std::atomic<bool> done{false};
    std::shared_ptr<EnvironmentData> data;
};

std::shared_ptr<EnvironmentJob> RequestEnvironment(const std::string& path, uint64 revision,
                                                   uint32 faceSize, GpuDeviceCounters& counters) {
    static std::mutex mutex;
    static std::array<std::weak_ptr<EnvironmentJob>, 2> slots;
    std::lock_guard lock(mutex);
    auto available = slots.end();
    for (auto it = slots.begin(); it != slots.end(); ++it) {
        auto job = it->lock();
        if (job && job->path == path && job->revision == revision && job->faceSize == faceSize)
            return job;
        if (!job || (available == slots.end() && job->done.load(std::memory_order_acquire)))
            available = it;
    }
    if (available == slots.end())
        return {};
    auto job = std::make_shared<EnvironmentJob>();
    job->path = path;
    job->revision = revision;
    job->faceSize = faceSize;
    std::thread([job] {
        try {
            job->data = job->faceSize ? EnvironmentData::PrepareReflection(job->path, job->faceSize)
                                      : EnvironmentData::Prepare(job->path);
        } catch (...) {
            job->data.reset();
        }
        job->done.store(true, std::memory_order_release);
    }).detach();
    *available = job;
    ++counters.environmentPreparations;
    return job;
}

struct SceneEnvironment {
    bool Matches(const std::string& path) const {
        return handle != 0 && activePath == path;
    }

    uint32 handle = 0;
    std::shared_ptr<EnvironmentJob> job;
    std::string requestedPath, activePath, error;
    uint64 requestedRevision = UINT64_MAX, activeRevision = UINT64_MAX;
    uint32 requestedFaceSize = 0;
    bool attempted = false;
    double preparationMs = 0;
};

std::atomic<uint64> nextTemporalView{1};

LuxForgeEnvironmentImage ToForge(const EnvironmentImage& image) {
    return {image.size, image.levels, image.layers, image.pixels.data(),
            static_cast<uint64_t>(image.pixels.size())};
}

void Copy4(float* out, const Vec4& v) {
    out[0] = v.x, out[1] = v.y, out[2] = v.z, out[3] = v.w;
}
} // namespace

// Port of Vk::Scene3DRenderer onto LuxForge.dll's renderScene: the engine computes the scene
// constants exactly like the Vulkan backend, the DLL records the passes.
class ForgeScene3DRenderer final : public Rhi::Scene3DRenderer {
public:
    explicit ForgeScene3DRenderer(ForgeBackend& backend)
        : backend_(&backend), library_(backend.lib_) {}

    ~ForgeScene3DRenderer() override {
        if (auto lib = Library()) {
            lib->api->destroyEnvironment(lib->device, environment_.handle);
            lib->api->destroyEnvironment(lib->device, waterEnvironment_.handle);
            lib->api->destroyEnvironment(lib->device, neutral_);
            for (const auto& grade : gradingCache_)
                lib->api->destroyTexture(lib->device, grade.handle);
        }
    }

    bool AddDraw(const Rhi::SceneDrawDesc& draw) override {
        if (!Library() || !backend_->buffers_.count(draw.vertexBuffer) ||
            !backend_->buffers_.count(draw.indexBuffer) ||
            (draw.texture && !backend_->textures_.count(draw.texture)))
            return false;
        for (const auto handle :
             {draw.normalTexture, draw.metallicTexture, draw.roughnessTexture,
              draw.occlusionTexture, draw.terrainColor, draw.terrainNormal, draw.terrainRoughness,
              draw.emissiveTexture, draw.heightTexture, draw.terrainHeight})
            if (handle && !backend_->textures_.count(handle))
                return false;
        LuxForgeSceneDraw d = {};
        d.vertexBuffer = static_cast<uint32_t>(draw.vertexBuffer);
        d.indexBuffer = static_cast<uint32_t>(draw.indexBuffer);
        d.texture = static_cast<uint32_t>(draw.texture);
        d.indexCount = draw.indexCount;
        CopyMatrix(d.model, draw.model);
        Copy4(d.albedo, draw.albedo);
        d.metallic = draw.metallic;
        d.roughness = draw.roughness;
        d.alphaMode = draw.alphaMode;
        d.alphaCutoff = draw.alphaCutoff;
        d.doubleSided = draw.doubleSided ? 1 : 0;
        d.normalTexture = static_cast<uint32_t>(draw.normalTexture);
        d.metallicTexture = static_cast<uint32_t>(draw.metallicTexture);
        d.roughnessTexture = static_cast<uint32_t>(draw.roughnessTexture);
        d.occlusionTexture = static_cast<uint32_t>(draw.occlusionTexture);
        d.triplanarScale = draw.triplanarScale;
        d.emissiveTexture = static_cast<uint32_t>(draw.emissiveTexture);
        d.emissive[0] = float(draw.emissive.x);
        d.emissive[1] = float(draw.emissive.y);
        d.emissive[2] = float(draw.emissive.z);
        d.normalScale = draw.normalScale;
        d.occlusionStrength = draw.occlusionStrength;
        d.sampling = draw.sampling;
        d.shadowOnly = draw.shadowOnly ? 1 : 0;
        d.shadowPageMask = draw.shadowPageMask;
        Copy4(d.lobes, draw.lobes);
        Copy4(d.optics, draw.optics);
        Copy4(d.specular, draw.specular);
        d.lodTransition = draw.lodTransition;
        for (size_t i = 0; i < draw.surfaceMaps.size(); ++i) {
            if (draw.surfaceMaps[i] && !backend_->textures_.count(draw.surfaceMaps[i]))
                return false;
            d.surfaceMaps[i] = static_cast<uint32_t>(draw.surfaceMaps[i]);
        }
        d.previousVertexBuffer = static_cast<uint32_t>(draw.previousVertexBuffer);
        d.motionInstance = draw.motionInstance;
        d.geometryRevision = draw.geometryRevision;
        d.terrainColor = static_cast<uint32_t>(draw.terrainColor);
        d.terrainNormal = static_cast<uint32_t>(draw.terrainNormal);
        d.terrainRoughness = static_cast<uint32_t>(draw.terrainRoughness);
        d.heightTexture = static_cast<uint32_t>(draw.heightTexture);
        d.terrainHeight = static_cast<uint32_t>(draw.terrainHeight);
        d.parallaxDepth = draw.parallaxDepth;
        d.heightBlend = draw.heightBlend;
        Copy4(d.water, draw.water);
        Copy4(d.surfaceWeather, draw.surfaceWeather);
        Copy4(d.foliage, draw.foliage);
        d.subsurfaceThickness = draw.subsurfaceThickness;
        if (draw.deferVisibility) {
            bounds_.push_back({draw.minimum, draw.maximum});
            d.cullIndex = static_cast<uint32_t>(bounds_.size());
        }
        draws_.push_back(d);
        models_.push_back(draw.model);
        return true;
    }

    size_t DrawCount() const override {
        return draws_.size();
    }

    void ClearDraws() override {
        draws_.clear();
        models_.clear();
        bounds_.clear();
    }

    bool EnvironmentReady() const override {
        return environment_.attempted && environment_.Matches(environment_.requestedPath) &&
               environment_.activeRevision == environment_.requestedRevision && !environment_.job;
    }

    bool WaterReflectionReady() const override {
        return waterEnvironmentRequested_ && waterEnvironment_.attempted &&
               waterEnvironment_.Matches(waterEnvironment_.requestedPath) &&
               waterEnvironment_.activeRevision == waterEnvironment_.requestedRevision &&
               !waterEnvironment_.job;
    }

    double EnvironmentPreparationMs() const override {
        return environment_.preparationMs;
    }

    bool Render(const PerspectiveCamera& camera, const Render3DSettings& settings, float exposure,
                const CoastalWaterFrame* coastalWater, std::string& error) override {
        auto lib = Library();
        if (!lib || !backend_->Usable() || !backend_->frameOpen_)
            return false;
        const LuxForgeApi& api = *lib->api;
        const Vec3 origin = camera.GetPosition();
        const Mat4 relativeView = camera.GetViewMatrix() * Mat4::Translate(origin);
        const Mat4 viewProjection = camera.GetProjectionMatrix() * relativeView;
        auto lighting = backend_->lighting_;
        std::vector<GpuPointLight> relativeLights(lighting.points.begin(), lighting.points.end());
        for (auto& light : relativeLights)
            light.position = light.position - origin;
        lighting.points = relativeLights;
        lighting.camera = {};
        if (!backend_->SetLighting(lighting)) {
            error = backend_->GetLastError();
            return false;
        }
        if (!neutral_ && !(neutral_ = Upload(*lib, *EnvironmentData::Neutral()))) {
            error = std::string("3D scene environment failed: ") + api.lastError(lib->device);
            return Fallback(origin, viewProjection, exposure);
        }
        PollEnvironment(*lib, environment_, settings.environmentPath,
                        settings.imageBasedLighting || settings.showSkybox);
        const bool active = environment_.Matches(settings.environmentPath);
        const auto& water = settings.waterReflection;
        waterEnvironmentRequested_ = !water.environmentPath.empty();
        if (waterEnvironmentRequested_)
            PollEnvironment(*lib, waterEnvironment_, water.environmentPath, true, water.faceSize);

        LuxForgeScene scene = {};
        CopyMatrix(scene.viewProjection, viewProjection);
        const auto historyId = camera.GetHistoryId();
        scene.temporalView = historyId == cameraHistoryId_
                                 ? temporalView_
                                 : nextTemporalView.fetch_add(1, std::memory_order_relaxed);
        const auto upscale = 2u + static_cast<uint32>(settings.dlssPreset);
        scene.dlss = settings.dlss ? (settings.dlssQuality ? upscale : 1u) : 0u;
        scene.waterReflectionTemporal = water.temporalAntialiasing ? scene.temporalView : 0;
        scene.shoreRunup = coastalWater ? coastalWater->shoreRunup : 0.f;
        if (coastalWater && coastalWater->shorelineLevel) {
            scene.hasShorelineLevel = 1;
            const double relative = *coastalWater->shorelineLevel - origin.y;
            scene.relativeShorelineLevel = static_cast<float>(relative);
            const auto& optics = coastalWater->optics;
            const auto& slope = optics.cameraSlope;
            Copy4(scene.coastalView,
                  {float(slope.x), float(slope.y), float(relative + optics.cameraWaveHeight),
                   optics.foamProfileUV ? 1.f : 0.f});
            Copy4(scene.coastalExtinction, {float(optics.extinction.x), float(optics.extinction.y),
                                            float(optics.extinction.z), 0.f});
            Copy4(scene.coastalScatter, {float(optics.scatterColor.x), float(optics.scatterColor.y),
                                         float(optics.scatterColor.z), 0.f});
        }
        if (coastalWater && coastalWater->arc) {
            const auto& arc = *coastalWater->arc;
            scene.coastalArc[0] = static_cast<float>(arc.center.x);
            scene.coastalArc[1] = static_cast<float>(arc.center.y);
            scene.coastalArc[2] = arc.halfLength;
            scene.coastalArc[3] = arc.sagitta;
        }
        scene.postView = scene.temporalView;
        Copy4(scene.optics, {settings.vignette, settings.filmGrain, settings.chromaticAberration,
                             settings.lensDistortion});
        scene.lensFlareStrength = settings.lensFlareStrength;
        scene.temporalSharpness = settings.temporalSharpness;
        scene.temporalDebugView = static_cast<uint32_t>(settings.temporalDebugView);
        scene.motionBlurShutter = settings.motionBlurShutter;
        scene.shutterSeconds =
            settings.physicalCamera.motionBlur ? settings.physicalCamera.shutterSeconds : 0.f;
        scene.temporalAntialiasing = settings.temporalAntialiasing;
        scene.temporalRestir = settings.rayTracing.temporalRestir;
        scene.rayDenoiser = settings.rayTracing.denoiser;
        scene.temporalOrigin[0] = origin.x;
        scene.temporalOrigin[1] = origin.y;
        scene.temporalOrigin[2] = origin.z;
        scene.gtaoRadius = settings.gtaoRadius;
        scene.contactShadowDistance = settings.contactShadowDistance;
        scene.shadowLightAngularRadius = settings.shadowLightAngularRadius;
        scene.hierarchicalReflections = settings.hierarchicalReflections;
        Copy4(scene.postEffects, {settings.bloomIntensity, settings.bloomThreshold,
                                  settings.depthOfFieldRadius, settings.focusDistance});
        scene.autoExposure = settings.autoExposure ? 1.f : 0.f;
        scene.physicallyBasedBloom = settings.physicallyBasedBloom;
        const auto& meter = settings.metering;
        Copy4(scene.meterRange,
              {meter.lowPercentile, meter.highPercentile, meter.minEV, meter.maxEV});
        Copy4(scene.meterResponse, {meter.brightenSpeed, meter.darkenSpeed, meter.compensationEV,
                                    settings.physicalCamera.autofocusSpeed});
        scene.bloomRadius = settings.bloomRadius;
        scene.bloomScatter = settings.bloomScatter;
        const auto& grade = settings.colorGrade;
        Copy4(scene.gradeControls, {grade.saturation, grade.vibrance, grade.contrast,
                                    float(grade != SceneColorGrade{})});
        std::copy_n(grade.lift.begin(), 3, scene.gradeLift);
        std::copy_n(grade.gamma.begin(), 3, scene.gradeGamma);
        std::copy_n(grade.gain.begin(), 3, scene.gradeGain);
        std::copy_n(grade.shadows.begin(), 3, scene.gradeShadows);
        std::copy_n(grade.midtones.begin(), 3, scene.gradeMids);
        std::copy_n(grade.highlights.begin(), 3, scene.gradeHighs);
        // CIE daylight chromaticity mapped to linear Rec.709; the 6500 K response is unity.
        const auto white = [](double kelvin) {
            const double k = 1000. / kelvin;
            const double x =
                kelvin < 4000   ? -.2661239 * k * k * k - .234358 * k * k + .8776956 * k + .17991
                : kelvin < 7000 ? -4.607 * k * k * k + 2.9678 * k * k + .09911 * k + .244063
                                : -2.0064 * k * k * k + 1.9018 * k * k + .24748 * k + .23704;
            const double y = kelvin < 4000 ? -.9549476 * x * x * x - 1.37418593 * x * x +
                                                 2.09137015 * x - .16748867
                                           : -3 * x * x + 2.87 * x - .275;
            const double X = x / y, Z = (1 - x - y) / y;
            return Vec3{3.2406 * X - 1.5372 - .4986 * Z, -.9689 * X + 1.8758 + .0415 * Z,
                        .0557 * X - .204 + 1.057 * Z};
        };
        const Vec3 reference = white(6500), illuminant = white(grade.temperatureK);
        scene.gradeLift[3] = float(reference.x / std::max(.1, illuminant.x));
        scene.gradeGamma[3] =
            float(reference.y / std::max(.1, illuminant.y) * std::exp2(-grade.tint));
        scene.gradeGain[3] = float(reference.z / std::max(.1, illuminant.z));
        scene.localExposure = settings.localExposure;
        scene.apertureBlades = settings.apertureBlades;
        scene.gradingStrength = settings.colorGradingStrength;
        scene.postDebugView = static_cast<uint32_t>(settings.postDebugView);
        scene.luminanceScale = settings.physicalCamera.luminanceScale;
        scene.gradeMix = settings.colorGradingMix;
        scene.bloomFirefly = settings.bloomFireflySuppression;
        gradingError_.clear();
        scene.gradingTextureB =
            GradingTexture(*lib, settings.secondaryColorGradingLut,
                           settings.colorGradingStrength > 0 && settings.colorGradingMix > 0);
        scene.gradingTexture =
            GradingTexture(*lib, settings.colorGradingLut, settings.colorGradingStrength > 0);
        Copy4(scene.skyLighting,
              {settings.dynamicAtmosphere && settings.dynamicSkyLighting ? 1.f : 0.f,
               settings.cloudShadowStrength, std::exp2(settings.textureLodBias), 0.f});
        const float solar = settings.atmosphereSolarIrradiance;
        Copy4(scene.solarSource, {solar, solar, solar, solar > 0.f ? 1.f : 0.f});
        Copy4(scene.atmosphere,
              {settings.dynamicAtmosphere ? 1.f : 0.f, settings.aerosolDensity,
               settings.cloudCoverage, float(std::clamp(origin.y, -1000., 100000.))});
        Copy4(scene.wind, {float(settings.windVelocity.x), float(settings.windVelocity.y),
                           float(std::remainder(settings.weatherTime, 4096.)), 0});
        // The wind waves repeat after 256 m. Cloud noise repeats after 262144 m.
        const auto cloudOrigin = [&](double coordinate, double speed) {
            constexpr double period = 262144.;
            const double offset =
                std::abs(speed) < 1e-12
                    ? 0.
                    : std::remainder(settings.weatherTime, period / std::abs(speed)) * speed;
            return float(std::remainder(std::remainder(coordinate, period) - offset, period));
        };
        Copy4(scene.weatherOrigin,
              {float(std::remainder(origin.x, 256.)), float(std::remainder(origin.z, 256.)),
               cloudOrigin(origin.x, settings.windVelocity.x),
               cloudOrigin(origin.z, settings.windVelocity.y)});
        for (size_t i = 0; i < settings.foliageInteractions.size(); ++i) {
            const auto& area = settings.foliageInteractions[i];
            const double x = area.center.x - origin.x, z = area.center.y - origin.z;
            if (area.radius > 0 && std::abs(x) < 100000 && std::abs(z) < 100000)
                Copy4(scene.foliageContacts[i],
                      {float(x) + scene.weatherOrigin[0], float(z) + scene.weatherOrigin[1],
                       area.radius, area.strength});
        }
        auto* upload =
            bounds_.size() > 1
                ? api.prepareVisibility(lib->device, static_cast<uint32_t>(draws_.size()))
                : nullptr;
        const auto relative = Mat4::Translate(origin * -1.0);
        const bool retainRayCasters =
            backend_->info_.rayTracing &&
            (settings.rayTracing.Enabled() || settings.radianceCascades.strength > 0 ||
             ((settings.fog.density > 0 || !settings.fog.volumes.empty()) &&
              settings.fog.rayTracedShadows) ||
             std::any_of(relativeLights.begin(), relativeLights.end(),
                         [](const auto& light) { return light.castsShadow; }));
        size_t kept = 0;
        for (size_t index = 0; index < draws_.size(); ++index) {
            auto& draw = draws_[index];
            const auto model = relative * models_[index];
            CopyMatrix(draw.model, model);
            if (draw.cullIndex) {
                const auto& bounds = bounds_[draw.cullIndex - 1];
                if (upload) {
                    auto& dst = upload[draw.cullIndex - 1];
                    const auto center = (bounds.maximum + bounds.minimum) * .5;
                    const auto extent = (bounds.maximum - bounds.minimum) * .5;
                    Copy4(dst.center, {float(center.x), float(center.y), float(center.z),
                                       draw.shadowPageMask ? 1.f : 0.f});
                    Copy4(dst.extent, {float(extent.x), float(extent.y), float(extent.z), 0});
                } else {
                    draw.cullIndex = 0;
                    if (Rhi::OutsideClipVolume(viewProjection * model, bounds.minimum,
                                               bounds.maximum)) {
                        if ((!settings.shadows || !draw.shadowPageMask) && !retainRayCasters)
                            continue;
                        draw.shadowOnly = 1;
                    }
                }
            }
            if (kept != index) {
                draws_[kept] = draw;
                models_[kept] = models_[index];
            }
            ++kept;
        }
        draws_.resize(kept);
        models_.resize(kept);
        Copy4(scene.camera, {0, 0, 0, exposure});
        Copy4(scene.environment,
              {static_cast<float>(settings.environmentColor.x),
               static_cast<float>(settings.environmentColor.y),
               static_cast<float>(settings.environmentColor.z), settings.environmentIntensity});
        scene.options[0] = settings.environmentRotation * std::numbers::pi_v<float> / 180;
        scene.options[1] = settings.imageBasedLighting && active ? 1.f : 0.f;
        scene.options[2] =
            (settings.toneMapping ? 1.f : 0.f) + (settings.screenSpaceAntialiasing ? 2.f : 0.f);
        scene.options[3] = (settings.dynamicAtmosphere || (settings.showSkybox && active)) &&
                                   (settings.postDebugView < PostDebugView::TextureMip ||
                                    settings.postDebugView == PostDebugView::CloudDensity ||
                                    settings.postDebugView == PostDebugView::VolumetricFog)
                               ? 1.f
                               : 0.f;
        const auto& view = camera.GetViewMatrix().elements;
        const auto& projection = camera.GetProjectionMatrix().elements;
        for (int i = 0; i < 3; ++i) {
            scene.right[i] = view[i * 4] / projection[0];
            scene.up[i] = view[i * 4 + 1] / projection[5];
            scene.forward[i] = -view[i * 4 + 2];
        }
        scene.right[3] = static_cast<float>(projection[10]);
        scene.up[3] = static_cast<float>(projection[14]);
        const auto& lens = settings.physicalCamera;
        if (lens.exposure) {
            // Saturation-based exposure: Lmax = 1.2 * 2^EV100 in cd/m².
            const double sensitivity = lens.iso / 100.0;
            scene.physicalExposureGain =
                static_cast<float>(lens.luminanceScale * sensitivity * lens.shutterSeconds /
                                   (1.2 * lens.fNumber * lens.fNumber));
            scene.camera[3] *= scene.physicalExposureGain;
        }
        if (lens.depthOfField) {
            const double sensor = lens.sensorHeightMm / 1000.0;
            const double focal = 0.5 * sensor * std::abs(projection[5]);
            // A real lens cannot focus inside its focal length. Stop just outside that limit.
            const double focus = std::max(double(settings.focusDistance), focal + .0001);
            scene.postEffects[3] = static_cast<float>(focus);
            scene.focalMetres = static_cast<float>(focal);
            scene.physicalCocFraction =
                static_cast<float>(focal * focal / (2.0 * lens.fNumber * (focus - focal) * sensor));
        }
        scene.forward[3] = coastalWater ? coastalWater->breakerHeight : 0.f;
        if (settings.shadows) {
            if (settings.cascadedShadows) {
                const auto fit = FitShadowCascades(camera, settings);
                CopyMatrix(scene.shadowMatrix, fit.projection);
                std::memcpy(scene.shadowCascades, fit.crops.data(), sizeof scene.shadowCascades);
            } else
                CopyMatrix(scene.shadowMatrix, SceneShadowProjection(camera, settings));
            scene.shadowOptions[0] = 1;
            scene.shadowOptions[1] = 1.f / settings.shadowResolution;
            scene.shadowOptions[2] = settings.shadowDepthBias;
            scene.shadowOptions[3] = settings.shadowNormalBias;
            scene.shadowResolution = settings.shadowResolution;
        }
        scene.environmentMap = active ? environment_.handle : neutral_;
        if (!water.environmentPath.empty() && waterEnvironment_.Matches(water.environmentPath)) {
            scene.waterEnvironmentMap = waterEnvironment_.handle;
            Copy4(scene.waterReflection,
                  {1, water.rotation * std::numbers::pi_v<float> / 180, water.intensity, 0});
        }
        if (coastalWater)
            scene.waterReflection[3] =
                1.f + (coastalWater->arc ? coastalWater->arc->WaveTime(coastalWater->timeSeconds)
                                         : coastalWater->timeSeconds);
        const auto& rays = settings.rayTracing;
        const bool waterReflections =
            rays.waterReflections || (rays.reflections && rays.inheritWaterReflections);
        const unsigned effects = (rays.shadows ? 1u : 0u) | (rays.reflections ? 2u : 0u) |
                                 (rays.refractions ? 4u : 0u) | (rays.indirectDiffuse ? 8u : 0u) |
                                 (rays.restirDirect ? 16u : 0u) | (rays.restirIndirect ? 32u : 0u) |
                                 (waterReflections ? 128u : 0u);
        Copy4(scene.rayOptions, {static_cast<float>(effects), rays.maxDistance,
                                 static_cast<float>(rays.maxBounces), rays.indirectStrength});
        const auto& fog = settings.fog;
        Copy4(scene.fogColorDensity,
              {static_cast<float>(fog.color.x), static_cast<float>(fog.color.y),
               static_cast<float>(fog.color.z), fog.density});
        Copy4(scene.fogOptions,
              {fog.maxDistance, fog.heightFalloff,
               static_cast<float>(std::clamp(origin.y - fog.baseHeight, -1e6, 1e6)),
               fog.anisotropy});
        Copy4(scene.fogMedia, {fog.densityVariation, fog.multipleScattering, fog.historyWeight,
                               static_cast<float>(fog.volumes.size())});
        for (size_t i = 0; i < fog.volumes.size() && i < 8; ++i) {
            const auto& v = fog.volumes[i];
            Copy4(scene.fogLocal[i], {static_cast<float>(v.center[0] - origin.x),
                                      static_cast<float>(v.center[1] - origin.y),
                                      static_cast<float>(v.center[2] - origin.z), v.density});
            Copy4(scene.fogLocalInverseRadii[i],
                  {static_cast<float>(1. / (v.radius * v.axisScale.x)),
                   static_cast<float>(1. / (v.radius * v.axisScale.y)),
                   static_cast<float>(1. / (v.radius * v.axisScale.z)), 0});
            const auto albedo =
                v.albedo.value_or(std::array{fog.color.x, fog.color.y, fog.color.z});
            Copy4(scene.fogLocalAlbedo[i],
                  {static_cast<float>(albedo[0]), static_cast<float>(albedo[1]),
                   static_cast<float>(albedo[2]), 0});
        }
        scene.rayTracedFog = fog.rayTracedShadows;
        scene.virtualShadows = settings.shadows && settings.virtualShadows;
        const auto& cascades = settings.radianceCascades;
        scene.cascadeOptions[0] = cascades.strength;
        scene.cascadeOptions[1] = cascades.spacing;
        if (cascades.strength > 0) {
            Copy4(scene.cascadeOrigin,
                  {static_cast<float>(-std::remainder(origin.x, cascades.spacing)),
                   static_cast<float>(-std::remainder(origin.y, cascades.spacing)),
                   static_cast<float>(-std::remainder(origin.z, cascades.spacing)), 0});
        }

        uint32_t drawn = 0;
        if (!api.renderScene(lib->device, &scene, draws_.data(),
                             static_cast<uint32_t>(draws_.size()), &drawn)) {
            const std::string reason = api.lastError(lib->device);
            if (api.deviceLost(lib->device)) {
                backend_->ForgeFailure();
                error = reason;
                return false;
            }
            error = reason;
            return Fallback(origin, viewProjection, exposure);
        }
        cameraHistoryId_ = historyId;
        temporalView_ = scene.temporalView;
        if (drawn < draws_.size())
            error = "3D object budget reached; excess objects skipped";
        for (const auto& environmentError :
             {gradingError_, environment_.error,
              water.environmentPath.empty() ? std::string{} : waterEnvironment_.error})
            if (!environmentError.empty())
                error += (error.empty() ? "" : "; ") + environmentError;
        return true;
    }

private:
    std::shared_ptr<ForgeLibrary> Library() const {
        auto lib = library_.lock();
        return lib && lib->device ? lib : nullptr;
    }

    uint32_t Upload(ForgeLibrary& lib, const EnvironmentData& data) {
        const LuxForgeEnvironmentImage images[4] = {ToForge(data.sky), ToForge(data.diffuse),
                                                    ToForge(data.specular), ToForge(data.brdf)};
        return lib.api->createEnvironment(lib.device, images);
    }

    struct GradingEntry {
        std::string path, error;
        uint32_t handle = 0;
        uint64_t usedFrame = 0;
        std::filesystem::file_time_type stamp{};
        std::chrono::steady_clock::time_point nextCheck{};
    };

    uint32_t GradingTexture(ForgeLibrary& lib, const std::string& path, bool enabled) {
        constexpr uint64_t idleFrames = 600;
        constexpr size_t maxEntries = 32; // Two LUTs per scene pass, up to sixteen views.
        const uint64_t frame = lib.api->framesPresented(lib.device);
        if (frame - lastGradingSweep_ >= 60) {
            std::erase_if(gradingCache_, [&](const GradingEntry& item) {
                if (frame - item.usedFrame < idleFrames)
                    return false;
                lib.api->destroyTexture(lib.device, item.handle);
                return true;
            });
            lastGradingSweep_ = frame;
        }
        if (path.empty() || !enabled)
            return 0;
        auto it = std::find_if(gradingCache_.begin(), gradingCache_.end(),
                               [&](const GradingEntry& entry) { return entry.path == path; });
        if (it == gradingCache_.end()) {
            if (gradingCache_.size() >= maxEntries) {
                it = std::min_element(gradingCache_.begin(), gradingCache_.end(),
                                      [](const GradingEntry& a, const GradingEntry& b) {
                                          return a.usedFrame < b.usedFrame;
                                      });
                // The bridge defers deletion until all submitted references complete.
                lib.api->destroyTexture(lib.device, it->handle);
                *it = {};
            } else {
                gradingCache_.emplace_back();
                it = std::prev(gradingCache_.end());
            }
            it->path = path;
        }
        auto& grade = *it;
        grade.usedFrame = frame;
        const auto now = std::chrono::steady_clock::now();
        if (now >= grade.nextCheck) {
            grade.nextCheck = now + std::chrono::seconds(1);
            const auto file = std::filesystem::u8path(path);
            std::error_code ec;
            const auto stamp = std::filesystem::last_write_time(file, ec);
            if (!grade.handle || grade.stamp != stamp || !grade.error.empty()) {
                uint32_t size = 0;
                std::vector<uint8_t> pixels;
                grade.error.clear();
                if (ReadColorGradingCube(file, size, pixels, grade.error)) {
                    const void* image = pixels.data();
                    const auto replacement =
                        lib.api->createTexture(lib.device, size * size, size, &image, 0, 0, 1);
                    if (replacement) {
                        lib.api->destroyTexture(lib.device, grade.handle);
                        grade.handle = replacement;
                    } else {
                        grade.error = "Color grading LUT upload failed";
                    }
                }
                grade.stamp = stamp;
                if (!grade.error.empty())
                    grade.error += " (" + path + ")";
            }
        }
        if (!grade.error.empty())
            gradingError_ = grade.error;
        return grade.handle;
    }

    void PollEnvironment(ForgeLibrary& lib, SceneEnvironment& state, const std::string& path,
                         bool enabled, uint32 faceSize = 0) {
        const auto revision = EnvironmentData::Revision(path);
        const auto label = faceSize ? "Water reflection environment" : "Environment";
        if (state.job && state.job->done.load(std::memory_order_acquire)) {
            auto prepared = state.job->data;
            state.job.reset();
            if (enabled && state.requestedPath == path && state.requestedRevision == revision &&
                state.requestedFaceSize == faceSize) {
                if (!prepared)
                    state.error = std::string(label) + " preparation failed";
                else if (!prepared->error.empty())
                    state.error = std::string(label) + ": " + prepared->error;
                else if (const uint32_t uploaded = Upload(lib, *prepared)) {
                    lib.api->destroyEnvironment(lib.device, state.handle);
                    state.handle = uploaded;
                    state.activePath = path;
                    state.activeRevision = revision;
                    state.preparationMs = prepared->preparationMs;
                    state.error.clear();
                } else
                    state.error =
                        std::string(label) + " upload failed: " + lib.api->lastError(lib.device);
            } else
                state.attempted = false;
        }
        if (!enabled || state.job ||
            (state.attempted && state.requestedPath == path &&
             state.requestedRevision == revision && state.requestedFaceSize == faceSize))
            return;
        state.requestedPath = path;
        state.requestedRevision = revision;
        state.requestedFaceSize = faceSize;
        state.attempted = true;
        state.error.clear();
        try {
            state.job = RequestEnvironment(path, revision, faceSize, backend_->counters_);
            state.attempted = bool(state.job);
        } catch (const std::exception& e) {
            state.error = std::string(label) + " preparation could not start: " + e.what();
        }
    }

    // Use the indexed PBR pipeline if the scene targets cannot be rendered.
    bool Fallback(Vec3 origin, const Mat4& viewProjection, float exposure) {
        const Mat4 relative = Mat4::Translate(origin * -1);
        for (size_t index = 0; index < draws_.size(); ++index) {
            const auto& d = draws_[index];
            if (d.shadowOnly)
                continue;
            const Mat4 model = relative * models_[index];
            const Vec4 albedo(d.albedo[0] * exposure, d.albedo[1] * exposure,
                              d.albedo[2] * exposure, d.albedo[3]);
            if (!backend_->DrawIndexed(d.vertexBuffer, d.indexBuffer, d.indexCount, viewProjection,
                                       model, albedo, d.texture, d.metallic, d.roughness, true))
                break;
        }
        return false;
    }

    ForgeBackend* backend_;
    std::weak_ptr<ForgeLibrary> library_;
    uint64 cameraHistoryId_ = 0;
    uint64 temporalView_ = nextTemporalView.fetch_add(1, std::memory_order_relaxed);
    std::vector<LuxForgeSceneDraw> draws_;
    std::vector<Mat4> models_;

    struct Bounds {
        Vec3 minimum, maximum;
    };

    std::vector<Bounds> bounds_;
    uint32_t neutral_ = 0;
    std::vector<GradingEntry> gradingCache_;
    uint64_t lastGradingSweep_ = 0;
    std::string gradingError_;
    SceneEnvironment environment_;
    SceneEnvironment waterEnvironment_;
    bool waterEnvironmentRequested_ = false;
};

std::unique_ptr<Rhi::Scene3DRenderer> ForgeBackend::CreateScene3DRenderer() {
    if (!Usable())
        return nullptr;
    return std::make_unique<ForgeScene3DRenderer>(*this);
}

} // namespace LuxEngine::Forge
