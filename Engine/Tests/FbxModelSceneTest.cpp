#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/SceneManager.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <thread>

namespace {
using namespace LuxEngine;
namespace fs = std::filesystem;

void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

bool Near(double left, double right) {
    return std::abs(left - right) < .001;
}

void NestedStreamingAssets(const fs::path& fixture, const fs::path& directory) {
    const auto model = directory / "nested.fbx";
    const auto leafPath = directory / "leaf.lux";
    const auto middlePath = directory / "middle.lux";
    fs::copy_file(fixture, model);
    Scene leaf, middle, world;
    auto& mesh = leaf.CreateEntity("Leaf mesh").AddComponent<MeshRendererComponent>();
    mesh.meshPath = model.string();
    mesh.modelSubmesh = 0;
    SceneManager manager;
    std::string error;
    Check(SceneManager::Save(leaf, leafPath, {}, error), "save the leaf with its FBX mesh");
    Check(manager.AddSceneInstance(middle, leafPath, SceneReferenceMode::Nested, error) &&
              SceneManager::Save(middle, middlePath, {}, error),
          "save the middle scene containing a nested leaf");
    const auto outer =
        manager.AddSceneInstance(world, middlePath, SceneReferenceMode::Nested, error);
    Check(outer && world.GetChildren(outer).size() == 1, "instantiate the outer region");
    const auto inner = world.GetChildren(outer).front();
    Check(manager.ConfigureStreaming(world, inner, {0, 0}, 5, 8, error) &&
              manager.UnloadInstance(world, inner, error),
          "unload only the inner region before streaming it back");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!world.GetComponent<SceneReferenceComponent>(inner).loaded) {
        Check(std::chrono::steady_clock::now() < deadline, "nested streaming timed out");
        Check(manager.UpdateStreaming(world, {0, 0}, error), "stream the nested region");
        std::this_thread::yield();
    }
    manager.ClearCache();
    std::weak_ptr<ModelAsset> retained = ModelAsset::LoadFbx(model.string(), error);
    Check(manager.GetStreamingStats().loadedRegions == 1 && !retained.expired(),
          "the streamed inner region owns its prepared FBX model");
    Check(manager.UnloadInstance(world, outer, error) && !world.IsAlive(inner),
          "unloading the outer region removes the nested root");
    Check(retained.expired(), "unloading the outer region releases the nested model");
}

void AsyncAssets(const fs::path& fixture, const fs::path& directory) {
    const auto file = directory / "preloaded.fbx";
    const auto path = directory / "preloaded.lux";
    fs::copy_file(fixture, file);
    Scene source;
    auto actor = source.CreateEntity("Preloaded");
    auto& mesh = actor.AddComponent<MeshRendererComponent>();
    mesh.meshPath = file.string();
    mesh.modelSubmesh = 0;
    std::string error;
    Check(SceneManager::Save(source, path, {}, error), "save preload fixture");
    {
        SceneManager cached;
        Check(cached.Preload(path, error) && cached.IsPreloaded(path),
              "cache the scene synchronously before requesting an asynchronous load");
        auto loaded = cached.LoadAsync(path).get();
        cached.ClearCache();
        std::weak_ptr<ModelAsset> warm = ModelAsset::LoadFbx(file.string(), error);
        Check(loaded && !warm.expired(),
              "an asynchronous cache hit prepares and retains the model before rendering");
        loaded.scene.reset();
        Check(warm.expired(), "the asynchronously loaded scene releases its prepared model");
    }
    SceneManager manager;
    auto task = manager.PreloadAsync(path);
    Check(task.get() && manager.IsPreloaded(path), "prepare model with scene on worker");
    std::weak_ptr<ModelAsset> retained = ModelAsset::LoadFbx(file.string(), error);
    Check(!retained.expired(), "preload retains the parsed model before the first render");
    auto active = manager.Load(path);
    manager.ClearCache();
    Check(active && !retained.expired(), "active scene owns the warm model after cache clear");
    const auto original = retained.lock()->submeshes.front().vertices.front().position;
    std::ofstream(file, std::ios::binary | std::ios::trunc) << "invalid";
    auto broken = manager.LoadAsync(path).get();
    Check(broken && !ModelAsset::LoadFbx(file.string(), error) && !error.empty() &&
              retained.lock()->submeshes.front().vertices.front().position == original,
          "failed preparation preserves the scene and the last valid model");
    fs::rename(file, directory / "rejected-preload.fbx");
    fs::copy_file(fixture, file);
    auto recovered = manager.LoadAsync(path).get();
    std::weak_ptr<ModelAsset> replacement = ModelAsset::LoadFbx(file.string(), error);
    Check(recovered && !replacement.expired() && replacement.lock() != retained.lock(),
          "a repaired model is prepared under a fresh revision");
    active.scene.reset();
    recovered.scene.reset();
    Check(retained.expired() && replacement.expired(),
          "dropping scenes releases preparation leases");
}

void PreserveFinishedPose(const fs::path& fixture, const fs::path& directory) {
    std::string error;
    const auto model = ModelAsset::LoadFbx(fixture.string(), error);
    Check(model && !model->animations.empty(), error.c_str());
    Scene scene;
    auto owner = scene.CreateEntity("Animation owner");
    const auto ownerId = owner.GetId();
    auto mesh = scene.CreateEntity("Animated mesh");
    const auto meshId = mesh.GetId();
    Check(scene.SetParent(meshId, ownerId, false), "animated mesh attaches to its owner");
    auto& renderer = mesh.AddComponent<MeshRendererComponent>();
    renderer.meshPath = fixture.string();
    renderer.modelSubmesh = 0;
    mesh.AddComponent<ModelAnimationComponent>().modelPath = renderer.meshPath;
    auto& animation = owner.AddComponent<AnimationComponent>();
    animation.clip.duration = model->animations.front().duration;
    animation.clip.loop = false;
    animation.clip.modelPath = renderer.meshPath;
    animation.clip.modelClip = 0;
    scene.OnUpdate(animation.clip.duration);
    const auto& finished = mesh.GetComponent<ModelAnimationComponent>();
    const auto pose = finished.mixedPose;
    const auto revision = finished.poseRevision;
    Check(!animation.playing && pose && finished.poseOwner == ownerId && revision != 0,
          "one-shot animation stops with a mixed FBX pose");

    Scene unrelated;
    unrelated.CreateEntity("Unrelated entity");
    const auto path = directory / "unrelated.lux";
    Check(SceneManager::Save(unrelated, path, {}, error), error.c_str());
    SceneManager manager;
    const auto root = manager.AddSceneInstance(scene, path, SceneReferenceMode::Nested, error);
    Check(root != 0, error.c_str());
    const auto checkPose = [&] {
        scene.OnUpdate(scene.GetSettings().fixedStep);
        const auto& preserved = scene.GetComponent<ModelAnimationComponent>(meshId);
        Check(!scene.GetComponent<AnimationComponent>(ownerId).playing &&
                  preserved.mixedPose == pose && preserved.poseOwner == ownerId &&
                  preserved.poseRevision == revision,
              "composing an unrelated scene must preserve a finished FBX pose");
    };
    checkPose();
    Check(manager.RefreshInstance(scene, root, error), error.c_str());
    checkPose();
}

void ShareFrameSamples(const fs::path& fixture, bool gpuSkinning) {
    std::string error;
    auto model = ModelAsset::ReloadFbx(fixture.string(), error);
    Check(model && model->submeshes.size() == 1, "load skinned frame fixture");
    auto first = model->EvaluateShared(.125, 0, error);
    std::weak_ptr<const ModelPose> retained = first;
    Scene scene;
    for (int phase = 1; phase <= 6; ++phase) {
        auto actor = scene.CreateEntity("Actor");
        auto& mesh = actor.AddComponent<MeshRendererComponent>();
        mesh.meshPath = fixture.string();
        mesh.modelSubmesh = 0;
        mesh.material.gpuSkinning = gpuSkinning;
        auto& motion = actor.AddComponent<ModelAnimationComponent>();
        motion.modelPath = mesh.meshPath;
        motion.nodeIndex = model->submeshes[0].node;
        motion.clip = 0;
        motion.time = phase * .125;
        motion.playing = false;
    }
    scene.OnUpdate(.016);
    first.reset();
    Check(!retained.expired() && model->EvaluateShared(.125, 0, error) == retained.lock(),
          "render can access the same frame pose after other actors updated");
    for (const auto id : scene.GetComponentEntityIds<ModelAnimationComponent>())
        scene.GetComponent<ModelAnimationComponent>(id).time += .01;
    scene.OnUpdate(.016);
    Check(retained.expired(), "a one-off pose is released after the next update");
}

void IndependentPhases(const fs::path& fixture) {
    std::string error;
    const auto source = ModelAsset::ReloadFbx(fixture.string(), error);
    Check(source && !source->animations.empty(), "load independent reference animation");
    const auto model = ModelAsset::ReloadFbx(fixture.string(), error);
    Check(model && model != source, "use an independent model for scene evaluation");
    const auto bone = model->submeshes.at(0).bones.at(0).node;
    Scene scene;
    for (int i = 0; i < 80; ++i) {
        auto actor = scene.CreateEntity("Walker");
        auto& motion = actor.AddComponent<ModelAnimationComponent>();
        motion.modelPath = fixture.string();
        motion.nodeIndex = bone;
        motion.clip = 0;
        motion.playing = true;
        motion.speed = i % 2 ? -1.125 : .875;
        motion.time = i / 80.;
    }
    const auto ids = scene.GetComponentEntityIds<ModelAnimationComponent>();
    auto& invalid = scene.GetComponent<ModelAnimationComponent>(ids.front());
    invalid.clip = 9;
    for (int tick = 0; tick < 8; ++tick) {
        scene.OnUpdate(.03125);
        for (auto id : ids) {
            const auto& motion = scene.GetComponent<ModelAnimationComponent>(id);
            const auto& actual = scene.GetComponent<TransformComponent>(id);
            if (motion.clip == 9) {
                Check(actual.position == Vec3{}, "a rejected track must not change its transform");
                continue;
            }
            const auto pose = source->EvaluateShared(motion.time, motion.clip, error);
            Check(pose && error.empty(), "evaluate a reference phase");
            const auto& expected = pose->nodeLocalTransforms.at(bone);
            Check(actual.position == expected.position && actual.rotation == expected.rotation &&
                      actual.scale == expected.scale,
                  "independent speeds, reverse loops and overflow phases match serial sampling");
        }
        invalid.clip = 0;
    }
}

void FailedPosePlayback(const fs::path& fixture) {
    std::string error;
    const auto model = ModelAsset::ReloadFbx(fixture.string(), error);
    Check(model && !model->animations.empty(), "load playback failure fixture");
    const auto bone = model->submeshes.at(0).bones.at(0).node;
    Scene scene;
    auto actor = scene.CreateEntity("Recoverable");
    auto& motion = actor.AddComponent<ModelAnimationComponent>();
    motion.modelPath = fixture.string();
    motion.nodeIndex = bone;
    motion.clip = 0;
    motion.playing = true;
    motion.loop = false;
    motion.time = .875;
    auto& mesh = actor.AddComponent<MeshRendererComponent>();
    mesh.meshPath = motion.modelPath;
    mesh.modelSubmesh = 0;
    auto& transform = actor.GetComponent<TransformComponent>();
    transform.position = {7, 8, 9};
    model->nodes.emplace_back();
    scene.OnUpdate(.25);
    Check(motion.time == .875 && motion.playing && !motion.playbackStarted &&
              transform.position == Vec3{7, 8, 9},
          "a rejected pose must preserve playback state and transform");
    model->nodes.pop_back();
    scene.OnUpdate(.25);
    Check(motion.time == 1 && !motion.playing && motion.playbackStarted &&
              Near(transform.position.x, 2),
          "a repaired pose must advance once, including the endpoint");
}

void ConcurrentSkinning(const fs::path& fixture, const fs::path& directory) {
    std::ifstream input(fixture);
    std::string text{std::istreambuf_iterator<char>(input), {}};
    std::string positions, indices, controls, weights;
    constexpr int count = 768;
    for (int i = 0; i < count; ++i) {
        if (i) {
            positions += ',';
            indices += ',';
            controls += ',';
            weights += ',';
        }
        positions += std::to_string(2 * (i / 3) + (i % 3 == 1)) + (i % 3 == 2 ? ",1,0" : ",0,0");
        indices += std::to_string(i % 3 == 2 ? -i - 1 : i);
        controls += std::to_string(i);
        weights += '1';
    }
    const auto start = text.find("Vertices:*9");
    const auto length = std::to_string(count);
    text.replace(start, text.find("LayerElementMaterial:", start) - start,
                 "Vertices:*" + std::to_string(3 * count) + " {a:" + positions +
                     "}\n PolygonVertexIndex:*" + length + " {a:" + indices + "}\n ");
    const auto cluster = text.find("Indexes:*3");
    text.replace(cluster, text.find("Transform:*16", cluster) - cluster,
                 "Indexes:*" + length + " {a:" + controls + "} Weights:*" + length +
                     " {a:" + weights + "}\n ");
    const auto file = directory / "many.fbx";
    std::ofstream(file) << text;
    std::string error;
    auto reference = ModelAsset::ReloadFbx(file.string(), error);
    auto shared = ModelAsset::ReloadFbx(file.string(), error);
    Check(shared && reference && shared != reference &&
              shared->submeshes.at(0).vertices.size() == count,
          "build independent skinned test models");
    const auto node = shared->submeshes.at(0).bones.at(0).node;
    const auto exercise = [&](bool gpu) {
        Scene scene;
        for (int i = 0; i < 80; ++i) {
            auto actor = scene.CreateEntity("Skin");
            auto& mesh = actor.AddComponent<MeshRendererComponent>();
            mesh.meshPath = file.string();
            mesh.modelSubmesh = 0;
            mesh.material.gpuSkinning = gpu;
            auto& motion = actor.AddComponent<ModelAnimationComponent>();
            motion.modelPath = mesh.meshPath;
            motion.nodeIndex = node;
            motion.clip = 0;
            motion.playing = true;
            motion.time = (i % 72) / 72.;
            motion.speed = i % 2 ? -1.125 : .875;
        }
        const auto ids = scene.GetComponentEntityIds<ModelAnimationComponent>();
        for (int step = 0; step < 5; ++step) {
            scene.OnUpdate(.03125);
            for (const auto id : ids) {
                const auto& motion = scene.GetComponent<ModelAnimationComponent>(id);
                const auto& transform = scene.GetComponent<TransformComponent>(id);
                std::string detail;
                const auto pose = reference->EvaluateShared(motion.time, 0, detail);
                Check(pose && transform.position == pose->nodeLocalTransforms[node].position &&
                          transform.rotation == pose->nodeLocalTransforms[node].rotation &&
                          transform.scale == pose->nodeLocalTransforms[node].scale,
                      "simultaneous scenes match the serial reference across batch boundaries");
            }
        }
    };
    auto other = std::async(std::launch::async, exercise, true);
    exercise(false);
    other.get();

    const auto brokenFile = directory / "inconsistent.fbx";
    fs::copy_file(file, brokenFile);
    const auto broken = ModelAsset::LoadFbx(brokenFile.string(), error);
    Check(broken != nullptr, "load isolated failure model");
    broken->nodes.emplace_back();
    Scene recovery;
    for (int i = 0; i < 32; ++i) {
        auto actor = recovery.CreateEntity("Retry");
        auto& mesh = actor.AddComponent<MeshRendererComponent>();
        mesh.meshPath = (i % 2 ? brokenFile : file).string();
        mesh.modelSubmesh = 0;
        auto& motion = actor.AddComponent<ModelAnimationComponent>();
        motion.modelPath = mesh.meshPath;
        motion.nodeIndex = node;
        motion.clip = 0;
        motion.time = i / 64.;
        motion.playing = true;
        motion.speed = .5;
        actor.GetComponent<TransformComponent>().position.x = 11;
    }
    recovery.OnUpdate(.125);
    for (const auto id : recovery.GetComponentEntityIds<ModelAnimationComponent>()) {
        const auto& motion = recovery.GetComponent<ModelAnimationComponent>(id);
        const bool failed = motion.modelPath == brokenFile.string();
        const auto x = recovery.GetComponent<TransformComponent>(id).position.x;
        Check(motion.playbackStarted == !failed && Near(x, failed ? 11. : 2 * motion.time),
              "failed jobs preserve their own state while other jobs finish");
    }
    broken->nodes.pop_back();
    recovery.OnUpdate(.125);
    for (const auto id : recovery.GetComponentEntityIds<ModelAnimationComponent>()) {
        const auto& motion = recovery.GetComponent<ModelAnimationComponent>(id);
        const auto x = recovery.GetComponent<TransformComponent>(id).position.x;
        Check(motion.playbackStarted && Near(x, 2 * motion.time),
              "the same worker pool recovers on the next update");
    }
}

void Run(const fs::path& fixture, const fs::path& directory) {
    std::string error;
    auto model = ModelAsset::LoadFbx(fixture.string(), error);
    Check(model != nullptr && !model->animations.empty(), error.c_str());
    const auto node = model->submeshes.at(0).bones.at(0).node;
    Scene scene;
    auto entity = scene.CreateEntity("FBX Bone");
    auto& animation = entity.AddComponent<ModelAnimationComponent>();
    animation.modelPath = fixture.string();
    animation.nodeIndex = node;
    animation.clip = 0;
    animation.playing = true;
    auto& mesh = entity.AddComponent<MeshRendererComponent>();
    mesh.meshPath = fixture.string();
    mesh.modelSubmesh = 0;
    scene.OnUpdate(.25);
    Check(Near(animation.time, .25) &&
              Near(entity.GetComponent<TransformComponent>().position.x, .5),
          "FBX scene runtime did not advance the clip and apply its node pose");
    animation.loop = false;
    scene.OnUpdate(2);
    Check(!animation.playing && Near(animation.time, 1) &&
              Near(entity.GetComponent<TransformComponent>().position.x, 2),
          "FBX non-looping animation did not stop at the endpoint");
    animation.loop = true;
    animation.playing = true;
    animation.speed = -1;
    animation.time = .25;
    scene.OnUpdate(.5);
    Check(Near(animation.time, .75), "FBX reverse playback did not wrap correctly");
    const auto position = entity.GetComponent<TransformComponent>().position.x;
    animation.applyNodeTransform = false;
    scene.OnUpdate(.1);
    Check(Near(entity.GetComponent<TransformComponent>().position.x, position),
          "FBX animation overwrote a transform with applyNodeTransform disabled");
    animation.clip = -1;
    animation.applyNodeTransform = true;
    entity.GetComponent<TransformComponent>().position.x = 42;
    scene.OnUpdate(.1);
    Check(Near(entity.GetComponent<TransformComponent>().position.x, 42),
          "Static imported FBX node reset a runtime-authored transform to the bind pose");
    animation.clip = 0;
    animation.applyNodeTransform = false;
    std::string data;
    Check(scene.SerializeToString(data), "FBX model scene could not be serialized");
    Scene restored;
    Check(restored.DeserializeFromString(data), "FBX model scene could not be restored");
    const auto& restoredAnimation = restored.GetComponent<ModelAnimationComponent>(entity.GetId());
    Check(restored.GetComponent<MeshRendererComponent>(entity.GetId()).modelSubmesh == 0 &&
              restoredAnimation.nodeIndex == node && restoredAnimation.clip == 0 &&
              Near(restoredAnimation.time, animation.time) && restoredAnimation.speed == -1 &&
              !restoredAnimation.applyNodeTransform,
          "FBX model selection or animation state was lost in serialization");
    const auto copies = restored.ImportEntities(scene, {entity.GetId()});
    const auto copy = copies.find(entity.GetId());
    Check(copy != copies.end() && restored.HasComponent<ModelAnimationComponent>(copy->second),
          "FBX animation was not copied during entity duplication");
    animation.time = std::numeric_limits<double>::infinity();
    Check(!scene.SerializeToString(data), "Non-finite FBX animation time was serialized");
    animation.time = .5;
    mesh.modelSubmesh = -2;
    Check(!scene.SerializeToString(data), "Invalid FBX submesh selector was serialized");
    mesh.modelSubmesh = 0;
    fs::create_directories(directory);
    const auto saved = directory / "saved.lux";
    Check(SceneManager::Save(scene, saved, {}, error), error.c_str());
    SceneManager manager;
    auto loaded = manager.Load(saved, error);
    Check(loaded != nullptr, error.c_str());
    const auto& loadedAnimation = loaded->GetComponent<ModelAnimationComponent>(entity.GetId());
    Check(fs::equivalent(fs::path(loadedAnimation.modelPath), fixture),
          "Scene Save As/reload changed the FBX model animation asset path");
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Expected the authored AnimatedTriangle.fbx fixture path\n";
        return 1;
    }
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("lux-fbx-scene-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        Run(std::filesystem::absolute(argv[1]), directory);
        NestedStreamingAssets(std::filesystem::absolute(argv[1]), directory);
        AsyncAssets(std::filesystem::absolute(argv[1]), directory);
        ShareFrameSamples(std::filesystem::absolute(argv[1]), false);
        ShareFrameSamples(std::filesystem::absolute(argv[1]), true);
        IndependentPhases(std::filesystem::absolute(argv[1]));
        FailedPosePlayback(std::filesystem::absolute(argv[1]));
        ConcurrentSkinning(std::filesystem::absolute(argv[1]), directory);
        PreserveFinishedPose(std::filesystem::absolute(argv[1]), directory);
        std::filesystem::remove_all(directory);
        std::cout << "FBX scene animation/serialization/relocation checks passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::filesystem::remove_all(directory);
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
