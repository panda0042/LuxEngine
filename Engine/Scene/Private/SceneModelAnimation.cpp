#include "PoseWorkers.hpp"
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace LuxEngine {

void Scene::UpdateModelAnimations(double dt, FrameModels& models) {
    const auto actors = GetComponentEntityIds<ModelAnimationComponent>();
    if (actors.empty())
        return;
    constexpr size_t poseBudget = 32ull << 20;
    size_t remainingPoseBytes = poseBudget;

    struct Sample {
        FrameModel* frame;
        double time;
        int32 clip;
        std::optional<bool> normals;
        Ref<ModelSkinningPose> prepared;
        std::span<const ModelTransform> nodes;
        std::vector<ModelTransform> overflow;

        void Compute() noexcept {
            try {
                prepared = frame->asset->ComputeSkinningPose(time, clip, *normals);
            } catch (...) {
                // The ordered pass retries failed jobs through the normal CPU fallback.
                prepared.reset();
            }
        }
    };

    struct Playback {
        ModelAnimationComponent* motion;
        TransformComponent* transform;
        double time;
        bool playing;
        bool started;
        Sample* sample;
    };

    std::map<std::tuple<std::string_view, int32, double>, Sample> modelPoses;
    std::vector<Sample*> requests;
    std::vector<Playback> updates;
    requests.reserve(actors.size());
    updates.reserve(actors.size());
    const auto& settings = settings_.render3D;
    bool allowGpu = !settings.rayTracing.Enabled() && settings.radianceCascades.strength == 0 &&
                    !(settings.fog.density > 0 && settings.fog.rayTracedShadows);

    struct ModelPath {
        FrameModels::value_type* entry = nullptr;
        std::optional<bool> normals;
    };

    std::unordered_map<std::string_view, ModelPath> paths;
    if (allowGpu) {
        ForEachComponent<PointLightComponent>([&](uint32, const PointLightComponent& light) {
            if (light.enabled && light.castsShadow && light.intensity > 0 && light.radius > 0)
                allowGpu = false;
        });
    }
    // An imported rig's transform nodes can precede its first mesh in entity order.
    for (const auto id : actors) {
        const auto* mesh = TryGetComponent<MeshRendererComponent>(id);
        const auto& motion = GetComponent<ModelAnimationComponent>(id);
        if (!mesh || mesh->modelSubmesh < 0 || motion.mixedPose || motion.clip < 0 ||
            mesh->meshPath != motion.modelPath)
            continue;
        auto& normals = paths[motion.modelPath].normals;
        normals = normals.value_or(false) || !allowGpu || !mesh->material.gpuSkinning;
    }
    for (const auto id : actors) {
        auto* animation = TryGetComponent<ModelAnimationComponent>(id);
        auto* transform = TryGetComponent<TransformComponent>(id);
        if (animation && animation->mixedPose)
            continue;
        if (!animation || !transform || animation->modelPath.empty() ||
            !std::isfinite(animation->time) || !std::isfinite(animation->speed))
            continue;
        auto& path = paths[animation->modelPath];
        if (!path.entry) {
            auto [it, inserted] = models.try_emplace(ResolveAssetPath(animation->modelPath));
            if (inserted) {
                std::string error;
                it->second.asset = ModelAsset::LoadFbx(it->first, error);
            }
            path.entry = &*it;
        }
        auto* found = path.entry;
        const auto& model = found->second.asset;
        if (!model || animation->nodeIndex >= model->nodes.size() || animation->clip < -1 ||
            (animation->clip >= 0 &&
             static_cast<size_t>(animation->clip) >= model->animations.size()))
            continue;
        Playback update{
            animation, transform, animation->time, animation->playing, animation->playbackStarted,
            nullptr};
        if (update.playing && animation->clip >= 0) {
            const double duration = model->animations[animation->clip].duration;
            if (!std::isfinite(duration) || duration < 0)
                continue;
            const bool reverseStart =
                !update.started && update.time == 0 && animation->speed < 0 && !animation->loop;
            const double start = reverseStart ? duration : update.time;
            const double next = start + dt * animation->speed;
            if (!std::isfinite(next))
                continue;
            update.started |= next != start;
            if (duration > 0 && animation->loop) {
                update.time = std::fmod(next, duration);
                if (update.time < 0)
                    update.time += duration;
            } else {
                update.time = std::clamp(next, 0.0, duration);
                if (next < 0 || next >= duration || (next == 0 && animation->speed < 0))
                    update.playing = false;
            }
        }
        if (animation->applyNodeTransform && animation->clip >= 0) {
            const auto key =
                std::tuple{std::string_view(found->first), animation->clip, update.time};
            auto [pose, fresh] = modelPoses.try_emplace(key);
            update.sample = &pose->second;
            if (fresh) {
                auto& sample = pose->second;
                sample.frame = &found->second;
                sample.time = update.time;
                sample.clip = animation->clip;
                sample.normals = path.normals;
                requests.push_back(&sample);
            }
        }
        updates.push_back(update);
    }

    // Publish in entity order so scheduling cannot change cache eviction or the scene budget.
    const auto publish = [&](Sample& sample) {
        auto& frame = *sample.frame;
        const auto& model = frame.asset;
        const auto retain = [&](const auto& pose, auto& storage, size_t bytes) {
            if (bytes && bytes <= remainingPoseBytes &&
                frame.poses.size() + frame.skinningPoses.size() <
                    ModelSkinningPose::MaxFrameSamples &&
                frame.poses.size() < 64) {
                storage.push_back(pose);
                remainingPoseBytes -= bytes;
                sample.nodes = pose->nodeLocalTransforms;
            } else {
                sample.overflow = pose->nodeLocalTransforms;
                sample.nodes = sample.overflow;
            }
        };
        std::string error;
        if (sample.normals) {
            auto pose = model->EvaluateSkinningPose(sample.time, sample.clip, *sample.normals,
                                                    error, std::move(sample.prepared));
            if (pose) {
                retain(pose, frame.skinningPoses, pose->bytes);
                return;
            }
        }
        if (auto pose = model->EvaluateShared(sample.time, sample.clip, error))
            retain(pose, frame.poses, model->FbxPoseBytes());
    };
    constexpr size_t minJobs = 8;
    constexpr size_t minVertices = 16384;
    std::array<Sample*, 64> jobs;
    for (size_t first = 0; first < requests.size();) {
        size_t end = first, count = 0, vertices = 0, bytes = 0;
        if (requests.size() - first >= minJobs) {
            while (end < requests.size() && count < jobs.size()) {
                auto* sample = requests[end];
                const auto& model = sample->frame->asset;
                if (sample->normals && model->SkinJobBytes() <= poseBudget) {
                    const auto work =
                        model->PendingSkinVertices(sample->time, sample->clip, *sample->normals);
                    if (work) {
                        if (model->SkinJobBytes() > poseBudget - bytes)
                            break;
                        jobs[count++] = sample;
                        bytes += model->SkinJobBytes();
                        vertices += work;
                    }
                }
                ++end;
            }
            if (count >= minJobs && vertices >= minVertices) {
                static PoseWorkers<Sample> pool;
                pool.Run({jobs.data(), count});
            }
        } else {
            end = requests.size();
        }
        while (first < end)
            publish(*requests[first++]);
    }
    for (const auto& update : updates) {
        auto& motion = *update.motion;
        if (update.sample) {
            const auto nodes = update.sample->nodes;
            if (motion.nodeIndex >= nodes.size())
                continue;
            const auto& node = nodes[motion.nodeIndex];
            update.transform->position = node.position;
            update.transform->rotation = node.rotation;
            update.transform->scale = node.scale;
        }
        motion.time = update.time;
        motion.playing = update.playing;
        motion.playbackStarted = update.started;
    }
}

} // namespace LuxEngine
