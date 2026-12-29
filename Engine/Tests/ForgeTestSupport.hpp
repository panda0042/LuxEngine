#pragma once

// Shared state and helpers for LuxForgeBackendTests. ForgeBackendTest.cpp runs the sections.
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/LuxEngine.hpp>
#include <LuxEngine/Renderer/Renderer3D/Decal.hpp>
#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <LuxEngine/Renderer/Water/SandGrainLayer.hpp>
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
// Mesh tests drive the render backend directly (SetLighting/DrawIndexed are reserved for
// Renderer3D on GpuDevice).
#include "GpuTestEnvironment.hpp"
#include "RHI/RenderBackend.hpp"

#include <SDL3/SDL.h>
#if defined(_WIN32)
#include <share.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace ForgeTests {
using namespace LuxEngine;

inline std::string g_StopFile; // stop long runs early when this file exists

inline bool StopRequested() {
    return !g_StopFile.empty() && std::filesystem::exists(g_StopFile);
}

inline int g_Checks = 0;
inline int g_Failures = 0;

inline void Check(bool condition, const char* what) {
    ++g_Checks;
    if (!condition) {
        ++g_Failures;
        std::printf("FAIL: %s\n", what);
    }
}

inline bool Begin(Window& window, GpuDevice& gpu) {
    for (int attempt = 0; attempt < 200; ++attempt) {
        window.PollEvents();
        const auto start = gpu.BeginFrame();
        if (start == GpuDevice::FrameStart::Ready)
            return true;
        if (start == GpuDevice::FrameStart::Error) {
            std::printf("  BeginFrame failed: status=%s error=%s\n", ToString(gpu.GetStatus()),
                        gpu.GetLastError().c_str());
            return false;
        }
        SDL_Delay(5);
    }
    uint32 width = 0, height = 0;
    window.GetFramebufferSize(width, height);
    std::printf("  BeginFrame timed out: framebuffer=%ux%u minimized=%d flags=0x%llx "
                "skipped=%llu status=%s error=%s\n",
                width, height, window.IsMinimized(),
                static_cast<unsigned long long>(SDL_GetWindowFlags(window.GetNativeHandle())),
                static_cast<unsigned long long>(gpu.GetCounters().framesSkipped),
                ToString(gpu.GetStatus()), gpu.GetLastError().c_str());
    return false;
}

inline bool CaptureClear(Window& window, GpuDevice& gpu, float r, float g, float b,
                         GpuFrameCapture& out) {
    return gpu.RequestFrameCapture() && Begin(window, gpu) && gpu.Clear(r, g, b, 1) &&
           gpu.EndFrame() && gpu.ReadFrameCapture(out) &&
           out.rgba.size() == static_cast<size_t>(out.width) * out.height * 4;
}

inline bool RestoreForCapture(Window& window) {
    auto* native = window.GetNativeHandle();
    if (!native)
        return false;
    const auto start = SDL_GetTicks();
    do {
        window.PollEvents();
        if (SDL_ShowWindow(native) && SDL_RestoreWindow(native) && SDL_RaiseWindow(native) &&
            SDL_SyncWindow(native)) {
            window.PollEvents();
            if (!window.IsMinimized())
                return true;
        }
        SDL_Delay(10);
    } while (SDL_GetTicks() - start < 5000);
    return false;
}

inline bool Near(int a, int b) {
    return a - b <= 1 && b - a <= 1;
}

inline bool CentreIs(const GpuFrameCapture& capture, int r, int g, int b) {
    if (capture.rgba.empty())
        return false;
    const uint8* p =
        &capture
             .rgba[(static_cast<size_t>(capture.height / 2) * capture.width + capture.width / 2) *
                   4];
    std::printf("  centre=(%u,%u,%u,%u) expected=(%d,%d,%d,255)\n", p[0], p[1], p[2], p[3], r, g,
                b);
    return Near(p[0], r) && Near(p[1], g) && Near(p[2], b) && p[3] == 255;
}

struct Session {
    Window window;
    GpuDevice gpu;
    bool ok = false;

    explicit Session(uint32 width = 320, uint32 height = 240, GpuDeviceConfig config = {},
                     bool hidden = false) {
        WindowProps props;
        props.width = width;
        props.height = height;
        props.title = "LuxEngine Forge backend verification";
        props.hidden = hidden;
        props.vulkan = false;
        if (!window.Initialize(props))
            return;
        ok = gpu.Initialize(window, config);
        if (!ok)
            std::printf("  init failed: %s\n", gpu.GetLastError().c_str());
    }

    ~Session() {
        gpu.Shutdown();
        window.Shutdown();
    }
};

inline std::vector<RenderVertex> Quad(float x0, float y0, float x1, float y1, float z, Vec4 color,
                                      float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1) {
    auto v = [&](float x, float y, float u, float t) {
        RenderVertex vertex{};
        vertex.position = Vec3(x, y, z);
        vertex.color = color;
        vertex.uv = Vec2(u, t);
        return vertex;
    };
    return {v(x0, y0, u0, v0), v(x1, y0, u1, v0), v(x1, y1, u1, v1),
            v(x0, y0, u0, v0), v(x1, y1, u1, v1), v(x0, y1, u0, v1)};
}

inline const uint8* Pixel(const GpuFrameCapture& c, uint32 x, uint32 y) {
    return &c.rgba[(static_cast<size_t>(y) * c.width + x) * 4];
}

inline bool PixelIs(const GpuFrameCapture& c, uint32 x, uint32 y, int r, int g, int b,
                    const char* what, int tolerance = 1) {
    if (c.rgba.empty() || x >= c.width || y >= c.height)
        return false;
    const uint8* p = Pixel(c, x, y);
    auto close = [&](int a, int e) { return a - e <= tolerance && e - a <= tolerance; };
    const bool ok = close(p[0], r) && close(p[1], g) && close(p[2], b);
    if (!ok)
        std::printf("  %s: pixel(%u,%u)=(%u,%u,%u,%u) expected (%d,%d,%d)\n", what, x, y, p[0],
                    p[1], p[2], p[3], r, g, b);
    return ok;
}

template <class F> bool CaptureFrame(Session& s, GpuFrameCapture& out, F&& draw) {
    if (!s.gpu.RequestFrameCapture() || !Begin(s.window, s.gpu))
        return false;
    const bool drawn = draw();
    return s.gpu.EndFrame() && drawn && s.gpu.ReadFrameCapture(out);
}

inline bool PatternOk(Session& s, uint32 w, uint32 h, const char* label) {
    const float fw = static_cast<float>(w), fh = static_cast<float>(h);
    const Mat4 pixels = Mat4::Orthographic(0, fw, fh, 0, -1, 1);
    const float qw = fw / 4, qh = fh / 4;
    GpuFrameCapture c;
    const bool drawn = CaptureFrame(s, c, [&] {
        auto tl = Quad(0, 0, qw, qh, 0, Vec4(1, 0, 0, 1));
        auto tr = Quad(fw - qw, 0, fw, qh, 0, Vec4(0, 1, 0, 1));
        auto bl = Quad(0, fh - qh, qw, fh, 0, Vec4(0, 0, 1, 1));
        auto br = Quad(fw - qw, fh - qh, fw, fh, 0, Vec4(1, 1, 0, 1));
        auto mid = Quad(fw / 2 - qw / 2, fh / 2 - qh / 2, fw / 2 + qw / 2, fh / 2 + qh / 2, .5f,
                        Vec4(1, 1, 1, 1));
        return s.gpu.Clear(.1f, .1f, .1f, 1) && s.gpu.DrawTriangles(tl, pixels) &&
               s.gpu.DrawTriangles(tr, pixels) && s.gpu.DrawTriangles(bl, pixels) &&
               s.gpu.DrawTriangles(br, pixels) && s.gpu.DrawTriangles(mid, pixels, nullptr, true);
    });
    if (!drawn || c.width != w || c.height != h) {
        std::printf(
            "  %s %ux%u: drawn=%d capture %ux%u status=%s minimized=%d fullscreen=%d error=%s\n",
            label, w, h, drawn ? 1 : 0, c.width, c.height, ToString(s.gpu.GetStatus()),
            s.window.IsMinimized() ? 1 : 0, s.window.IsFullscreen() ? 1 : 0,
            s.gpu.GetLastError().c_str());
        return false;
    }
    const uint32 x0 = 0, y0 = 0, x1 = w - 1, y1 = h - 1;
    const bool ok = PixelIs(c, x0, y0, 255, 0, 0, "top-left") &&
                    PixelIs(c, x1, y0, 0, 255, 0, "top-right") &&
                    PixelIs(c, x0, y1, 0, 0, 255, "bottom-left") &&
                    PixelIs(c, x1, y1, 255, 255, 0, "bottom-right") &&
                    PixelIs(c, w / 2, h / 2, 255, 255, 255, "centre") &&
                    (w < 8 || h < 8 || PixelIs(c, w / 2, h / 8, 25, 25, 25, "background"));
    std::printf("  %-10s %5ux%-5u %s\n", label, w, h, ok ? "ok" : "WRONG");
    return ok;
}

inline long long g_WobbleFrames = 600;

inline void HueToRgb(float h, float& r, float& g, float& b) {
    const float x = h * 6.0f;
    r = std::clamp(std::fabs(x - 3.0f) - 1.0f, 0.0f, 1.0f);
    g = std::clamp(2.0f - std::fabs(x - 2.0f), 0.0f, 1.0f);
    b = std::clamp(2.0f - std::fabs(x - 4.0f), 0.0f, 1.0f);
}

struct CubeMesh {
    uint64 vertices = 0, indices = 0;
    Rhi::RenderBackend* owner = nullptr;

    ~CubeMesh() {
        if (owner) {
            owner->DestroyBuffer(vertices);
            owner->DestroyBuffer(indices);
        }
    }

    static void Build(Vec4 colour, std::vector<RenderVertex>& v, std::vector<uint32>& idx) {
        const Vec3 n[6] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
        for (int f = 0; f < 6; ++f) {
            const Vec3 normal = n[f];
            const Vec3 a = std::fabs(normal.y) > .5f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
            const Vec3 bb = Vec3(normal.y * a.z - normal.z * a.y, normal.z * a.x - normal.x * a.z,
                                 normal.x * a.y - normal.y * a.x);
            const uint32 base = static_cast<uint32>(v.size());
            const float signs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
            for (const auto& sg : signs) {
                RenderVertex vertex{};
                vertex.position = Vec3(normal.x + a.x * sg[0] + bb.x * sg[1],
                                       normal.y + a.y * sg[0] + bb.y * sg[1],
                                       normal.z + a.z * sg[0] + bb.z * sg[1]);
                vertex.color = colour;
                vertex.uv = Vec2((sg[0] + 1) / 2, (sg[1] + 1) / 2);
                vertex.normal = normal;
                v.push_back(vertex);
            }
            for (uint32 k : {0u, 1u, 2u, 0u, 2u, 3u})
                idx.push_back(base + k);
        }
    }

    bool Create(Rhi::RenderBackend& b, Vec4 colour = Vec4(1, 1, 1, 1)) {
        owner = &b;
        std::vector<RenderVertex> v;
        std::vector<uint32> idx;
        Build(colour, v, idx);
        const uint32 vb = uint32(v.size() * sizeof(RenderVertex)),
                     ib = uint32(idx.size() * sizeof(uint32));
        return b.CreateBuffer(BufferType::Vertex, vb, vertices) &&
               b.UpdateBuffer(vertices, v.data(), vb, 0) &&
               b.CreateBuffer(BufferType::Index, ib, indices) &&
               b.UpdateBuffer(indices, idx.data(), ib, 0);
    }
};

inline long long g_FramesPerSize = 1000000;
inline int g_CaptureEvery = 100;
inline long long g_SceneFrames = 3000;
inline long long g_TotalFrames = 0;
inline double g_RunSeconds = 0; // > 0: mix runs for this long instead of a frame count

inline void PushQuad(std::vector<RenderVertex>& out, float cx, float cy, float half, float angle,
                     Vec4 color, float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1) {
    const float c = std::cos(angle) * half, sn = std::sin(angle) * half;
    auto v = [&](float dx, float dy, float u, float t) {
        RenderVertex vertex{};
        vertex.position = Vec3(cx + dx * c - dy * sn, cy + dx * sn + dy * c, 0);
        vertex.color = color;
        vertex.uv = Vec2(u, t);
        out.push_back(vertex);
    };
    v(-1, -1, u0, v0), v(1, -1, u1, v0), v(1, 1, u1, v1);
    v(-1, -1, u0, v0), v(1, 1, u1, v1), v(-1, 1, u0, v1);
}

inline float g_GrowSpeed = 1.0f;
inline int g_GrowStepMs = 1000; // window grows one step this often
inline int g_GrowSpawnPerFrame =
    0; // 0 = everything from the first frame; else objects appear this fast
inline int g_GrowParticles = 20000, g_GrowCubeLayers = 3, g_GrowSprites = 40, g_GrowOverdraw = 0;

inline std::array<int, 4> At(const GpuFrameCapture& c, float fx, float fy) {
    const uint32 x = std::min(c.width - 1, static_cast<uint32>(fx * c.width));
    const uint32 y = std::min(c.height - 1, static_cast<uint32>(fy * c.height));
    const uint8* p = Pixel(c, x, y);
    return {p[0], p[1], p[2], p[3]};
}

// Sections, selected by name on the command line.
void Basics();
void Diagnostics();
void Drawing();
void EmissiveModelPostProcessing();
void Endurance();
void EnvironmentQuality();
void FogAndGlassAntialiasing();
void FroxelFog();
void GltfSceneSnapshot();
void GpuVisibility();
void Grow();
void LargeMipTexture();
void LensOptics();
void Lifecycle();
void LocalPhotometricLights();
void ManyFrames();
void MaterialModes();
void MaterialTextures();
void Meshes();
void Misuse();
void Mix();
void NvidiaDlss();
void ObjectMotion();
void OceanFft();
void Ownership();
void PassTimings();
void PostProcessing();
void RadianceCascades();
void RayEmissive();
void RayInstancePool();
void RayTracedLighting();
void Resizing();
void Resolutions();
void RestirLighting();
void Scene3D();
void SceneSubmission();
void ScreenLighting();
void Stress();
void TemporalDetails();
void SceneDescriptors();
void TemporalPipelineSelection(bool mixed);
void TemporalSilhouette();
void VirtualShadowMap();
void Volume();
void WaterComposite();
void Wobble();
} // namespace ForgeTests
