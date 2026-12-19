#pragma once

// Shared state and helpers for LuxEngineTests. MainTest.cpp selects one suite per process.
#include <LuxEngine/Environment/EnvironmentMap.hpp>
#include <LuxEngine/LuxEngine.hpp>
#include <LuxEngine/Physics/PhysicsWorld.hpp>
#include <LuxEngine/Platform/Branding.hpp>
#include <LuxEngine/Testing/GpuFault.hpp>
#include <LuxEngine/Testing/SceneSaveFault.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef PlaySound
#undef small
#include <psapi.h>
#endif

namespace EngineTests {
using namespace LuxEngine;

inline int checks = 0;
inline std::atomic<uint64_t> warningMessages{0};

inline void Check(bool ok, const char* message) {
    ++checks;
    if (!ok)
        throw std::runtime_error(message);
}

template <class F> void Throws(F fn, const char* message) {
    bool threw = false;
    try {
        fn();
    } catch (const std::exception&) {
        threw = true;
    }
    Check(threw, message);
}

inline bool Near(float a, float b) {
    return std::abs(a - b) < 0.0001f;
}

struct Files {
    std::filesystem::path root;

    Files() {
        const auto temporary = std::filesystem::temp_directory_path();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 128; ++attempt) {
            const auto candidate = temporary / ("luxengine-tests-" + std::to_string(stamp) + "-" +
                                                std::to_string(attempt));
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error)) {
                root = candidate;
                return;
            }
            if (error && error != std::errc::file_exists)
                throw std::filesystem::filesystem_error("Cannot create test directory", candidate,
                                                        error);
        }
        throw std::runtime_error("Cannot reserve a unique test directory");
    }

    ~Files() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    std::string Path(const char* name) const {
        return (root / name).string();
    }

    void Text(const char* name, const char* data) const {
        std::ofstream(Path(name)) << data;
    }

    void Binary(const char* name, const void* data, size_t size) const {
        std::ofstream out(Path(name), std::ios::binary);
        out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    }
};

struct SkipTest : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline bool MissingVulkanDevice(const std::string& error) {
    return error.find("No Vulkan physical devices") != std::string::npos ||
           error.find("No suitable Vulkan device") != std::string::npos ||
           error.find("Vulkan 1.1 loader") != std::string::npos ||
           error.find("VK_ERROR_INCOMPATIBLE_DRIVER") != std::string::npos;
}

struct Graphics {
    Window window;
    GpuDevice gpu;

    explicit Graphics(const GpuDeviceConfig& config = {}, uint32 width = 320, uint32 height = 240,
                      bool checkTheme = true) {
        if (!SDL_Init(SDL_INIT_VIDEO))
            throw SkipTest(std::string("no video driver: ") + SDL_GetError());
        WindowProps props;
        props.width = width;
        props.height = height;
        props.title = "LuxEngine GPU verification";
        props.vulkan = true;
        if (!window.Initialize(props)) {
            SDL_Quit();
            throw SkipTest("no Vulkan-capable window system");
        }
        if (checkTheme) {
            const bool iconAvailable = window.HasWindowIcon();
            Check(iconAvailable || std::string_view(SDL_GetCurrentVideoDriver()) == "wayland" ||
                      std::string_view(SDL_GetCurrentVideoDriver()) == "offscreen",
                  "window icon applied when supported");
            const auto expected = SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK ? ColorTheme::Dark
                                                                                : ColorTheme::Light;
            if (iconAvailable)
                Check(window.GetColorTheme() == expected, "window icon follows system theme");
            SDL_Event changed{};
            changed.type = SDL_EVENT_SYSTEM_THEME_CHANGED;
            Check(SDL_PushEvent(&changed), "theme event queued");
            window.PollEvents();
            if (iconAvailable)
                Check(window.HasWindowIcon() && window.GetColorTheme() == expected,
                      "theme event preserves correct icon");
        }
        if (!gpu.Initialize(window, config)) {
            const std::string error = gpu.GetLastError();
            window.Shutdown();
            SDL_Quit();
            if (MissingVulkanDevice(error))
                throw SkipTest("no Vulkan device: " + error);
            throw std::runtime_error("GPU initialization failed: " + error);
        }
    }

    ~Graphics() {
        AssetManager::Shutdown();
        Renderer2D::Shutdown();
        Renderer3D::Shutdown();
        gpu.Shutdown();
        window.Shutdown();
        SDL_Quit();
    }

    bool Begin(int attempts = 8) {
        for (int attempt = 0; attempt < attempts; ++attempt) {
            window.PollEvents();
            const auto start = gpu.BeginFrame();
            if (start == GpuDevice::FrameStart::Ready)
                return true;
            if (start == GpuDevice::FrameStart::Error)
                return false;
            SDL_Delay(5);
        }
        return false;
    }

    template <class F> GpuFrameCapture Capture(F&& draw) {
        Check(gpu.RequestFrameCapture(), "frame capture requested");
        Check(Begin(), "capture frame begins");
        draw();
        Check(gpu.EndFrame(), "capture frame submitted");
        GpuFrameCapture capture;
        Check(gpu.ReadFrameCapture(capture), "frame capture read back");
        Check(capture.rgba.size() == static_cast<size_t>(capture.width) * capture.height * 4,
              "frame capture size");
        return capture;
    }

    void ValidationClean(const char* stage) {
        const auto counters = gpu.GetCounters();
        if (counters.validationErrors != 0)
            throw std::runtime_error(std::string("Vulkan validation errors after ") + stage + ": " +
                                     std::to_string(counters.validationErrors));
        ++checks;
    }
};

inline std::array<int, 4> Pixel(const GpuFrameCapture& capture, float x, float y) {
    const auto px = std::min<uint32>(capture.width - 1, static_cast<uint32>(x * capture.width));
    const auto py = std::min<uint32>(capture.height - 1, static_cast<uint32>(y * capture.height));
    const size_t index = (static_cast<size_t>(py) * capture.width + px) * 4;
    return {capture.rgba[index], capture.rgba[index + 1], capture.rgba[index + 2],
            capture.rgba[index + 3]};
}

inline bool IsColor(const std::array<int, 4>& pixel, int r, int g, int b, int tolerance = 3) {
    return std::abs(pixel[0] - r) <= tolerance && std::abs(pixel[1] - g) <= tolerance &&
           std::abs(pixel[2] - b) <= tolerance;
}

inline std::array<RenderVertex, 6> Rect(float x0, float y0, float x1, float y1, float z,
                                        const Vec4& color) {
    return {{{{x0, y0, z}, color, {0, 1}},
             {{x1, y0, z}, color, {1, 1}},
             {{x1, y1, z}, color, {1, 0}},
             {{x1, y1, z}, color, {1, 0}},
             {{x0, y1, z}, color, {0, 0}},
             {{x0, y0, z}, color, {0, 1}}}};
}

inline void ReportValidation(const GpuDevice& gpu) {
    const auto& info = gpu.GetInfo();
    std::cout << "device: " << info.deviceName << " (" << info.deviceType << "), validation "
              << (info.validation ? "on" : "unavailable/off") << ", sync validation "
              << (info.synchronizationValidation ? "on" : "off") << ", timeline "
              << (info.timelineSemaphores ? "on" : "off") << '\n';
}

// Suites, one per CTest entry.
void Core();
void Physics2D();
void Scenes();
void Assets();
void Audio();
void Security();
void WindowEvents();
void PresentCompletion();
void MultiDeviceLifetime();
void Lifecycle();
void VulkanSystems();
void Failures();
void Stress();
void LongRun();
void ModernFailures();
void ModernLifetimes();
void RenderingBenchmark();
void Gpu();
void TextureFiltering();
void Pbr();
void HdrEnvironment();
void Shadows();
} // namespace EngineTests
