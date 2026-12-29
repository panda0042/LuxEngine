#include <LuxEngine/Assets/AssetManager.hpp>
#include <LuxEngine/Assets/BasicModelLibrary.hpp>
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Platform/Window.hpp>
#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace {
namespace le = LuxEngine;
namespace fs = std::filesystem;

constexpr le::Vec3 Background{.16f, .17f, .19f};

void Require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::string Utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

std::string_view Environment(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

bool DisplayUnavailable() {
    const auto driver = Environment("SDL_VIDEODRIVER");
    if (driver == "dummy" || driver == "offscreen")
        return true;
#if defined(__linux__)
    if (driver == "x11")
        return Environment("DISPLAY").empty();
    if (driver == "wayland")
        return Environment("WAYLAND_DISPLAY").empty();
    if (driver.empty())
        return Environment("DISPLAY").empty() && Environment("WAYLAND_DISPLAY").empty();
#endif
    return false;
}

struct VideoLifetime {
    VideoLifetime() {
        const bool initialized = SDL_Init(SDL_INIT_VIDEO);
        Require(initialized, std::string("SDL video initialization failed: ") + SDL_GetError());
    }

    ~VideoLifetime() {
        SDL_Quit();
    }
};

struct AssetLifetime {
    AssetLifetime() {
        le::AssetManager::Init();
    }

    ~AssetLifetime() {
        le::AssetManager::Shutdown();
    }
};

void BeginFrame(le::Window& window, le::GpuDevice& gpu) {
    const auto start = SDL_GetTicks();
    while (SDL_GetTicks() - start < 10000) {
        window.PollEvents();
        Require(window.IsRunning(), "The FBX gallery window closed during rendering");
        const auto state = gpu.BeginFrame();
        if (state == le::GpuDevice::FrameStart::Ready)
            return;
        Require(state != le::GpuDevice::FrameStart::Error,
                "GPU frame initialization failed: " + gpu.GetLastError());
        SDL_Delay(5);
    }
    throw std::runtime_error("GPU frame initialization timed out: " + gpu.GetLastError());
}

struct GalleryModel {
    std::string id;
    std::string path;
    le::Vec3 minimum;
    le::Vec3 maximum;
    le::Mat4 transform;
};

std::vector<GalleryModel> LoadGallery(const fs::path& library) {
    const auto descriptors = le::BasicModelLibrary::GetModels();
    Require(descriptors.size() == 10, "The basic FBX gallery must contain all ten catalog models");
    std::vector<GalleryModel> models;
    for (size_t index = 0; index < descriptors.size(); ++index) {
        const auto& descriptor = descriptors[index];
        const auto path = Utf8(library / descriptor.fileName);
        le::RawMeshData mesh;
        const bool loaded = le::AssetManager::LoadMesh(path, mesh);
        Require(loaded,
                "FBX import failed for " + path + ": " + le::AssetManager::GetAssetError(path));
        Require(!mesh.vertices.empty() && !mesh.indices.empty() && mesh.indices.size() % 3 == 0 &&
                    mesh.normals.size() == mesh.vertices.size() && mesh.hasTexCoords &&
                    mesh.texCoords.size() == mesh.vertices.size() / 3 * 2,
                "FBX vertex attributes are incomplete for " + path);
        const auto extent = mesh.boundsMax - mesh.boundsMin;
        const float largest = std::max({extent.x, extent.y, extent.z});
        Require(std::isfinite(largest) && largest > .0001f, "FBX bounds are invalid for " + path);
        // Normalize only the gallery transform. The original CC0 files stay byte-identical.
        const float scale = 1.6f / largest;
        const float x = (static_cast<float>(index % 5) - 2.0f) * 2.6f;
        const float z = index < 5 ? -2.2f : 2.2f;
        const le::Vec3 origin{-(mesh.boundsMin.x + mesh.boundsMax.x) * .5f, -mesh.boundsMin.y,
                              -(mesh.boundsMin.z + mesh.boundsMax.z) * .5f};
        const auto transform = le::Mat4::Translate({x, 0, z}) *
                               le::Mat4::RotateY(le::ToRadians(-20)) *
                               le::Mat4::Scale({scale, scale, scale}) * le::Mat4::Translate(origin);
        models.push_back({descriptor.id, path, mesh.boundsMin, mesh.boundsMax, transform});
    }
    return models;
}

le::GpuFrameCapture Capture(le::Window& window, le::GpuDevice& gpu,
                            le::Renderer3D::Context& renderer, const le::PerspectiveCamera& camera,
                            const std::vector<GalleryModel>& models, const std::string& texture,
                            bool drawModels) {
    Require(gpu.RequestFrameCapture(), "GPU frame capture request failed");
    BeginFrame(window, gpu);
    Require(gpu.Clear(Background.x, Background.y, Background.z, 1), "Gallery clear failed");
    if (drawModels) {
        le::Render3DSettings settings;
        settings.mode = le::Render3DMode::Pbr;
        settings.sun.direction = {-.45f, -1.0f, -.7f};
        settings.sun.intensity = 2.0f;
        settings.environmentColor = {.35f, .35f, .35f};
        settings.imageBasedLighting = false;
        settings.shadows = false;
        settings.showSkybox = false;
        renderer.BeginScene(camera, le::SceneRenderView(settings, 1));
        le::Material3D material;
        material.roughness = .8f;
        material.baseColorTexture = texture;
        for (const auto& model : models) {
            const bool drawn = renderer.DrawMeshAsset(model.path, model.transform, material);
            Require(drawn, "FBX draw failed for " + model.id + ": " + renderer.GetLastAssetError());
        }
        renderer.EndScene();
        const auto stats = renderer.GetStats();
        Require(stats.meshCount == models.size() && stats.drawCalls == models.size(),
                "The gallery did not submit one mesh draw for every FBX model");
        Require(renderer.GetLastAssetError().empty(),
                "Gallery asset error: " + renderer.GetLastAssetError());
    }
    const bool presented = gpu.EndFrame();
    Require(presented, "Gallery presentation failed: " + gpu.GetLastError());
    le::GpuFrameCapture capture;
    Require(gpu.ReadFrameCapture(capture) && capture.width > 0 && capture.height > 0 &&
                capture.rgba.size() == static_cast<size_t>(capture.width) * capture.height * 4,
            "Gallery frame readback failed");
    if (drawModels)
        Require(gpu.GetFrameStats().drawCalls >= models.size(),
                "GPU draw-call accounting did not include all FBX meshes");
    Require(gpu.GetCounters().validationErrors == 0, "GPU validation reported a rendering error");
    return capture;
}

struct Rectangle {
    int left;
    int top;
    int right;
    int bottom;
};

Rectangle ProjectBounds(const GalleryModel& model, const le::Mat4& viewProjection,
                        const le::GpuFrameCapture& capture) {
    const auto matrix = viewProjection * model.transform;
    const auto& m = matrix.elements;
    float left = std::numeric_limits<float>::infinity();
    float top = left;
    float right = -left;
    float bottom = -left;
    for (int corner = 0; corner < 8; ++corner) {
        const float x = corner & 1 ? model.maximum.x : model.minimum.x;
        const float y = corner & 2 ? model.maximum.y : model.minimum.y;
        const float z = corner & 4 ? model.maximum.z : model.minimum.z;
        const float w = m[3] * x + m[7] * y + m[11] * z + m[15];
        Require(std::isfinite(w) && w > 0, "Gallery model is behind the camera: " + model.id);
        const float pixelX =
            ((m[0] * x + m[4] * y + m[8] * z + m[12]) / w + 1) * .5f * capture.width;
        const float pixelY =
            (1 - (m[1] * x + m[5] * y + m[9] * z + m[13]) / w) * .5f * capture.height;
        Require(std::isfinite(pixelX) && std::isfinite(pixelY),
                "Gallery projection is not finite: " + model.id);
        left = std::min(left, pixelX);
        top = std::min(top, pixelY);
        right = std::max(right, pixelX);
        bottom = std::max(bottom, pixelY);
    }
    Require(left > 2 && top > 2 && right < capture.width - 2 && bottom < capture.height - 2,
            "The gallery camera cropped a model: " + model.id);
    return {static_cast<int>(std::floor(left)) - 1, static_cast<int>(std::floor(top)) - 1,
            static_cast<int>(std::ceil(right)) + 1, static_cast<int>(std::ceil(bottom)) + 1};
}

int PixelDifference(const le::GpuFrameCapture& first, const le::GpuFrameCapture& second,
                    size_t offset) {
    int difference = 0;
    for (size_t channel = 0; channel < 3; ++channel)
        difference += std::abs(static_cast<int>(first.rgba[offset + channel]) -
                               static_cast<int>(second.rgba[offset + channel]));
    return difference;
}

void CheckPixels(const std::vector<GalleryModel>& models, const le::PerspectiveCamera& camera,
                 const le::GpuFrameCapture& background, const le::GpuFrameCapture& textured,
                 const le::GpuFrameCapture& untextured) {
    Require(background.width == textured.width && background.height == textured.height &&
                untextured.width == textured.width && untextured.height == textured.height,
            "Gallery capture dimensions changed between comparison frames");
    Require(PixelDifference(background, textured, 0) <= 3,
            "The plain gallery background changed outside the model region");
    for (const auto& model : models) {
        const auto region = ProjectBounds(model, camera.GetViewProjectionMatrix(), textured);
        size_t visible = 0, textureChanges = 0, lit = 0;
        int brightest = 0;
        for (int y = region.top; y <= region.bottom; ++y) {
            for (int x = region.left; x <= region.right; ++x) {
                const auto offset =
                    (static_cast<size_t>(y) * textured.width + static_cast<size_t>(x)) * 4;
                const bool covered = PixelDifference(background, textured, offset) > 24;
                visible += covered;
                textureChanges += covered && PixelDifference(textured, untextured, offset) > 15;
                if (covered) {
                    const int brightness = std::max({static_cast<int>(textured.rgba[offset]),
                                                     static_cast<int>(textured.rgba[offset + 1]),
                                                     static_cast<int>(textured.rgba[offset + 2])});
                    brightest = std::max(brightest, brightness);
                    lit += brightness > 30;
                }
                Require(textured.rgba[offset + 3] == 255,
                        "The gallery capture contains a non-opaque model pixel");
            }
        }
        std::cout << model.id << ": visible=" << visible << " textured=" << textureChanges
                  << " lit=" << lit << " brightest=" << brightest << '\n';
        Require(visible > 100, "FBX model produced no visible geometry: " + model.id);
        Require(textureChanges > 50, "The shared colormap did not affect FBX pixels: " + model.id);
        // The selected source UVs use the colormap's gray palette. Geometry/texturing can both
        // change pixels while an inverted V coordinate samples its black rows instead.
        Require(lit > 100,
                "FBX model lost the lit gray palette of the shared colormap: " + model.id);
    }
}

void WritePngBytes(void* context, void* data, int bytes) {
    auto& output = *static_cast<std::ofstream*>(context);
    output.write(static_cast<const char*>(data), bytes);
}

void SaveCapture(const fs::path& path, const le::GpuFrameCapture& capture) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    Require(static_cast<bool>(output), "The gallery PNG destination could not be opened");
    Require(stbi_write_png_to_func(WritePngBytes, &output, static_cast<int>(capture.width),
                                   static_cast<int>(capture.height), 4, capture.rgba.data(),
                                   static_cast<int>(capture.width * 4)) != 0,
            "Gallery PNG encoding failed");
    output.close();
    Require(static_cast<bool>(output), "The gallery PNG could not be saved completely");
}

void CheckAnimatedModel(le::Window& window, le::GpuDevice& gpu, le::Renderer3D::Context& renderer) {
    std::string error;
    const auto model = le::ModelAsset::LoadFbx(LUX_FBX_ANIMATED_FIXTURE, error);
    Require(model && model->submeshes.size() == 1, "Animated FBX fixture failed: " + error);
    const auto renderModel = le::ModelAsset::ReloadFbx(LUX_FBX_ANIMATED_FIXTURE, error);
    Require(renderModel && renderModel != model, "Reference poses must use an independent cache");
    le::PerspectiveCamera camera(le::ToRadians(40), 1.6f, .1f, 100);
    camera.SetPosition({1, .4f, 8});
    camera.SetTarget({1, .4f, 0});
    enum class PoseSource { Clip, Explicit, Edited };
    const auto capture = [&](double rightTime, bool gpuSkinning = false,
                             PoseSource source = PoseSource::Clip, bool rayShadows = false,
                             bool instanced = false) {
        Require(gpu.RequestFrameCapture(), "Animated frame capture request failed");
        BeginFrame(window, gpu);
        Require(gpu.Clear(Background.x, Background.y, Background.z, 1), "Animated clear failed");
        auto view = le::SceneRenderView::Unlit(le::DirectionalLight{});
        view.settings.rayTracing.shadows = rayShadows;
        renderer.BeginScene(camera, view);
        for (int instance = 0; instance < 2; ++instance) {
            const double time = instance == 0 ? 0 : rightTime;
            le::ModelPose pose;
            Require(model->Evaluate(time, 0, pose, error), error);
            le::Material3D material;
            material.doubleSided = true;
            material.gpuSkinning = gpuSkinning;
            material.gpuInstancing = instanced;
            material.albedoColor =
                instance == 0 ? le::Vec4{1, .05f, .05f, 1} : le::Vec4{.05f, 1, .05f, 1};
            const auto world = le::Mat4::Translate({instance == 0 ? -1.5f : 1.5f, 0, 0}) *
                               pose.nodeWorldTransforms[model->submeshes[0].node];
            if (source == PoseSource::Edited)
                for (auto& vertex : pose.submeshes.at(0))
                    vertex.position.x += .375;
            Require(renderer.DrawMeshAsset(LUX_FBX_ANIMATED_FIXTURE, world, material, 0, 0, time,
                                           static_cast<le::uint64>(instance + 1),
                                           source == PoseSource::Clip ? nullptr : &pose),
                    "Animated FBX draw failed: " + renderer.GetLastAssetError());
        }
        renderer.EndScene();
        Require(gpu.EndFrame(), "Animated frame presentation failed");
        le::GpuFrameCapture frame;
        Require(gpu.ReadFrameCapture(frame) && !frame.rgba.empty(), "Animated readback failed");
        Require(renderer.GetStats().meshCount == 2 && gpu.GetCounters().validationErrors == 0,
                "Animated FBX draws or validation failed");
        return frame;
    };
    const auto first = capture(.25);
    const auto second = capture(.75);
    const auto centroid = [&](const le::GpuFrameCapture& frame, bool green) {
        double sum = 0;
        size_t count = 0;
        for (le::uint32 y = 0; y < frame.height; ++y)
            for (le::uint32 x = 0; x < frame.width; ++x) {
                const auto index = (static_cast<size_t>(y) * frame.width + x) * 4;
                const int red = frame.rgba[index], value = frame.rgba[index + 1];
                if ((green && value > 60 && value > red * 2) ||
                    (!green && red > 60 && red > value * 2)) {
                    sum += x;
                    ++count;
                }
            }
        Require(count > 100, "Animated FBX instance did not produce visible pixels");
        return sum / static_cast<double>(count);
    };
    const double redFirst = centroid(first, false), redSecond = centroid(second, false);
    const double greenFirst = centroid(first, true), greenSecond = centroid(second, true);
    Require(std::abs(redSecond - redFirst) < 1.0 && greenSecond - greenFirst > 40 &&
                greenFirst - redFirst > 100,
            "CPU skinning/GPU updates did not preserve independently animated instances");

    const auto pairDispatches = gpu.GetInfo().deviceType == "The Forge / Direct3D 12" ? 1u : 2u;
    const auto accelerated = capture(.75, true);
    Require(gpu.GetFrameStats().skinningDispatches == pairDispatches,
            "enabling GPU skinning on a paused pose must replace both cached CPU meshes");
    Require(std::abs(centroid(accelerated, false) - redSecond) < 1 &&
                std::abs(centroid(accelerated, true) - greenSecond) < 1,
            "changing skinning paths moved an animated instance");
    const auto cpuAgain = capture(.75);
    Require(gpu.GetFrameStats().skinningDispatches == 0 && cpuAgain.rgba == second.rgba,
            "disabling GPU skinning must restore the original CPU result");
    const auto explicitCpu = capture(.75, false, PoseSource::Explicit);
    Require(gpu.GetFrameStats().skinningDispatches == 0 && explicitCpu.rgba == cpuAgain.rgba,
            "CPU render poses must match full CPU geometry after switching from GPU skinning");
    if (gpu.GetInfo().rayTracing) {
        capture(.75);
        capture(.75, false, PoseSource::Clip, true);
        const auto rayStats = gpu.GetFrameStats();
        Require(rayStats.rayTracedPasses && rayStats.accelerationStructureBuilds >= 2,
                "paused raster meshes must rejoin the ray-traced scene");
        Require(capture(.75).rgba == cpuAgain.rgba,
                "returning from ray tracing must preserve the CPU pose");
    }
    const auto gpuAgain = capture(.75, true);
    Require(gpu.GetFrameStats().skinningDispatches == pairDispatches &&
                gpuAgain.rgba == accelerated.rgba,
            "re-enabling GPU skinning must restore the same animated geometry");
    const auto fullPose = capture(.75, true, PoseSource::Explicit);
    Require(gpu.GetFrameStats().skinningDispatches == pairDispatches &&
                fullPose.rgba == accelerated.rgba,
            "compact skinning must match the full pose on the same GPU");
    const auto edited = capture(.75, true, PoseSource::Edited);
    Require(gpu.GetFrameStats().skinningDispatches == 0 &&
                centroid(edited, true) > centroid(fullPose, true) + 10,
            "nonlinear overrides must use their edited geometry");
    const auto restored = capture(.75, true);
    Require(gpu.GetFrameStats().skinningDispatches == pairDispatches &&
                restored.rgba == accelerated.rgba,
            "returning from an override must restore the original pose");

    BeginFrame(window, gpu);
    le::Material3D retryMaterial;
    retryMaterial.doubleSided = retryMaterial.gpuSkinning = true;
    for (const double time : {.25, .75}) {
        renderer.BeginScene(camera, le::SceneRenderView::Unlit(le::DirectionalLight{}));
        Require(renderer.DrawMeshAsset(LUX_FBX_ANIMATED_FIXTURE, le::Mat4::Identity(),
                                       retryMaterial, 0, 0, time, 2),
                "the second palette write in one frame must fall back to CPU geometry");
        renderer.EndScene();
    }
    Require(gpu.EndFrame() && gpu.GetFrameStats().skinningDispatches == 1,
            "a pending palette must never be overwritten");
    const auto retry = capture(.75, true);
    Require(gpu.GetFrameStats().skinningDispatches == 1 && retry.rgba == accelerated.rgba,
            "a paused instance must retry a transient GPU skin update on the next frame");
    Require(capture(.75, true).rgba == retry.rgba && gpu.GetFrameStats().skinningDispatches == 0,
            "a recovered paused pose must not be submitted twice");

    if (pairDispatches == 1) {
        const auto grouped = capture(.75, true, PoseSource::Clip, false, true);
        Require(grouped.rgba == accelerated.rgba && gpu.GetFrameStats().instancedDrawCalls &&
                    !gpu.GetFrameStats().skinningDispatches,
                "paused skin instances must preserve independent deformations");
        const auto changed = capture(.25, true, PoseSource::Clip, false, true);
        Require(gpu.GetFrameStats().instancedDrawCalls &&
                    gpu.GetFrameStats().skinningDispatches == 1 &&
                    changed.rgba == capture(.25, true).rgba,
                "a moving instance and a paused instance must match separate draws");
        const auto asset = le::ModelAsset::ReloadFbx(LUX_FBX_ANIMATED_FIXTURE, error);
        Require(bool(asset), error);
        le::Scene scene;
        for (int i = 0; i < 256; ++i) {
            auto entity = scene.CreateEntity("Skin");
            auto& mesh = entity.AddComponent<le::MeshRendererComponent>();
            mesh.meshPath = LUX_FBX_ANIMATED_FIXTURE;
            mesh.modelSubmesh = 0;
            mesh.material.gpuSkinning = true;
            auto& motion = entity.AddComponent<le::ModelAnimationComponent>();
            motion.modelPath = mesh.meshPath;
            motion.nodeIndex = asset->submeshes[0].node;
            motion.time = i / 256.;
            motion.clip = 0;
        }
        scene.OnUpdate(1. / 60);
        BeginFrame(window, gpu);
        Require(gpu.Clear(0, 0, 0, 1), "skin batch clear failed");
        renderer.BeginScene(camera, le::SceneRenderView::Unlit(le::DirectionalLight{}));
        // Reject fresh evaluations so a lost frame sample cannot pass by recomputing it.
        asset->nodes.emplace_back();
        bool submitted = true;
        retryMaterial.gpuInstancing = true;
        for (int i = 0; i < 514; ++i)
            submitted &= renderer.DrawMeshAsset(LUX_FBX_ANIMATED_FIXTURE, le::Mat4::Identity(),
                                                retryMaterial, 0, 0, (i % 256) / 256., 5000 + i);
        asset->nodes.pop_back();
        renderer.EndScene();
        Require(gpu.EndFrame() && submitted && renderer.GetLastAssetError().empty(),
                "all 256 scene-owned skin phases must survive history eviction");
        Require(gpu.GetFrameStats().skinningDispatches == 34,
                "after 32 full batches the final two skins must dispatch independently");
        Require(gpu.GetFrameStats().uploadBytes < 1024,
                "instances of one model must upload the immutable triangle only once");
        Require(gpu.GetFrameStats().instancedObjects >= 256 && gpu.GetFrameStats().drawCalls >= 258,
                "skin streams beyond the scene descriptor limit must draw independently");
    }

    const auto path = fs::temp_directory_path() /
                      ("lux-fbx-snapshot-" + std::to_string(SDL_GetTicksNS()) + ".fbx");
    fs::copy_file(LUX_FBX_ANIMATED_FIXTURE, path);

    struct Cleanup {
        fs::path file;

        ~Cleanup() {
            std::error_code error;
            fs::remove(file, error);
        }
    } cleanup{path};

    const auto drawSnapshot = [&](bool replace, bool warning) {
        BeginFrame(window, gpu);
        Require(gpu.Clear(0, 0, 0, 1), "FBX snapshot clear failed");
        renderer.BeginScene(camera, le::SceneRenderView::Unlit(le::DirectionalLight{}));
        const bool left =
            renderer.DrawMeshAsset(Utf8(path), le::Mat4::Identity(), {}, 0, 0, .25, 1);
        if (replace)
            std::ofstream(path, std::ios::binary | std::ios::trunc) << "invalid";
        const bool right =
            renderer.DrawMeshAsset(Utf8(path), le::Mat4::Translate({1, 0, 0}), {}, 0, 0, .75, 2);
        renderer.EndScene();
        Require(gpu.EndFrame(), "FBX snapshot presentation failed");
        Require(left && right && !renderer.GetLastAssetError().empty() == warning,
                "a scene must draw one FBX revision and recheck on the next scene");
    };
    drawSnapshot(true, false);
    drawSnapshot(false, true);
    fs::copy_file(LUX_FBX_ANIMATED_FIXTURE, path, fs::copy_options::overwrite_existing);
    drawSnapshot(false, false);

    if (gpu.GetInfo().deviceType == "The Forge / Direct3D 12") {
        const auto asset = le::ModelAsset::ReloadFbx(Utf8(path), error);
        le::ModelPose pose;
        Require(asset && asset->Evaluate(0, 0, pose, error), "CPU stream history fixture");
        auto padding = pose.submeshes.front().front();
        padding.weights.clear();
        constexpr size_t vertices = 147456;
        constexpr le::uint32 count = 8;
        asset->submeshes.front().vertices.resize(vertices, padding);
        pose.submeshes.front().resize(vertices, padding);
        auto view = le::SceneRenderView::Unlit(le::DirectionalLight{});
        view.settings.temporalAntialiasing = true;
        camera.SetHistoryId(8123);
        le::Renderer3D::Context streams(&gpu);
        le::Material3D streamMaterial;
        streamMaterial.gpuInstancing = true;
        for (int frame = 0; frame < 5; ++frame) {
            BeginFrame(window, gpu);
            Require(gpu.Clear(0, 0, 0, 1), "CPU stream clear");
            streams.BeginScene(camera, view);
            pose.submeshes.front().front().position.x += .01;
            for (le::uint32 i = 0; i < count; ++i)
                Require(streams.DrawMeshAsset(Utf8(path), le::Mat4::Identity(), streamMaterial, 0,
                                              0, 0, i + 1, &pose),
                        "CPU stream draw failed");
            streams.EndScene();
            Require(gpu.EndFrame() && streams.GetLastAssetError().empty(), "CPU stream submission");
            if (frame >= 3)
                Require(gpu.GetFrameStats().uploadWaitMs == 0,
                        "independent CPU skins must not wait for a buffer copy when instancing is "
                        "requested");
            if (frame)
                Require(gpu.GetFrameStats().deformedMotionDraws == count &&
                            gpu.GetFrameStats().uploadBytes ==
                                count * vertices * sizeof(le::RenderVertex),
                        "CPU staging must not evict previous positions or re-upload indices");
        }
    }

    Require(gpu.RequestFrameCapture(), "Cache lifetime capture request failed");
    BeginFrame(window, gpu);
    Require(gpu.Clear(Background.x, Background.y, Background.z, 1), "Cache lifetime clear failed");
    renderer.BeginScene(camera, le::SceneRenderView::Unlit(le::DirectionalLight{}));
    le::ModelPose rest;
    Require(model->Evaluate(0, -1, rest, error), error);
    const auto world = rest.nodeWorldTransforms[model->submeshes[0].node];
    le::Material3D red;
    red.albedoColor = {1, .05f, .05f, 1};
    red.doubleSided = true;
    // Exceed the 4096-entry LRU within one scene. The first visible draw must retain its
    // buffers through EndScene(), even though later offscreen instances evict its cache entry.
    for (le::uint64 instance = 100; instance < 4200; ++instance) {
        const auto placement = instance == 100 ? world : le::Mat4::Translate({1000, 0, 0}) * world;
        Require(
            renderer.DrawMeshAsset(LUX_FBX_ANIMATED_FIXTURE, placement, red, 0, -1, 0, instance),
            "FBX cache eviction retired a queued draw");
    }
    renderer.EndScene();
    Require(renderer.GetLastAssetError().empty(), "FBX queued mesh resources expired");
    Require(gpu.EndFrame(), "Cache lifetime presentation failed");
    le::GpuFrameCapture retained;
    Require(gpu.ReadFrameCapture(retained), "Cache lifetime readback failed");
    (void)centroid(retained, false);
    Require(gpu.GetCounters().validationErrors == 0,
            "FBX cache eviction caused GPU validation errors");
}

int Run(const fs::path& capturePath) {
    if (DisplayUnavailable()) {
        std::cout << "SKIP: the FBX GPU gallery requires a window-system display\n";
        return 77;
    }
    VideoLifetime video;
    le::Window window;
    le::WindowProps props;
    props.title = "LuxEngine CC0 FBX basic model gallery";
    props.width = 1280;
    props.height = 800;
    props.resizable = false;
    const bool windowInitialized = window.Initialize(props);
    Require(windowInitialized,
            std::string("Gallery window initialization failed: ") + SDL_GetError());
    le::GpuDevice gpu;
    le::GpuDeviceConfig configuration;
    configuration.vsync = false;
    const bool gpuInitialized = gpu.Initialize(window, configuration);
    Require(gpuInitialized, "GPU initialization failed: " + gpu.GetLastError());
    std::cout << "GPU: " << gpu.GetInfo().deviceName << " / " << gpu.GetInfo().deviceType << '\n';
    AssetLifetime assets;
    le::Renderer3D::Context renderer(&gpu);
    const auto library = le::BasicModelLibrary::FindLibraryDirectory();
    Require(!library.empty(), "The installed CC0 basic model library was not found");
    const auto models = LoadGallery(library);
    const auto texture = Utf8(library / "Textures/colormap.png");
    int textureWidth = 0, textureHeight = 0;
    Require(le::AssetManager::ValidateTextureFile(texture, &textureWidth, &textureHeight) &&
                textureWidth == 512 && textureHeight == 512,
            "The shared CC0 colormap is missing or invalid");
    le::uint32 width = 0, height = 0;
    Require(window.GetFramebufferSize(width, height) && width > 0 && height > 0,
            "Gallery framebuffer dimensions are unavailable");
    le::PerspectiveCamera camera(le::ToRadians(40), static_cast<float>(width) / height, .1f, 100);
    camera.SetPosition({0, 9, 13});
    camera.SetTarget({0, .5f, 0});
    const auto background = Capture(window, gpu, renderer, camera, models, {}, false);
    const auto textured = Capture(window, gpu, renderer, camera, models, texture, true);
    if (!capturePath.empty()) {
        SaveCapture(capturePath, textured);
        std::cout << "Gallery PNG: " << Utf8(capturePath) << '\n';
    }
    const auto untextured = Capture(window, gpu, renderer, camera, models, {}, true);
    CheckPixels(models, camera, background, textured, untextured);
    CheckAnimatedModel(window, gpu, renderer);
    Require(le::AssetManager::GetCachedMeshCount() == models.size(),
            "The gallery did not retain all imported FBX models");
    Require(le::AssetManager::GetAssetError(texture, true).empty(),
            "The shared colormap reported an asset error");
    Require(gpu.WaitIdle(), "Waiting for the FBX gallery GPU work failed");
    std::cout
        << "PASS: ten CC0 FBX meshes rendered with the shared colormap and valid GPU output\n";
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    std::cout.setf(std::ios::unitbuf);
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) == "--help")) {
        std::cout << "Usage: LuxFbxRenderTests [gallery.png]\n";
        return argc > 2 ? 1 : 0;
    }
    try {
        fs::path capturePath;
        if (argc == 2) {
            const std::string_view value(argv[1]);
            capturePath = fs::path(
                std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size()));
        }
        return Run(capturePath);
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
