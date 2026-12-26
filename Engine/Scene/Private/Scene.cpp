#include "ScenePhysicsWorld.hpp"
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/Core/Log.hpp>
#include <LuxEngine/Physics/PhysicsEngine.hpp>
#include <LuxEngine/Renderer/Renderer2D/Renderer2D.hpp>
#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/PrefabLibrary.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <LuxEngine/Scene/SceneManager.hpp>
#include <LuxEngine/Testing/SceneSaveFault.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <mutex>
#include <numbers>
#include <random>
#include <sstream>
#include <thread>
#include <tuple>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace LuxEngine {
namespace {
std::atomic<uint32> nextRenderInstanceScope{1};
}

Scene::Scene()
    : renderInstanceScope_(nextRenderInstanceScope.fetch_add(1, std::memory_order_relaxed)) {}

Scene::~Scene() = default;

void Scene::BeginImportedGeneration() {
    lifetime_ = std::make_shared<Generation>();
    ++*scriptLifetime_;
    renderInstanceScope_ = nextRenderInstanceScope.fetch_add(1, std::memory_order_relaxed);
    collisionEvents2D_.clear();
    collisionEvents3D_.clear();
}

uint64 Scene::GetRenderInstanceId(uint32 id) const {
    return (static_cast<uint64>(renderInstanceScope_) << 32) | id;
}

Entity Scene::CreateEntity(const std::string& name) {
    if (nextEntityId_ == std::numeric_limits<uint32>::max())
        throw std::overflow_error("Entity IDs exhausted");
    const auto id = nextEntityId_++;
    entities_.insert(id);
    try {
        Entity entity{id, this};
        entity.AddComponent<TagComponent>(name);
        entity.AddComponent<TransformComponent>();
        return entity;
    } catch (...) {
        for (auto& [type, pool] : pools_)
            pool->Erase(id);
        entities_.erase(id);
        throw;
    }
}

void Scene::DestroyEntity(Entity entity) {
    if (entity.GetScene() != this || !entity.IsValid())
        return;
    DestroySubtrees({entity.GetId()});
}

void Scene::DestroyEntities(const std::vector<uint32>& roots) {
    std::vector<uint32> live;
    live.reserve(roots.size());
    for (const auto id : roots)
        if (IsAlive(id))
            live.push_back(id);
    DestroySubtrees(live);
}

void Scene::DestroySubtrees(const std::vector<uint32>& roots) {
    if (roots.empty())
        return;
    std::unordered_map<uint32, std::vector<uint32>> children;
    for (const auto id : GetComponentEntityIds<HierarchyComponent>())
        children[GetParent(id)].push_back(id);
    auto pending = roots;
    std::unordered_set<uint32> removed;
    while (!pending.empty()) {
        const auto id = pending.back();
        pending.pop_back();
        if (!removed.insert(id).second)
            continue;
        const auto found = children.find(id);
        if (found != children.end())
            pending.insert(pending.end(), found->second.begin(), found->second.end());
    }
    for (const auto id : removed) {
        RemovePhysicsBody(id);
        EraseReferenceIdentity(id);
        for (auto& [type, pool] : pools_)
            pool->Erase(id);
        entities_.erase(id);
    }
    RepairReferenceLinks();
}

std::vector<Entity> Scene::GetEntities() {
    std::vector<uint32> ids(entities_.begin(), entities_.end());
    std::sort(ids.begin(), ids.end());
    std::vector<Entity> result;
    result.reserve(ids.size());
    for (auto id : ids)
        result.emplace_back(id, this);
    return result;
}

Scene::WorldMatrices::WorldMatrices(const Scene& scene) : scene_(scene) {}

Mat4 Scene::WorldMatrices::World(uint32 id) {
    scene_.RequireAlive(id);
    chain_.clear();
    Mat4 parent;
    for (auto cursor = scene_.GetParent(id); cursor; cursor = scene_.GetParent(cursor)) {
        if (auto known = parents_.find(cursor); known != parents_.end()) {
            parent = known->second;
            break;
        }
        if (!scene_.IsAlive(cursor) || chain_.size() >= scene_.GetEntityCount())
            throw std::logic_error("Invalid scene hierarchy");
        chain_.push_back(cursor);
    }
    for (auto it = chain_.rbegin(); it != chain_.rend(); ++it) {
        if (auto* local = scene_.TryGetComponent<TransformComponent>(*it))
            parent = parent * local->GetTransform();
        parents_.emplace(*it, parent);
    }
    const auto* local = scene_.TryGetComponent<TransformComponent>(id);
    return local ? parent * local->GetTransform() : parent;
}

std::vector<Entity> Scene::GetEntitiesIn2DLayerOrder() {
    WorldMatrices transforms(*this);
    std::vector<std::pair<Entity, double>> depths;
    depths.reserve(entities_.size());
    for (const auto& entity : GetEntities()) {
        if (!entity.HasComponent<TransformComponent>())
            continue;
        const double depth = transforms.World(entity.GetId()).elements[14];
        if (std::isfinite(depth))
            depths.emplace_back(entity, depth);
    }
    std::stable_sort(depths.begin(), depths.end(),
                     [](const auto& a, const auto& b) { return a.second < b.second; });
    std::vector<Entity> result;
    result.reserve(depths.size());
    for (const auto& [entity, depth] : depths) {
        static_cast<void>(depth);
        result.push_back(entity);
    }
    return result;
}

namespace {
struct PhysicsBodies {
    std::vector<uint32> ordered;
    std::vector<uint32> planar;
    std::vector<uint32> spatial;
};

PhysicsBodies OrderPhysicsBodies(const Scene& scene, const std::vector<uint32>& colliders2D,
                                 const std::vector<uint32>& colliders3D,
                                 const std::vector<uint32>& characters) {
    const auto bodyCount = colliders2D.size() + colliders3D.size() + characters.size();
    const auto parented = [&scene](uint32 id) { return scene.GetParent(id) != 0; };
    if (!std::ranges::any_of(colliders2D, parented) &&
        !std::ranges::any_of(colliders3D, parented) && !std::ranges::any_of(characters, parented)) {
        PhysicsBodies result{{}, colliders2D, colliders3D};
        result.ordered.reserve(bodyCount);
        std::ranges::merge(colliders2D, colliders3D, std::back_inserter(result.ordered));
        if (!characters.empty()) {
            const auto count = result.ordered.size();
            result.ordered.insert(result.ordered.end(), characters.begin(), characters.end());
            std::inplace_merge(result.ordered.begin(), result.ordered.begin() + count,
                               result.ordered.end());
        }
        return result;
    }
    std::unordered_map<uint32, std::vector<uint32>> children;
    std::unordered_set<uint32> visited;
    for (const auto* colliders : {&colliders2D, &colliders3D, &characters})
        for (auto id : *colliders)
            while (id && visited.insert(id).second) {
                if (!scene.IsAlive(id))
                    throw std::logic_error("Invalid scene hierarchy");
                const auto parent = scene.GetParent(id);
                children[parent].push_back(id);
                id = parent;
            }
    for (auto& [parent, siblings] : children)
        std::sort(siblings.rbegin(), siblings.rend());

    PhysicsBodies result;
    result.ordered.reserve(bodyCount);
    result.planar.reserve(colliders2D.size());
    result.spatial.reserve(colliders3D.size());
    auto pending = std::move(children[0]);
    while (!pending.empty()) {
        const auto id = pending.back();
        pending.pop_back();
        if (const auto found = children.find(id); found != children.end())
            pending.insert(pending.end(), found->second.begin(), found->second.end());
        if (std::binary_search(colliders2D.begin(), colliders2D.end(), id))
            result.planar.push_back(id);
        else if (std::binary_search(colliders3D.begin(), colliders3D.end(), id))
            result.spatial.push_back(id);
        else if (!std::binary_search(characters.begin(), characters.end(), id))
            continue;
        result.ordered.push_back(id);
    }
    if (result.ordered.size() != bodyCount)
        throw std::logic_error("Invalid scene hierarchy");
    return result;
}
} // namespace

void Scene::RetainModels(const FrameModels& models) {
    std::erase_if(modelAssets_, [&models](const auto& entry) {
        const auto active = models.find(entry.first);
        return active == models.end() || !active->second;
    });
    for (const auto& [path, model] : models)
        if (model && (modelAssets_.contains(path) || modelAssets_.size() < 128))
            modelAssets_[path] = model;
}

void Scene::OnUpdate(double dt) {
    collisionEvents2D_.clear();
    collisionEvents3D_.clear();
    if (!std::isfinite(dt) || dt <= 0.0)
        return;
    RootMotionDeltas frameMotion;
    FrameModels models;
    UpdateAnimations(dt, true, &frameMotion, models);
    std::map<std::tuple<std::string, int32, double>, std::vector<ModelTransform>> modelPoses;
    for (const auto id : GetComponentEntityIds<ModelAnimationComponent>()) {
        auto* animation = TryGetComponent<ModelAnimationComponent>(id);
        auto* transform = TryGetComponent<TransformComponent>(id);
        if (animation && animation->mixedPose)
            continue;
        if (!animation || !transform || animation->modelPath.empty() ||
            !std::isfinite(animation->time) || !std::isfinite(animation->speed))
            continue;
        const auto path = ResolveAssetPath(animation->modelPath);
        std::string error;
        auto [found, inserted] = models.try_emplace(path);
        if (inserted)
            found->second = ModelAsset::LoadFbx(path, error);
        const auto& model = found->second;
        if (!model || animation->nodeIndex >= model->nodes.size() || animation->clip < -1 ||
            (animation->clip >= 0 &&
             static_cast<size_t>(animation->clip) >= model->animations.size()))
            continue;
        if (animation->playing && animation->clip >= 0) {
            const double duration = model->animations[animation->clip].duration;
            const bool reverseStart = !animation->playbackStarted && animation->time == 0 &&
                                      animation->speed < 0 && !animation->loop;
            const double start = reverseStart ? duration : animation->time;
            const double next = start + dt * animation->speed;
            if (!std::isfinite(next))
                continue;
            animation->playbackStarted |= next != start;
            if (duration > 0 && animation->loop) {
                animation->time = std::fmod(next, duration);
                if (animation->time < 0)
                    animation->time += duration;
            } else {
                animation->time = std::clamp(next, 0.0, duration);
                if (next < 0 || next >= duration || (next == 0 && animation->speed < 0))
                    animation->playing = false;
            }
        }
        if (animation->applyNodeTransform && animation->clip >= 0) {
            const auto key = std::tuple{path, animation->clip, animation->time};
            auto [pose, newPose] = modelPoses.try_emplace(key);
            if (newPose) {
                const auto sample = model->EvaluateShared(animation->time, animation->clip, error);
                if (!sample) {
                    modelPoses.erase(pose);
                    continue;
                }
                pose->second = sample->nodeLocalTransforms;
            }
            if (animation->nodeIndex < pose->second.size()) {
                const auto& node = pose->second[animation->nodeIndex];
                transform->position = node.position;
                transform->rotation = node.rotation;
                transform->scale = node.scale;
            }
        }
    }
    RetainModels(models);
    double remainingFrameTime = std::min(dt, .25);
    physicsAccumulator_ += remainingFrameTime;
    const double fixedStep = settings_.fixedStep;
    const auto accumulateMotion = [&](double time) {
        if (time > 0)
            for (const auto& [id, delta] : frameMotion)
                pendingPhysicsMotion_[id] += delta * (time / dt);
    };
    if (physicsAccumulator_ + 1e-8 < fixedStep) {
        accumulateMotion(remainingFrameTime);
        return;
    }
    auto colliders2D = GetComponentEntityIds<BoxCollider2DComponent>();
    auto colliders3D = GetComponentEntityIds<BoxCollider3DComponent>();
    const auto capsules = GetComponentEntityIds<CapsuleCollider3DComponent>();
    const auto meshes = GetComponentEntityIds<TriangleMeshCollider3DComponent>();
    const auto characters = GetComponentEntityIds<CharacterController3DComponent>();
    for (const auto* extras : {&capsules, &meshes}) {
        if (extras->empty())
            continue;
        std::vector<uint32> spatial;
        spatial.reserve(colliders3D.size() + extras->size());
        std::set_union(colliders3D.begin(), colliders3D.end(), extras->begin(), extras->end(),
                       std::back_inserter(spatial));
        colliders3D = std::move(spatial);
    }
    std::erase_if(colliders2D, [this](uint32 id) {
        return !HasComponent<TransformComponent>(id) ||
               GetPhysicsCollider(id) != PhysicsCollider::PlanarBox;
    });
    std::erase_if(colliders3D, [this, &colliders2D, &characters](uint32 id) {
        return !HasComponent<TransformComponent>(id) ||
               std::binary_search(colliders2D.begin(), colliders2D.end(), id) ||
               std::binary_search(characters.begin(), characters.end(), id);
    });
    const bool has2D = !colliders2D.empty();
    const bool has3D = !colliders3D.empty() || !characters.empty();
    if (!has2D)
        physics2D_.reset();
    if (!has3D)
        physics3D_.reset();
    const auto bodies = (has2D || has3D)
                            ? OrderPhysicsBodies(*this, colliders2D, colliders3D, characters)
                            : PhysicsBodies{};
    uint32 failedPose2D = 0, failedPose3D = 0;
    while (physicsAccumulator_ + 1e-8 >= fixedStep) {
        physicsAccumulator_ = std::max(0.0, physicsAccumulator_ - fixedStep);
        const double remaining = std::min(remainingFrameTime, physicsAccumulator_);
        accumulateMotion(remainingFrameTime - remaining);
        remainingFrameTime = remaining;
        if (!has2D && !has3D) {
            pendingPhysicsMotion_.clear();
            continue;
        }
        if (has2D && !physics2D_)
            physics2D_ = std::make_unique<ScenePhysicsWorld>(true);
        if (has3D && !physics3D_)
            physics3D_ = std::make_unique<ScenePhysicsWorld>(false);
        const double substep = fixedStep / settings_.physicsSubsteps;
        for (uint32 index = 0; index < settings_.physicsSubsteps; ++index) {
            if (physics2D_) {
                physics2D_->Step(*this, bodies.planar, substep, index, settings_.physicsSubsteps,
                                 pendingPhysicsMotion_);
                for (const auto& contact : physics2D_->BeganContacts())
                    collisionEvents2D_.push_back({contact.entityA,
                                                  contact.entityB,
                                                  {contact.normal.x, contact.normal.y},
                                                  contact.isTrigger});
            }
            if (physics3D_) {
                physics3D_->Step(*this, bodies.spatial, substep, index, settings_.physicsSubsteps,
                                 pendingPhysicsMotion_, characters);
                const auto& contacts = physics3D_->BeganContacts();
                collisionEvents3D_.insert(collisionEvents3D_.end(), contacts.begin(),
                                          contacts.end());
            }
            static const ScenePhysicsWorld::Poses empty;
            const auto& world2D = physics2D_ ? physics2D_->GetWorldPoses(*this) : empty;
            const auto& world3D = physics3D_ ? physics3D_->GetWorldPoses(*this, characters) : empty;
            // Apply every physics family together, parent before child. A hierarchy may contain
            // both 2D and 3D bodies; each simulation's absolute world pose must remain independent.
            for (const auto id : bodies.ordered) {
                if (const auto pose = world3D.find(id); pose != world3D.end()) {
                    const bool applied = SetWorldTransform(id, pose->second);
                    if (!applied && !failedPose3D)
                        failedPose3D = id;
                    if (const auto character = characterMotions_.find(id);
                        character != characterMotions_.end()) {
                        auto& motion = character->second;
                        if (applied) {
                            motion.lastLocalPosition =
                                GetComponent<TransformComponent>(id).position;
                            motion.lastParent = GetParent(id);
                        } else {
                            motion.state.reset();
                            motion.lastLocalPosition.reset();
                            physics3D_->Remove(id);
                        }
                    }
                } else if (const auto pose2D = world2D.find(id); pose2D != world2D.end()) {
                    if (!SetWorldTransform(id, pose2D->second, true) && !failedPose2D)
                        failedPose2D = id;
                }
            }
        }
        if (!characters.empty())
            physics3D_->RememberKinematicLocalPoses(*this);
        pendingPhysicsMotion_.clear();
    }
    accumulateMotion(remainingFrameTime);
    if (physics2D_)
        physics2D_->SetPoseError(failedPose2D);
    if (physics3D_)
        physics3D_->SetPoseError(failedPose3D);
}

void Scene::ResetPhysicsTiming() {
    physicsAccumulator_ = 0;
    pendingPhysicsMotion_.clear();
}

Scene::PhysicsCollider Scene::GetPhysicsCollider(uint32 id) const {
    const bool box = HasComponent<BoxCollider3DComponent>(id);
    const bool capsule = HasComponent<CapsuleCollider3DComponent>(id);
    const bool mesh = HasComponent<TriangleMeshCollider3DComponent>(id);
    const bool planarBox = HasComponent<BoxCollider2DComponent>(id);
    const auto* rigid3D = TryGetComponent<Rigidbody3DComponent>(id);
    if (HasComponent<CharacterController3DComponent>(id)) {
        if (box || capsule || mesh || planarBox || HasComponent<Rigidbody2DComponent>(id) ||
            rigid3D)
            return PhysicsCollider::ConflictingCharacter;
        return PhysicsCollider::Character;
    }
    if ((box && capsule) ||
        (mesh && (box || capsule || (rigid3D && rigid3D->type != BodyType::Static))))
        return PhysicsCollider::ConflictingSpatial;
    if (planarBox && (HasComponent<Rigidbody2DComponent>(id) || (!box && !capsule && !mesh)))
        return PhysicsCollider::PlanarBox;
    if (mesh)
        return PhysicsCollider::TriangleMesh;
    if (box)
        return PhysicsCollider::SpatialBox;
    return capsule ? PhysicsCollider::Capsule : PhysicsCollider::None;
}

void Scene::RemovePhysicsBody(uint32 id) {
    pendingPhysicsMotion_.erase(id);
    characterMotions_.erase(id);
    if (physics2D_)
        physics2D_->Remove(id);
    if (physics3D_)
        physics3D_->Remove(id);
    std::erase_if(collisionEvents3D_, [id](const auto& contact) {
        return contact.entityA == id || contact.entityB == id;
    });
    if (auto* body = TryGetComponent<Rigidbody2DComponent>(id))
        body->isGrounded = false;
    std::erase_if(collisionEvents2D_,
                  [id](const auto& event) { return event.entityA == id || event.entityB == id; });
}

bool Scene::Raycast3D(Vec3 origin, Vec3 direction, float maxDistance, RaycastHit3D& hit,
                      uint32 ignoreEntity, bool includeTriggers,
                      PhysicsQueryTargets targets) const {
    hit = {};
    return physics3D_ && physics3D_->Raycast(origin, direction, maxDistance, hit, ignoreEntity,
                                             includeTriggers, targets);
}

bool Scene::Overlap3D(Vec3 center, const OverlapShape3D& shape, std::vector<uint32>& results,
                      uint32 ignoreEntity, bool includeTriggers,
                      PhysicsQueryTargets targets) const {
    if (physics3D_)
        return physics3D_->Overlap3D(center, shape, results, ignoreEntity, includeTriggers,
                                     targets);
    if (targets > PhysicsQueryTargets::Characters || !shape.IsValid(center))
        return false;
    results.clear();
    return true;
}

bool Scene::GetVelocity3D(uint32 entity, Vec3& velocity) const {
    velocity = {};
    const auto* body = TryGetComponent<Rigidbody3DComponent>(entity);
    if (!body || body->type < BodyType::Static || body->type > BodyType::Kinematic)
        return false;
    if (body->type == BodyType::Static)
        return true;
    if (!std::isfinite(body->velocity.x) || !std::isfinite(body->velocity.y) ||
        !std::isfinite(body->velocity.z) ||
        std::abs(body->velocity.x) > PhysicsWorld::MaxLinearVelocity ||
        std::abs(body->velocity.y) > PhysicsWorld::MaxLinearVelocity ||
        std::abs(body->velocity.z) > PhysicsWorld::MaxLinearVelocity)
        return false;
    velocity = body->velocity;
    return true;
}

bool Scene::SetVelocity3D(uint32 entity, Vec3 velocity) {
    auto* body = TryGetComponent<Rigidbody3DComponent>(entity);
    if (!body || (body->type != BodyType::Dynamic && body->type != BodyType::Kinematic) ||
        !std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z) ||
        std::abs(velocity.x) > 100000 || std::abs(velocity.y) > 100000 ||
        std::abs(velocity.z) > 100000)
        return false;
    body->velocity = velocity;
    return true;
}

bool Scene::AddImpulse3D(uint32 entity, Vec3 impulse) {
    const auto* body = TryGetComponent<Rigidbody3DComponent>(entity);
    if (!body || body->type != BodyType::Dynamic || !std::isfinite(body->mass) ||
        body->mass < .001f || body->mass > 1000000 || !std::isfinite(impulse.x) ||
        !std::isfinite(impulse.y) || !std::isfinite(impulse.z))
        return false;
    return SetVelocity3D(entity, {body->velocity.x + impulse.x / body->mass,
                                  body->velocity.y + impulse.y / body->mass,
                                  body->velocity.z + impulse.z / body->mass});
}

bool Scene::IsGrounded3D(uint32 entity) const {
    if (const auto it = characterMotions_.find(entity);
        it != characterMotions_.end() && it->second.state)
        return it->second.state->grounded;
    const auto* body = TryGetComponent<Rigidbody3DComponent>(entity);
    return body && (body->type == BodyType::Dynamic || body->type == BodyType::Kinematic) &&
           physics3D_ && physics3D_->IsGrounded(entity);
}

bool Scene::SetCharacterMotion3D(uint32 entity, Vec3 horizontalVelocity, double jumpSpeed) {
    constexpr double speedLimit = PhysicsWorld::MaxLinearVelocity;
    if (GetPhysicsCollider(entity) != PhysicsCollider::Character ||
        !HasComponent<TransformComponent>(entity) || horizontalVelocity.y != 0 ||
        !std::isfinite(horizontalVelocity.x) || !std::isfinite(horizontalVelocity.z) ||
        std::hypot(horizontalVelocity.x, horizontalVelocity.z) > speedLimit ||
        !std::isfinite(jumpSpeed) || jumpSpeed < 0 || jumpSpeed > speedLimit)
        return false;
    auto& motion = characterMotions_[entity];
    motion.horizontalVelocity = horizontalVelocity;
    if (jumpSpeed > 0)
        motion.jumpSpeed = jumpSpeed;
    return true;
}

bool Scene::GetCharacterState3D(uint32 entity, CharacterController3DState& state) const {
    state = {};
    const auto motion = characterMotions_.find(entity);
    if (motion == characterMotions_.end() || !motion->second.state)
        return false;
    state = *motion->second.state;
    return true;
}

const std::string& Scene::GetLastPhysicsError2D() const {
    static const std::string empty;
    return physics2D_ ? physics2D_->GetLastError() : empty;
}

const std::string& Scene::GetLastPhysicsError3D() const {
    static const std::string empty;
    return physics3D_ ? physics3D_->GetLastError() : empty;
}

namespace {
Vec4 TileColor(uint8_t tile) {
    switch (tile) {
    case 1:
        return {0.36f, 0.65f, 0.27f, 1.0f};
    case 2:
        return {0.43f, 0.31f, 0.21f, 1.0f};
    case 3:
        return {0.48f, 0.51f, 0.54f, 1.0f};
    case 4:
        return {0.22f, 0.46f, 0.74f, 0.82f};
    case 5:
        return {0.76f, 0.66f, 0.42f, 1.0f};
    default:
        return {0, 0, 0, 0};
    }
}

bool Finite(double v) {
    return std::isfinite(v);
}

bool Finite(const Vec2& v) {
    return Finite(v.x) && Finite(v.y);
}

bool Finite(const Vec3& v) {
    return Finite(v.x) && Finite(v.y) && Finite(v.z);
}

bool Finite(const Vec4& v) {
    return Finite(v.x) && Finite(v.y) && Finite(v.z) && Finite(v.w);
}

Vec4 Exposed(Vec4 color, float exposure) {
    color.x *= exposure;
    color.y *= exposure;
    color.z *= exposure;
    return color;
}
} // namespace

void Scene::OnRender() {
    // 개발 중: 타일 종류는 고정 색상으로 표시합니다. 텍스처 아틀라스는 아직 연결되지 않았습니다.
    WorldMatrices transforms(*this);
    for (const bool tilemaps : {true, false}) {
        const auto ids = tilemaps ? GetComponentEntityIds<TilemapComponent>()
                                  : GetComponentEntityIds<SpriteRendererComponent>();
        std::vector<std::pair<uint32, Mat4>> visible;
        visible.reserve(ids.size());
        for (const auto id : ids) {
            if (!HasComponent<TransformComponent>(id))
                continue;
            const auto matrix = transforms.World(id);
            if (std::isfinite(matrix.elements[14]))
                visible.emplace_back(id, matrix);
        }
        std::stable_sort(visible.begin(), visible.end(), [](const auto& a, const auto& b) {
            return a.second.elements[14] < b.second.elements[14];
        });
        for (const auto& [id, matrix] : visible) {
            Entity entity{id, this};
            if (!std::all_of(std::begin(matrix.elements), std::end(matrix.elements),
                             [](double value) { return std::isfinite(value); }))
                continue;
            if (tilemaps) {
                const auto& map = entity.GetComponent<TilemapComponent>();
                if (map.width == 0 || map.width > 256 || map.height == 0 || map.height > 256 ||
                    !std::isfinite(map.tileSize) || map.tileSize <= 0.0f || map.tileSize > 64.0f ||
                    map.tiles.size() != static_cast<size_t>(map.width) * map.height)
                    continue;
                const double size = map.tileSize;
                uint32 xBegin = 0, yBegin = 0, xEnd = map.width, yEnd = map.height;
                Vec2 minimum, maximum;
                if (Renderer2D::GetVisibleLocalBounds(matrix, minimum, maximum)) {
                    const auto tileIndex = [size](double bound, uint32 limit) {
                        return static_cast<uint32>(std::clamp(bound / size, 0.0, double(limit)));
                    };
                    xBegin = tileIndex(minimum.x - size, map.width);
                    yBegin = tileIndex(minimum.y - size, map.height);
                    xEnd = tileIndex(maximum.x + 2 * size, map.width);
                    yEnd = tileIndex(maximum.y + 2 * size, map.height);
                }
                for (uint32 y = yBegin; y < yEnd; ++y)
                    for (uint32 x = xBegin; x < xEnd; ++x) {
                        const uint8_t tile = map.Get(x, y);
                        if (tile == 0)
                            continue;
                        Renderer2D::DrawQuad(matrix, {(x + .5) * size, (y + .5) * size},
                                             {size, size},
                                             Exposed(TileColor(tile), settings_.exposure));
                    }
            }
            if (!tilemaps) {
                const auto& sprite = entity.GetComponent<SpriteRendererComponent>();
                if (Finite(sprite.color)) {
                    const auto tint = Exposed(sprite.color, settings_.exposure);
                    if (sprite.texturePath.empty() ||
                        !Renderer2D::DrawSpriteAsset(matrix, ResolveAssetPath(sprite.texturePath),
                                                     sprite.frame, sprite.columns, sprite.rows,
                                                     tint))
                        Renderer2D::DrawQuad(matrix, tint);
                }
            }
        }
    }
}

std::vector<PointLight> Scene::ResolvePointLights(Vec3 observer) const {
    const auto ids = GetComponentEntityIds<PointLightComponent>();
    if (ids.empty())
        return {};
    WorldMatrices transforms(*this);
    std::vector<PointLight> lights;
    lights.reserve(ids.size());
    for (const auto id : ids) {
        const auto& source = GetComponent<PointLightComponent>(id);
        if (!source.enabled || !source.IsValid() || source.intensity == 0 ||
            source.color == Vec3{} || !HasComponent<TransformComponent>(id))
            continue;
        const auto position = transforms.World(id).TransformPoint({});
        if (Finite(position))
            lights.push_back(
                {position, source.color, source.intensity, source.radius, source.castsShadow});
    }
    if (lights.size() <= Renderer3D::MaxPointLights)
        return lights;
    return Renderer3D::SelectPointLights(lights, observer);
}

SceneRenderView Scene::MakeRenderView(const PerspectiveCamera& camera) const {
    SceneRenderView view;
    view.settings = settings_.render3D;
    for (auto* path :
         {&view.settings.environmentPath, &view.settings.waterReflection.environmentPath,
          &view.settings.colorGradingLut, &view.settings.secondaryColorGradingLut})
        if (!path->empty())
            *path = ResolveAssetPath(*path);
    view.exposure = settings_.exposure;
    view.pointLights = ResolvePointLights(camera.GetPosition());
    return view;
}

Material3D Scene::ResolveMaterial(uint32 id) const {
    auto material = GetComponent<MeshRendererComponent>(id).material;
    material.motionInstance = GetRenderInstanceId(id);
    for (auto* path : MaterialTexturePaths(material))
        if (!path->empty())
            *path = ResolveAssetPath(*path);
    return material;
}

void Scene::SubmitMesh(MeshPass& pass, uint32 id, const Mat4& world,
                       const Material3D& material) const {
    const auto& mesh = GetComponent<MeshRendererComponent>(id);
    if (!Finite(material.albedoColor) || !Finite(material.metallic) || !Finite(material.roughness))
        return;
    if (mesh.meshPath.empty()) {
        Renderer3D::DrawMesh(world, material);
        return;
    }
    const auto path = ResolveAssetPath(mesh.meshPath);
    if (ModelAsset::IsGltfPath(path)) {
        auto [entry, inserted] = pass.models.try_emplace(path);
        auto& [model, error] = entry->second;
        if (inserted)
            model = ModelAsset::Load(path, error);
        Renderer3D::DrawGltfAsset(path, world, material, mesh.modelSubmesh, model, error);
        return;
    }
    const auto* animation = TryGetComponent<ModelAnimationComponent>(id);
    Renderer3D::DrawMeshAsset(
        path, world, material, mesh.modelSubmesh, animation ? animation->clip : -1,
        animation ? animation->time : 0.0, material.motionInstance,
        animation ? animation->mixedPose.get() : nullptr, animation ? animation->poseRevision : 0,
        animation ? animation->mixedPose : nullptr);
}

void Scene::OnRender3D() {
    MeshPass pass;
    OnRender3D(pass);
}

void Scene::OnRender3D(MeshPass& pass) {
    WorldMatrices transforms(*this);
    for (const auto id : GetComponentEntityIds<MeshRendererComponent>()) {
        if (!HasComponent<TransformComponent>(id))
            continue;
        const auto world = transforms.World(id);
        if (std::all_of(std::begin(world.elements), std::end(world.elements),
                        [](double value) { return std::isfinite(value); }))
            SubmitMesh(pass, id, world, ResolveMaterial(id));
    }
}

namespace {
std::filesystem::path Utf8Path(const std::string& text) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}
} // namespace

std::string Scene::ResolveAssetPath(const std::string& path) const {
    if (path.empty() || path.find('\0') != std::string::npos)
        return {};
    try {
        auto resolved = Utf8Path(path);
        if (resolved.is_relative() && !sourcePath_.empty())
            resolved = Utf8Path(sourcePath_).parent_path() / resolved;
        const auto bytes = std::filesystem::absolute(resolved).lexically_normal().u8string();
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    } catch (const std::exception&) {
        return {};
    }
}

namespace {

std::string PathToUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

thread_local std::string s_LastSaveError;
thread_local LuxEngine::Testing::SaveFault s_InjectedSaveFault =
    LuxEngine::Testing::SaveFault::None;
thread_local uint32 s_InjectedSaveFaultCount = 0;
std::atomic<uint64> s_SaveSequence{0};
std::mutex s_FileReplaceMutex;

void SetSaveError(const std::string& message) {
    s_LastSaveError = message;
    if (!message.empty())
        Log::Error(message);
}

void ClearSaveError() {
    s_LastSaveError.clear();
}

bool ConsumeSaveFault(LuxEngine::Testing::SaveFault expected) {
    if (s_InjectedSaveFault == expected && s_InjectedSaveFaultCount > 0) {
        --s_InjectedSaveFaultCount;
        if (s_InjectedSaveFaultCount == 0)
            s_InjectedSaveFault = LuxEngine::Testing::SaveFault::None;
        return true;
    }
    return false;
}

bool WriteTempFileFlushed(const std::filesystem::path& tempPath, const std::string& data) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (ConsumeSaveFault(LuxEngine::Testing::SaveFault::TempWriteFailure)) {
        SetSaveError("Scene save failed: injected temporary file write failure (Win32 error 5: "
                     "ERROR_ACCESS_DENIED) for " +
                     PathToUtf8(tempPath));
        return false;
    }
#ifdef _WIN32
    const std::wstring tempW = tempPath.wstring();
    HANDLE handle = CreateFileW(tempW.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        SetSaveError("Scene save failed: could not create temporary file '" + PathToUtf8(tempPath) +
                     "' (Win32 error " + std::to_string(err) + ")");
        return false;
    }
    if (ConsumeSaveFault(LuxEngine::Testing::SaveFault::DiskFull)) {
        CloseHandle(handle);
        DeleteFileW(tempW.c_str());
        SetSaveError("Scene save failed: disk full while writing temporary file '" +
                     PathToUtf8(tempPath) + "' (Win32 error 112: ERROR_DISK_FULL)");
        return false;
    }
    const char* ptr = data.data();
    size_t remaining = data.size();
    while (remaining > 0) {
        const DWORD chunk = static_cast<DWORD>(
            std::min<size_t>(remaining, static_cast<size_t>(std::numeric_limits<DWORD>::max())));
        DWORD written = 0;
        if (!WriteFile(handle, ptr, chunk, &written, nullptr) || written != chunk) {
            const DWORD err = GetLastError();
            CloseHandle(handle);
            DeleteFileW(tempW.c_str());
            SetSaveError("Scene save failed: WriteFile failed on temporary file '" +
                         PathToUtf8(tempPath) + "' (Win32 error " + std::to_string(err) + ")");
            return false;
        }
        ptr += written;
        remaining -= written;
    }
    if (!FlushFileBuffers(handle)) {
        const DWORD err = GetLastError();
        CloseHandle(handle);
        DeleteFileW(tempW.c_str());
        SetSaveError("Scene save failed: FlushFileBuffers failed on temporary file '" +
                     PathToUtf8(tempPath) + "' (Win32 error " + std::to_string(err) + ")");
        return false;
    }
    if (!CloseHandle(handle)) {
        const DWORD err = GetLastError();
        DeleteFileW(tempW.c_str());
        SetSaveError("Scene save failed: CloseHandle failed on temporary file '" +
                     PathToUtf8(tempPath) + "' (Win32 error " + std::to_string(err) + ")");
        return false;
    }
    return true;
#else
    if (ConsumeSaveFault(LuxEngine::Testing::SaveFault::DiskFull)) {
        SetSaveError("Scene save failed: disk full while writing temporary file '" +
                     PathToUtf8(tempPath) + "'");
        return false;
    }
    std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        SetSaveError("Scene save failed: could not open temporary file '" + PathToUtf8(tempPath) +
                     "'");
        return false;
    }
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.flush();
    if (!out) {
        out.close();
        fs::remove(tempPath, ec);
        SetSaveError("Scene save failed: write/flush error on temporary file '" +
                     PathToUtf8(tempPath) + "'");
        return false;
    }
    out.close();
    if (!out) {
        fs::remove(tempPath, ec);
        SetSaveError("Scene save failed: close error on temporary file '" + PathToUtf8(tempPath) +
                     "'");
        return false;
    }
    return true;
#endif
}

#ifndef _WIN32
std::error_code SyncPath(const std::filesystem::path& path, int flags) {
    const auto fd = ::open(path.c_str(), flags);
    if (fd < 0)
        return {errno, std::generic_category()};
    int result;
    do {
        result = ::fsync(fd);
    } while (result < 0 && errno == EINTR);
    const auto syncError = result < 0 ? errno : 0;
    if (::close(fd) < 0 && !syncError)
        return {errno, std::generic_category()};
    return {syncError, std::generic_category()};
}
#endif

bool AtomicReplaceFile(const std::filesystem::path& tempPath,
                       const std::filesystem::path& targetPath, [[maybe_unused]] uint64 seq) {
    namespace fs = std::filesystem;
    std::error_code ec;

#ifdef _WIN32
    const std::wstring targetW = targetPath.wstring();
    const std::wstring tempW = tempPath.wstring();
    const DWORD initialTargetAttrs = GetFileAttributesW(targetW.c_str());
    const bool targetExistedInitially = (initialTargetAttrs != INVALID_FILE_ATTRIBUTES);

    if (!targetExistedInitially) {
        const DWORD attrErr = GetLastError();
        if (attrErr != ERROR_FILE_NOT_FOUND) {
            DeleteFileW(tempW.c_str());
            SetSaveError("Scene save failed: cannot access target path '" + PathToUtf8(targetPath) +
                         "' (Win32 error " + std::to_string(attrErr) + ")");
            return false;
        }
        if (ConsumeSaveFault(LuxEngine::Testing::SaveFault::ReplaceAccessDenied)) {
            DeleteFileW(tempW.c_str());
            SetSaveError("Scene save failed: access denied moving temporary file to '" +
                         PathToUtf8(targetPath) + "' (Win32 error 5: ERROR_ACCESS_DENIED)");
            return false;
        }
        if (MoveFileExW(tempW.c_str(), targetW.c_str(), MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        const DWORD moveErr = GetLastError();
        if (moveErr != ERROR_ALREADY_EXISTS && moveErr != ERROR_FILE_EXISTS) {
            DeleteFileW(tempW.c_str());
            SetSaveError("Scene save failed: MoveFileExW to new target '" + PathToUtf8(targetPath) +
                         "' failed (Win32 error " + std::to_string(moveErr) + ")");
            return false;
        }
        // If another writer created targetPath concurrently, fall through to atomic ReplaceFileW
        // with backup.
    }

    const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto threadId = std::hash<std::thread::id>{}(std::this_thread::get_id());
    const std::wstring backupW = targetW + L".lux-bak-" + std::to_wstring(timestamp) + L"-" +
                                 std::to_wstring(threadId) + L"-" + std::to_wstring(seq);
    const fs::path backupPath(backupW);

    bool replaceSucceeded = false;
    DWORD replaceErr = ERROR_SUCCESS;
    bool injectRestoreFailure = false;

    if (ConsumeSaveFault(LuxEngine::Testing::SaveFault::ReplaceAccessDenied)) {
        replaceSucceeded = false;
        replaceErr = ERROR_ACCESS_DENIED;
    } else if (ConsumeSaveFault(LuxEngine::Testing::SaveFault::ReplaceFailedAfterBackup)) {
        // Simulate step 1 of ReplaceFileW succeeding (target moved to backup) and step 2 failing.
        if (MoveFileExW(targetW.c_str(), backupW.c_str(), MOVEFILE_WRITE_THROUGH)) {
            replaceSucceeded = false;
            replaceErr = ERROR_UNABLE_TO_MOVE_REPLACEMENT_2;
        } else {
            replaceSucceeded = false;
            replaceErr = GetLastError();
        }
    } else if (ConsumeSaveFault(LuxEngine::Testing::SaveFault::BackupRestoreFailure)) {
        // Simulate target moved to backup, replacement failing, AND backup restoration failing.
        if (MoveFileExW(targetW.c_str(), backupW.c_str(), MOVEFILE_WRITE_THROUGH)) {
            replaceSucceeded = false;
            replaceErr = ERROR_UNABLE_TO_MOVE_REPLACEMENT_2;
            injectRestoreFailure = true;
        } else {
            replaceSucceeded = false;
            replaceErr = GetLastError();
        }
    } else {
        if (ReplaceFileW(targetW.c_str(), tempW.c_str(), backupW.c_str(),
                         REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr,
                         nullptr)) {
            replaceSucceeded = true;
        } else {
            replaceErr = GetLastError();
        }
    }

    if (replaceSucceeded) {
        if (GetFileAttributesW(targetW.c_str()) != INVALID_FILE_ATTRIBUTES) {
            DeleteFileW(backupW.c_str());
            return true;
        }
        replaceErr = ERROR_FILE_NOT_FOUND;
    }

    // Replacement failed. Absolute priority: preserve the original file and never clobber it with
    // tempW.
    const bool backupExists = (GetFileAttributesW(backupW.c_str()) != INVALID_FILE_ATTRIBUTES);
    if (!backupExists) {
        // Original target file was never renamed to backup and remains intact.
        DeleteFileW(tempW.c_str());
        SetSaveError("Scene save failed: ReplaceFileW failed before backup replacement for '" +
                     PathToUtf8(targetPath) + "' (Win32 error " + std::to_string(replaceErr) +
                     "). Original file preserved.");
        return false;
    }

    // Backup exists: the original file was moved to backupW. Attempt safe restoration of backupW ->
    // targetW.
    bool restored = false;
    DWORD restoreErr = ERROR_SUCCESS;
    if (injectRestoreFailure) {
        restored = false;
        restoreErr = ERROR_ACCESS_DENIED;
    } else {
        const bool targetCurrentlyExists =
            (GetFileAttributesW(targetW.c_str()) != INVALID_FILE_ATTRIBUTES);
        if (!targetCurrentlyExists) {
            if (MoveFileExW(backupW.c_str(), targetW.c_str(), MOVEFILE_WRITE_THROUGH)) {
                restored = true;
            } else {
                restoreErr = GetLastError();
            }
        } else {
            if (ReplaceFileW(targetW.c_str(), backupW.c_str(), nullptr,
                             REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS,
                             nullptr, nullptr)) {
                restored = true;
            } else {
                restoreErr = GetLastError();
            }
        }
    }

    // Clean up temporary file so no partial/uncommitted replacement file lingers.
    DeleteFileW(tempW.c_str());

    if (restored && GetFileAttributesW(targetW.c_str()) != INVALID_FILE_ATTRIBUTES) {
        // Confirm targetW has non-zero size before removing any lingering backupW.
        const auto targetSize = fs::file_size(targetPath, ec);
        if (!ec && targetSize > 0) {
            if (GetFileAttributesW(backupW.c_str()) != INVALID_FILE_ATTRIBUTES)
                DeleteFileW(backupW.c_str());
        }
        SetSaveError("Scene save failed for '" + PathToUtf8(targetPath) + "' (Win32 error " +
                     std::to_string(replaceErr) +
                     "); original file was safely restored from backup.");
        return false;
    }

    // Backup restoration failed! NEVER delete backupW — it holds the user's original scene data.
    SetSaveError("CRITICAL: Scene save failed for '" + PathToUtf8(targetPath) + "' (Win32 error " +
                 std::to_string(replaceErr) + ") and backup restoration failed (Win32 error " +
                 std::to_string(restoreErr) +
                 "). Original scene preserved at backup path: " + PathToUtf8(backupPath));
    return false;
#else
    if (ConsumeSaveFault(LuxEngine::Testing::SaveFault::ReplaceAccessDenied)) {
        fs::remove(tempPath, ec);
        SetSaveError("Scene save failed: access denied replacing '" + PathToUtf8(targetPath) + "'");
        return false;
    }
    if (const auto syncError = SyncPath(tempPath, O_RDWR | O_CLOEXEC)) {
        fs::remove(tempPath, ec);
        SetSaveError("Scene save failed: could not sync temporary file '" + PathToUtf8(tempPath) +
                     "': " + syncError.message());
        return false;
    }
    fs::rename(tempPath, targetPath, ec);
    if (ec) {
        fs::remove(tempPath, ec);
        SetSaveError("Scene save failed: rename failed for '" + PathToUtf8(targetPath) + "'");
        return false;
    }
    const auto parent = targetPath.has_parent_path() ? targetPath.parent_path() : fs::path(".");
    if (const auto syncError = SyncPath(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) {
        SetSaveError("Scene saved but parent directory could not be synced for '" +
                     PathToUtf8(targetPath) + "': " + syncError.message());
        return false;
    }
    return true;
#endif
}

std::istream& operator>>(std::istream& i, Vec2& v) {
    return i >> v.x >> v.y;
}

std::istream& operator>>(std::istream& i, Vec3& v) {
    return i >> v.x >> v.y >> v.z;
}

std::istream& operator>>(std::istream& i, Vec4& v) {
    return i >> v.x >> v.y >> v.z >> v.w;
}
} // namespace

namespace {
constexpr uint64 MaxSceneSizeBytes = 64ull * 1024ull * 1024ull; // 64 MiB
constexpr uint64 MaxSceneEntities = 100000;                     // 100,000 entities
constexpr size_t MaxTagStringLength = 256;                      // 256 bytes per tag
constexpr size_t MaxClipNameLength = 256;                       // 256 bytes per animation clip name

bool IsValidUtf8(std::string_view str) {
    size_t i = 0;
    while (i < str.size()) {
        const auto c = static_cast<unsigned char>(str[i]);
        if (c < 0x80) {
            ++i;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= str.size())
                return false;
            const auto c1 = static_cast<unsigned char>(str[i + 1]);
            if ((c1 & 0xC0) != 0x80 || c < 0xC2)
                return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= str.size())
                return false;
            const auto c1 = static_cast<unsigned char>(str[i + 1]);
            const auto c2 = static_cast<unsigned char>(str[i + 2]);
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80)
                return false;
            if (c == 0xE0 && c1 < 0xA0)
                return false;
            if (c == 0xED && c1 >= 0xA0)
                return false;
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (c > 0xF4 || i + 3 >= str.size())
                return false;
            const auto c1 = static_cast<unsigned char>(str[i + 1]);
            const auto c2 = static_cast<unsigned char>(str[i + 2]);
            const auto c3 = static_cast<unsigned char>(str[i + 3]);
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80)
                return false;
            if (c == 0xF0 && c1 < 0x90)
                return false;
            if (c == 0xF4 && c1 > 0x8F)
                return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

bool ValidAssetPath(std::string_view path) {
    return path.find('\0') == std::string_view::npos && IsValidUtf8(path);
}

bool ValidSceneMetadata(Scene& scene) {
    if (!scene.ValidateHierarchy())
        return false;
    const auto entities = scene.GetEntities();
    std::unordered_map<uint32, std::vector<uint32>> children;
    for (const auto& entity : entities)
        children[scene.GetParent(entity.GetId())].push_back(entity.GetId());
    // Pre/post indices make ancestry validation linear even for a very deep hierarchy.
    std::unordered_map<uint32, std::pair<uint32, uint32>> intervals;
    std::vector<std::pair<uint32, bool>> pending;
    for (const auto root : children[0])
        pending.emplace_back(root, false);
    uint32 sequence = 0;
    while (!pending.empty()) {
        const auto [id, leaving] = pending.back();
        pending.pop_back();
        if (leaving) {
            intervals[id].second = ++sequence;
            continue;
        }
        intervals[id].first = ++sequence;
        pending.emplace_back(id, true);
        for (const auto child : children[id])
            pending.emplace_back(child, false);
    }
    const auto descendant = [&](uint32 child, uint32 parent) {
        if (child == parent || !intervals.contains(child) || !intervals.contains(parent))
            return false;
        return intervals.at(parent).first < intervals.at(child).first &&
               intervals.at(child).second < intervals.at(parent).second;
    };
    uint64 referenceBytes = 0;
    for (const auto& entity : entities) {
        if (const auto* reference = entity.TryGetComponent<SceneReferenceComponent>()) {
            const auto mode = static_cast<int>(reference->mode);
            referenceBytes +=
                reference->path.size() + reference->baseline.size() + reference->suspended.size();
            if (reference->path.empty() || reference->path.size() > 4096 ||
                reference->path.find('\0') != std::string::npos || !IsValidUtf8(reference->path) ||
                !IsValidUtf8(reference->baseline) || !IsValidUtf8(reference->suspended) ||
                referenceBytes > MaxSceneSizeBytes || mode < 0 || mode > 2 ||
                !Finite(reference->streamCenter) ||
                (reference->streamCenterZ && !Finite(*reference->streamCenterZ)) ||
                !Finite(reference->streamLoadRadius) || !Finite(reference->streamUnloadRadius) ||
                reference->streamLoadRadius < 0 ||
                reference->streamUnloadRadius < reference->streamLoadRadius ||
                reference->entityMap.size() > MaxSceneEntities)
                return false;
            std::unordered_set<uint32> sources, locals;
            for (const auto& [source, local] : reference->entityMap)
                if (!source || !descendant(local, entity.GetId()) ||
                    !sources.insert(source).second || !locals.insert(local).second)
                    return false;
        }
        if (const auto* source = entity.TryGetComponent<InstanceSourceComponent>())
            if (!source->sourceEntity || !descendant(entity.GetId(), source->instanceRoot) ||
                !scene.HasComponent<SceneReferenceComponent>(source->instanceRoot))
                return false;
    }
    return true;
}
} // namespace

bool Scene::ValidateForSerialization() {
    serializationError_.clear();
    if (entities_.size() > MaxSceneEntities || !ValidSceneMetadata(*this)) {
        serializationError_ = entities_.size() > MaxSceneEntities
                                  ? "Scene entity limit exceeded"
                                  : "Invalid scene settings or hierarchy";
        return false;
    }
    const auto invalid = [this](uint32 id, const char* field) {
        serializationError_ = "Entity #" + std::to_string(id) + ": invalid " + field;
        return false;
    };
    const auto& supported = SceneComponentTypes();
    for (const auto& [type, pool] : pools_) {
        if (pool->Empty() || pool->RuntimeOnly() || supported.contains(type))
            continue;
        serializationError_ = std::string("Unsupported component ") + type.name();
        for (const auto id : entities_)
            if (pool->Contains(id)) {
                serializationError_ += " on entity #" + std::to_string(id);
                break;
            }
        return false;
    }
    for (const uint32 id : entities_) {
        if (const auto* tag = TryGetComponent<TagComponent>(id))
            if (tag->tag.size() > MaxTagStringLength || !IsValidUtf8(tag->tag))
                return invalid(id, "TagComponent");
        if (const auto* transform = TryGetComponent<TransformComponent>(id)) {
            if (!Finite(transform->position) || !Finite(transform->rotation) ||
                !Finite(transform->scale))
                return invalid(id, "TransformComponent");
        }
        if (const auto* sprite = TryGetComponent<SpriteRendererComponent>(id)) {
            if (!ValidAssetPath(sprite->texturePath) || !Finite(sprite->color) ||
                sprite->columns == 0 || sprite->columns > 4096 || sprite->rows == 0 ||
                sprite->rows > 4096 ||
                (!sprite->texturePath.empty() && sprite->frame >= sprite->columns * sprite->rows))
                return invalid(id, "SpriteRendererComponent");
        }
        if (const auto* mesh = TryGetComponent<MeshRendererComponent>(id)) {
            for (const auto* path : MaterialTexturePaths(mesh->material))
                if (path->size() > 4096 || !ValidAssetPath(*path))
                    return invalid(id, "MeshRendererComponent");
            if (!Finite(mesh->material.triplanarScale) || mesh->material.triplanarScale < 0 ||
                mesh->material.triplanarScale > 512)
                return invalid(id, "MeshRendererComponent.triplanarScale");
            if (!Finite(mesh->material.parallaxDepth) || mesh->material.parallaxDepth < 0 ||
                mesh->material.parallaxDepth > 1 ||
                (mesh->material.terrainLayer &&
                 (!Finite(mesh->material.terrainLayer->heightBlend) ||
                  mesh->material.terrainLayer->heightBlend < 0 ||
                  mesh->material.terrainLayer->heightBlend > 1)))
                return invalid(id, "MeshRendererComponent");
            if ((mesh->material.surface && !mesh->material.surface->IsValid()) ||
                !(mesh->material.lodTransition >= -1 && mesh->material.lodTransition <= 1))
                return invalid(id, "MeshRendererComponent");
            const auto& emission = mesh->material.emissive;
            if (!Finite(emission) || std::min({emission.x, emission.y, emission.z}) < 0 ||
                std::max({emission.x, emission.y, emission.z}) > 65504)
                return invalid(id, "MeshRendererComponent");
            if (!Finite(mesh->material.wettingResponse) || mesh->material.wettingResponse < 0 ||
                mesh->material.wettingResponse > 1)
                return invalid(id, "MeshRendererComponent");
            if (const auto& w = mesh->material.water) {
                if (!Finite(w->absorption) ||
                    std::min({w->absorption.x, w->absorption.y, w->absorption.z}) < 0 ||
                    std::max({w->absorption.x, w->absorption.y, w->absorption.z}) > 100 ||
                    !Finite(w->indexOfRefraction) || w->indexOfRefraction <= 1 ||
                    w->indexOfRefraction > 2.5f || !Finite(w->rippleStrength) ||
                    w->rippleStrength < 0 || w->rippleStrength > 1)
                    return invalid(id, "MeshRendererComponent");
            }
            const auto& scatter = mesh->material.subsurfaceRadius;
            if (!Finite(scatter) || std::min({scatter.x, scatter.y, scatter.z}) < 0 ||
                std::max({scatter.x, scatter.y, scatter.z}) > 1 ||
                !Finite(mesh->material.subsurfaceThickness) ||
                mesh->material.subsurfaceThickness < 0 || mesh->material.subsurfaceThickness > 1 ||
                !Finite(mesh->material.windAmplitude) || mesh->material.windAmplitude < 0 ||
                mesh->material.windAmplitude > 10)
                return invalid(id, "MeshRendererComponent");
            if (!Finite(mesh->material.normalScale) || mesh->material.normalScale < 0 ||
                mesh->material.normalScale > 16 || !Finite(mesh->material.occlusionStrength) ||
                mesh->material.occlusionStrength < 0 || mesh->material.occlusionStrength > 1 ||
                static_cast<unsigned>(mesh->material.textureSampling.addressMode) > 1 ||
                static_cast<unsigned>(mesh->material.textureSampling.mipSemantic) >
                    static_cast<unsigned>(TextureMipSemantic::OpaqueColor))
                return invalid(id, "MeshRendererComponent");
            if (!Finite(mesh->material.albedoColor) || !Finite(mesh->material.metallic) ||
                !Finite(mesh->material.roughness) ||
                static_cast<unsigned>(mesh->material.alphaMode) > 2 ||
                !Finite(mesh->material.alphaCutoff) || mesh->material.alphaCutoff < 0 ||
                mesh->material.alphaCutoff > 1 || mesh->meshPath.size() > 4096 ||
                mesh->modelSubmesh < -1 || mesh->modelSubmesh >= 100000 ||
                !ValidAssetPath(mesh->meshPath) || mesh->material.baseColorTexture.size() > 4096 ||
                !ValidAssetPath(mesh->material.baseColorTexture))
                return invalid(id, "MeshRendererComponent");
        }
        if (const auto* animation = TryGetComponent<ModelAnimationComponent>(id)) {
            if (animation->modelPath.empty() || animation->modelPath.size() > 4096 ||
                !ValidAssetPath(animation->modelPath) || animation->nodeIndex >= 100000 ||
                animation->clip < -1 || animation->clip >= 4096 ||
                !std::isfinite(animation->time) || animation->time < 0 || animation->time > 1e12 ||
                !std::isfinite(animation->speed) || std::abs(animation->speed) > 1000)
                return invalid(id, "ModelAnimationComponent");
        }
        if (const auto* light = TryGetComponent<PointLightComponent>(id))
            if (!light->IsValid() || !HasComponent<TransformComponent>(id))
                return invalid(id, "PointLightComponent");
        if (const auto* camera = TryGetComponent<CameraComponent>(id)) {
            if (!Finite(camera->fov) || camera->fov <= 0.0f || camera->fov >= 180.0f ||
                !Finite(camera->orthoSize) || camera->orthoSize <= 0.0f ||
                !Finite(camera->nearClip) || !Finite(camera->farClip) || camera->nearClip <= 0 ||
                camera->farClip <= camera->nearClip)
                return invalid(id, "CameraComponent");
            if (camera->isPerspective) {
                try {
                    Mat4::Perspective(ToRadians(camera->fov), 1.0f, camera->nearClip,
                                      camera->farClip);
                } catch (const std::invalid_argument&) {
                    return invalid(id, "CameraComponent");
                }
            }
        }
        if (const auto* rb2d = TryGetComponent<Rigidbody2DComponent>(id)) {
            const int type = static_cast<int>(rb2d->type);
            if (type < 0 || type > 2 || !Finite(rb2d->velocity) || !Finite(rb2d->mass) ||
                rb2d->mass <= 0.0f || !Finite(rb2d->gravityScale))
                return invalid(id, "Rigidbody2DComponent");
        }
        if (const auto* col2d = TryGetComponent<BoxCollider2DComponent>(id)) {
            if (!Finite(col2d->size) || col2d->size.x <= 0.0f || col2d->size.y <= 0.0f ||
                !Finite(col2d->offset))
                return invalid(id, "BoxCollider2DComponent");
        }
        if (const auto* rb3d = TryGetComponent<Rigidbody3DComponent>(id)) {
            const int type = static_cast<int>(rb3d->type);
            if (type < 0 || type > 2 || !Finite(rb3d->velocity) || !Finite(rb3d->mass) ||
                rb3d->mass <= 0.0f || !Finite(rb3d->gravityScale))
                return invalid(id, "Rigidbody3DComponent");
        }
        if (const auto* col3d = TryGetComponent<BoxCollider3DComponent>(id)) {
            if (!Finite(col3d->size) || col3d->size.x <= 0.0f || col3d->size.y <= 0.0f ||
                col3d->size.z <= 0.0f || !Finite(col3d->offset))
                return invalid(id, "BoxCollider3DComponent");
        }
        if (const auto* capsule = TryGetComponent<CapsuleCollider3DComponent>(id)) {
            if (HasComponent<BoxCollider3DComponent>(id) || !Finite(capsule->radius) ||
                capsule->radius <= 0 || !Finite(capsule->halfHeight) || capsule->halfHeight <= 0 ||
                !Finite(capsule->offset))
                return invalid(id, "CapsuleCollider3DComponent");
        }
        if (const auto* triangleMesh = TryGetComponent<TriangleMeshCollider3DComponent>(id)) {
            if (GetPhysicsCollider(id) == PhysicsCollider::ConflictingSpatial ||
                !triangleMesh->mesh || !PhysicsWorld::ValidTriangleMesh(*triangleMesh->mesh))
                return invalid(id, "TriangleMeshCollider3DComponent");
        }
        if (const auto* character = TryGetComponent<CharacterController3DComponent>(id)) {
            if (GetPhysicsCollider(id) != PhysicsCollider::Character ||
                !Finite(character->radius) || character->radius <= 0 ||
                !Finite(character->halfHeight) || character->halfHeight <= 0 ||
                !Finite(character->maxSlopeRadians) || character->maxSlopeRadians < 0 ||
                character->maxSlopeRadians >= std::numbers::pi / 2 ||
                !Finite(character->stepHeight) || character->stepHeight < 0)
                return invalid(id, "CharacterController3DComponent");
        }
        if (const auto* map = TryGetComponent<TilemapComponent>(id)) {
            if (map->width == 0 || map->width > 256 || map->height == 0 || map->height > 256 ||
                !std::isfinite(map->tileSize) || map->tileSize <= 0 || map->tileSize > 64 ||
                map->tiles.size() != static_cast<size_t>(map->width) * map->height ||
                std::any_of(map->tiles.begin(), map->tiles.end(),
                            [](uint8_t tile) { return tile > 5; }))
                return invalid(id, "TilemapComponent");
        }
        if (const auto* script = TryGetComponent<ScriptComponent>(id)) {
            std::string fields;
            if (!SerializeScriptFields(script->fields, fields))
                return invalid(id, "ScriptComponent");
            if (script->typeName.size() > 512 || script->typeName.find('\0') != std::string::npos ||
                !IsValidUtf8(script->typeName))
                return invalid(id, "ScriptComponent");
        }
        if (const auto* animation = TryGetComponent<AnimationComponent>(id)) {
            if (!ValidAssetPath(animation->assetPath) || !std::isfinite(animation->speed) ||
                animation->clip.name.size() > MaxClipNameLength ||
                !IsValidUtf8(animation->clip.name) || !std::isfinite(animation->clip.duration) ||
                animation->clip.duration <= 0 || animation->clip.keyframes.size() > 4096)
                return invalid(id, "AnimationComponent");
            double previousTime = -1;
            for (const auto& key : animation->clip.keyframes) {
                if (!std::isfinite(key.time) || key.time < 0 || key.time <= previousTime ||
                    !Finite(key.position) || !Finite(key.rotation) || !Finite(key.scale))
                    return invalid(id, "AnimationComponent");
                previousTime = key.time;
            }
        }
        if (const auto* animator = TryGetComponent<AnimatorComponent>(id)) {
            if (!ValidAssetPath(animator->controllerPath) || animator->parameters.size() > 256)
                return invalid(id, "AnimatorComponent");
            for (const auto& parameter : animator->parameters)
                if (parameter.type < AnimationParameterType::Float ||
                    parameter.type > AnimationParameterType::Trigger ||
                    !std::isfinite(parameter.value))
                    return invalid(id, "AnimatorComponent");
        }
    }
    return true;
}

void Testing::InjectSaveFault(SaveFault fault, uint32 count) {
    s_InjectedSaveFault = fault;
    s_InjectedSaveFaultCount = count;
}

void Testing::ClearSaveFaults() {
    s_InjectedSaveFault = SaveFault::None;
    s_InjectedSaveFaultCount = 0;
}

std::string Scene::GetLastSaveError() {
    return s_LastSaveError;
}

const std::string& Scene::GetLastSerializationError() const noexcept {
    return serializationError_;
}

bool Scene::Serialize(const std::string& filepath) {
    return Serialize(filepath, nullptr);
}

bool Scene::Serialize(const std::string& filepath, std::string* writtenData) {
    return Serialize(filepath, writtenData, SceneSaveMode::Authored);
}

bool Scene::Serialize(const std::string& filepath, std::string* writtenData, SceneSaveMode mode) {
    if (filepath.empty() || filepath.find('\0') != std::string::npos || !IsValidUtf8(filepath)) {
        SetSaveError("Scene save failed: invalid UTF-8 or embedded NUL in filepath");
        return false;
    }
    std::string serialized;
    if (!SerializeToString(serialized)) {
        SetSaveError("Scene save failed: " + serializationError_);
        return false;
    }
    namespace fs = std::filesystem;
    WorldMatrices transforms(*this);
    for (const auto id : entities_) {
        const auto collider = GetPhysicsCollider(id);
        if (collider != PhysicsCollider::PlanarBox && collider != PhysicsCollider::SpatialBox &&
            collider != PhysicsCollider::Capsule && collider != PhysicsCollider::TriangleMesh &&
            collider != PhysicsCollider::Character)
            continue;
        if (const auto* error = ScenePhysicsWorld::ValidateAuthoredBody(
                *this, transforms, id, collider == PhysicsCollider::PlanarBox)) {
            serializationError_ = "Entity #" + std::to_string(id) + ": " + error;
            SetSaveError("Scene save failed: " + serializationError_);
            return false;
        }
    }
    const fs::path targetPath = Utf8Path(filepath);
    if (mode == SceneSaveMode::RequireLoadable &&
        (!GetComponentEntityIds<SceneReferenceComponent>().empty() ||
         PrefabLibrary::IsPrefabPath(targetPath)) &&
        !SceneManager::ValidateForLoad(targetPath, serialized, serializationError_)) {
        SetSaveError("Scene save failed: " + serializationError_);
        return false;
    }
    std::error_code ec;
    const fs::path parentDir = targetPath.parent_path();
    if (!parentDir.empty() && !fs::is_directory(parentDir, ec)) {
        SetSaveError("Scene save failed: parent directory does not exist for '" + filepath + "'");
        return false;
    }

    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto threadId = std::hash<std::thread::id>{}(std::this_thread::get_id());
    const uint64 seq = ++s_SaveSequence;
    fs::path tempPath = targetPath;
    tempPath += ".saving-" + std::to_string(now) + "-" + std::to_string(threadId) + "-" +
                std::to_string(seq);

    if (!WriteTempFileFlushed(tempPath, serialized))
        return false;

    std::lock_guard<std::mutex> replaceLock(s_FileReplaceMutex);
    if (!AtomicReplaceFile(tempPath, targetPath, seq))
        return false;

    if (writtenData)
        writtenData->swap(serialized);
    ClearSaveError();
    return true;
}

namespace {
bool ValidLegacySpritePath(const std::string& path) {
    if (path.empty())
        return true;
    if (path.size() > 4096 || !IsValidUtf8(path) ||
        path.find_first_of("\\:") != std::string::npos ||
        std::any_of(path.begin(), path.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        return false;
    const auto file = Utf8Path(path);
    return !file.has_root_path() && std::none_of(file.begin(), file.end(), [](const auto& part) {
        return part.empty() || part == "." || part == "..";
    });
}

std::string ResolveLegacySpritePath(const std::string& value, const std::string& source,
                                    const std::string& assetRoot) {
    namespace fs = std::filesystem;
    auto root =
        assetRoot.empty() ? fs::absolute(Utf8Path(source)).parent_path() : Utf8Path(assetRoot);
    if (assetRoot.empty()) {
        for (auto folder = root; !folder.empty() && folder != folder.parent_path();
             folder = folder.parent_path()) {
            std::error_code error;
            if (fs::is_regular_file(folder / "project.luxproj", error)) {
                root = folder;
                break;
            }
        }
    }
    root = fs::weakly_canonical(root);
    const auto resolved = fs::weakly_canonical(root / Utf8Path(value));
    const auto relative = resolved.lexically_relative(root);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
        throw std::invalid_argument("Invalid legacy sprite texture path");
    return PathToUtf8(resolved);
}
} // namespace

bool Scene::DeserializeStream(std::istream& in, const std::string& source,
                              const std::string& assetRoot) {
    in.imbue(std::locale::classic());
    std::string header;
    unsigned version = 0;
    uint64 count = 0;
    if (!(in >> header >> version >> count) || header != "LuxEngineScene" ||
        (version < 1 || version > 6) || count > MaxSceneEntities)
        return false;
    Scene parsed;
    parsed.nextEntityId_ = 1;
    uint32 lastId = 0;
    try {
        in >> std::ws;
        const bool texturedV3 = version == 3 && in.peek() != 'S';
        if (version >= 3 && !texturedV3) {
            std::string marker;
            SceneSettings settings;
            if (!(in >> marker >> settings.clearColor >> settings.exposure >> settings.gravity >>
                  settings.gravity3D >> settings.overrideGravity >> settings.fixedStep >>
                  settings.physicsSubsteps) ||
                marker != "Settings" || !parsed.SetSettings(settings))
                return false;
        }
        if (version >= 6) {
            std::string marker;
            int mode = -1;
            auto settings = parsed.GetSettings();
            auto& r = settings.render3D;
            if (!(in >> marker >> mode >> r.sun.direction >> r.sun.color >> r.sun.intensity >>
                  r.environmentColor >> r.environmentIntensity >> r.environmentRotation >>
                  std::quoted(r.environmentPath) >> r.imageBasedLighting >> r.showSkybox >>
                  r.toneMapping >> r.shadows >> r.shadowResolution >> r.shadowRange >>
                  r.shadowDepthBias >> r.shadowNormalBias) ||
                marker != "Render3D" || mode < 0 || mode > 1 || !IsValidUtf8(r.environmentPath))
                return false;
            r.mode = static_cast<Render3DMode>(mode);
            if (!parsed.SetSettings(settings))
                return false;
        }
        for (uint64 n = 0; n < count; ++n) {
            if (version >= 2) {
                uint32 id = 0;
                if (!(in >> id) || id == 0 || id <= lastId ||
                    id == std::numeric_limits<uint32>::max())
                    return false;
                parsed.nextEntityId_ = id;
                lastId = id;
            }
            auto entity = parsed.CreateEntity();
            entity.RemoveComponent<TagComponent>();
            entity.RemoveComponent<TransformComponent>();
            auto load = [&]<class T>(auto read) {
                bool present = false;
                if (!(in >> present))
                    throw std::runtime_error("Invalid scene");
                if (present) {
                    T c{};
                    read(c);
                    if (!in)
                        throw std::runtime_error("Invalid component");
                    entity.AddComponent<T>(std::move(c));
                }
            };
            load.operator()<TagComponent>([&](auto& c) {
                in >> std::quoted(c.tag);
                if (c.tag.size() > MaxTagStringLength || !IsValidUtf8(c.tag))
                    in.setstate(std::ios::failbit);
            });
            load.operator()<TransformComponent>([&](auto& c) {
                in >> c.position >> c.rotation >> c.scale;
                if (!Finite(c.position) || !Finite(c.rotation) || !Finite(c.scale))
                    in.setstate(std::ios::failbit);
            });
            load.operator()<SpriteRendererComponent>([&](auto& c) {
                in >> c.color;
                if (texturedV3) {
                    in >> std::ws;
                    if (in.peek() != '"' || !(in >> std::quoted(c.texturePath)) ||
                        !ValidLegacySpritePath(c.texturePath)) {
                        in.setstate(std::ios::failbit);
                        return;
                    }
                    if (!c.texturePath.empty() && (!source.empty() || !assetRoot.empty()))
                        c.texturePath = ResolveLegacySpritePath(c.texturePath, source, assetRoot);
                }
                if (!Finite(c.color))
                    in.setstate(std::ios::failbit);
            });
            load.operator()<MeshRendererComponent>([&](auto& c) {
                in >> c.material.albedoColor >> c.material.metallic >> c.material.roughness;
                if (version >= 4) {
                    in >> std::quoted(c.meshPath);
                    if (c.meshPath.size() > 4096 || c.meshPath.find('\0') != std::string::npos ||
                        !IsValidUtf8(c.meshPath))
                        in.setstate(std::ios::failbit);
                }
                if (version >= 5) {
                    in >> std::quoted(c.material.baseColorTexture);
                    if (c.material.baseColorTexture.size() > 4096 ||
                        c.material.baseColorTexture.find('\0') != std::string::npos ||
                        !IsValidUtf8(c.material.baseColorTexture))
                        in.setstate(std::ios::failbit);
                }
                if (!Finite(c.material.albedoColor) || !Finite(c.material.metallic) ||
                    !Finite(c.material.roughness))
                    in.setstate(std::ios::failbit);
            });
            load.operator()<CameraComponent>([&](auto& c) {
                c.farClip = 1000.0;
                in >> c.isPrimary >> c.isPerspective >> c.fov >> c.orthoSize;
                if (!Finite(c.fov) || c.fov <= 0.0f || c.fov >= 180.0f || !Finite(c.orthoSize) ||
                    c.orthoSize <= 0.0f)
                    in.setstate(std::ios::failbit);
            });
            auto body = [&](auto& c) {
                int type = 0;
                in >> type >> c.velocity >> c.mass >> c.gravityScale;
                if (type < 0 || type > 2 || !Finite(c.velocity) || !Finite(c.mass) ||
                    c.mass <= 0.0f || !Finite(c.gravityScale))
                    in.setstate(std::ios::failbit);
                c.type = static_cast<BodyType>(type);
            };
            load.operator()<Rigidbody2DComponent>([&](auto& c) {
                body(c);
                in >> c.isGrounded;
            });
            load.operator()<BoxCollider2DComponent>([&](auto& c) {
                in >> c.size >> c.offset >> c.isTrigger;
                if (!Finite(c.size) || c.size.x <= 0.0f || c.size.y <= 0.0f || !Finite(c.offset))
                    in.setstate(std::ios::failbit);
            });
            load.operator()<Rigidbody3DComponent>(body);
            load.operator()<BoxCollider3DComponent>([&](auto& c) {
                in >> c.size >> c.offset >> c.isTrigger;
                if (!Finite(c.size) || c.size.x <= 0.0f || c.size.y <= 0.0f || c.size.z <= 0.0f ||
                    !Finite(c.offset))
                    in.setstate(std::ios::failbit);
            });
            if (version >= 2) {
                load.operator()<TilemapComponent>([&](auto& c) {
                    std::string cells;
                    in >> c.width >> c.height >> c.tileSize >> std::quoted(cells);
                    if (c.width == 0 || c.width > 256 || c.height == 0 || c.height > 256 ||
                        !std::isfinite(c.tileSize) || c.tileSize <= 0.0f || c.tileSize > 64.0f ||
                        cells.size() != static_cast<size_t>(c.width) * c.height) {
                        in.setstate(std::ios::failbit);
                        return;
                    }
                    c.tiles.clear();
                    c.tiles.reserve(cells.size());
                    for (char tile : cells) {
                        if (tile < '0' || tile > '5') {
                            in.setstate(std::ios::failbit);
                            return;
                        }
                        c.tiles.push_back(static_cast<uint8_t>(tile - '0'));
                    }
                });
                load.operator()<AnimationComponent>([&](auto& c) {
                    size_t keyCount = 0;
                    in >> std::quoted(c.clip.name) >> c.clip.duration >> c.clip.loop >> c.playing >>
                        keyCount;
                    if (c.clip.name.size() > MaxClipNameLength || !IsValidUtf8(c.clip.name) ||
                        keyCount > 4096 || !std::isfinite(c.clip.duration) ||
                        c.clip.duration <= 0.0f) {
                        in.setstate(std::ios::failbit);
                        return;
                    }
                    for (size_t keyIndex = 0; keyIndex < keyCount && in; ++keyIndex) {
                        Keyframe key;
                        in >> key.time >> key.position >> key.rotation >> key.scale;
                        if (!std::isfinite(key.time) || key.time < 0.0f || !Finite(key.position) ||
                            !Finite(key.rotation) || !Finite(key.scale)) {
                            in.setstate(std::ios::failbit);
                            return;
                        }
                        if (in)
                            c.clip.AddKeyframe(key);
                    }
                });
            }
            if (version >= 3 && !texturedV3) {
                load.operator()<HierarchyComponent>([&](auto& c) { in >> c.parent >> c.group; });
                load.operator()<SceneReferenceComponent>([&](auto& c) {
                    int mode = 0;
                    uint64 mappingCount = 0;
                    in >> std::quoted(c.path) >> mode >> std::quoted(c.baseline) >>
                        std::quoted(c.suspended) >> c.streamCenter >> c.streamLoadRadius >>
                        c.streamUnloadRadius >> c.loaded >> mappingCount;
                    if (mappingCount > MaxSceneEntities || mode < 0 || mode > 2) {
                        in.setstate(std::ios::failbit);
                        return;
                    }
                    c.mode = static_cast<SceneReferenceMode>(mode);
                    for (uint64 index = 0; index < mappingCount && in; ++index) {
                        uint32 source = 0, local = 0;
                        in >> source >> local;
                        c.entityMap.emplace_back(source, local);
                    }
                });
                load.operator()<InstanceSourceComponent>(
                    [&](auto& c) { in >> c.instanceRoot >> c.sourceEntity; });
            }
        }
        if (!ValidSceneMetadata(parsed))
            return false;
        in >> std::ws;
        if (!in.eof())
            return false;
    } catch (const std::exception&) {
        return false;
    }
    AdoptLoadedScene(parsed);
    return true;
}

void Scene::AdoptLoadedScene(Scene& parsed) {
    auto nextLifetime = std::make_shared<Generation>();
    auto nextScriptLifetime = std::make_shared<uint64>(0);
    pools_.swap(parsed.pools_);
    entities_.swap(parsed.entities_);
    referenceIdentities_.swap(parsed.referenceIdentities_);
    entitiesByReferenceIdentity_.swap(parsed.entitiesByReferenceIdentity_);
    nextEntityId_ = parsed.nextEntityId_;
    std::swap(renderInstanceScope_, parsed.renderInstanceScope_);
    std::swap(settings_, parsed.settings_);
    ResetPhysicsTiming();
    physics2D_.reset();
    physics3D_.reset();
    characterMotions_.clear();
    modelAssets_.clear();
    collisionEvents2D_.clear();
    collisionEvents3D_.clear();
    lifetime_ = std::move(nextLifetime);
    scriptLifetime_ = std::move(nextScriptLifetime);
}

bool Scene::DeserializeFromString(const std::string& data) {
    return DeserializeWithSource(data, {}, {});
}

bool Scene::DeserializeWithSource(const std::string& data, const std::string& source,
                                  const std::string& assetRoot) {
    serializationError_.clear();
    if (data.empty() || data.size() > MaxSceneSizeBytes) {
        serializationError_ = data.empty() ? "Empty scene" : "Scene exceeds 64 MiB";
        return false;
    }
    const auto first = data.find_first_not_of(" \t\r\n");
    if (first != std::string::npos && data[first] == '{')
        return DeserializeJson(data);
    std::istringstream in(data);
    if (!DeserializeStream(in, source, assetRoot)) {
        serializationError_ = "Invalid legacy scene data";
        return false;
    }
    return true;
}

bool Scene::Deserialize(const std::string& filepath) {
    serializationError_.clear();
    if (filepath.empty() || filepath.find('\0') != std::string::npos || !IsValidUtf8(filepath)) {
        serializationError_ = "Invalid scene path";
        return false;
    }
    std::error_code ec;
    const auto path = Utf8Path(filepath);
    const auto fileSize = std::filesystem::file_size(path, ec);
    if (ec || fileSize == 0 || fileSize > MaxSceneSizeBytes) {
        serializationError_ = ec              ? "Cannot access scene: " + filepath
                              : fileSize == 0 ? "Empty scene"
                                              : "Scene exceeds 64 MiB";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        serializationError_ = "Cannot open scene: " + filepath;
        return false;
    }
    std::string data(static_cast<size_t>(fileSize), '\0');
    if (!in.read(data.data(), static_cast<std::streamsize>(data.size())) ||
        in.peek() != std::char_traits<char>::eof() || in.bad()) {
        serializationError_ = "Cannot read complete scene: " + filepath;
        return false;
    }
    if (!DeserializeWithSource(data, filepath, {}))
        return false;
    sourcePath_ = filepath;
    return true;
}

const SceneSettings& Scene::GetSettings() const noexcept {
    return settings_;
}

const std::string& Scene::GetSourcePath() const noexcept {
    return sourcePath_;
}

void Scene::SetSourcePath(std::string path) {
    sourcePath_ = std::move(path);
}

const std::vector<Collision2DEvent>& Scene::GetCollisionEvents2D() const {
    return collisionEvents2D_;
}

uint32 Scene::GetEntityCount() const {
    return static_cast<uint32>(entities_.size());
}

bool Scene::IsAlive(uint32 id) const {
    return entities_.contains(id);
}

uint32 Scene::ResolveScriptEntityReference(const ScriptEntityReference& reference) const {
    if (!reference.identity)
        return IsAlive(reference.id) ? reference.id : 0;
    const auto found = entitiesByReferenceIdentity_.find(reference.identity);
    return found != entitiesByReferenceIdentity_.end() ? found->second : 0;
}

bool Scene::SetReferenceIdentity(uint32 id, uint64 identity) {
    if (!IsAlive(id) || !identity || entitiesByReferenceIdentity_.contains(identity))
        return false;
    auto [entry, added] = referenceIdentities_.emplace(id, identity);
    if (!added)
        return false;
    try {
        entitiesByReferenceIdentity_.emplace(identity, id);
    } catch (...) {
        referenceIdentities_.erase(entry);
        throw;
    }
    return true;
}

uint64 Scene::NewReferenceIdentity() {
    static std::atomic<uint64> nextIdentity([] {
        std::random_device random;
        return (static_cast<uint64>(random()) << 32) | random();
    }());
    uint64 candidate;
    do {
        candidate = nextIdentity.fetch_add(1);
    } while (!candidate);
    return candidate;
}

void Scene::EraseReferenceIdentity(uint32 id) {
    if (const auto found = referenceIdentities_.find(id); found != referenceIdentities_.end()) {
        entitiesByReferenceIdentity_.erase(found->second);
        referenceIdentities_.erase(found);
    }
}

void Scene::RefreshScriptReferenceIds() {
    const auto scripts = pools_.find(typeid(ScriptComponent));
    if (scripts == pools_.end())
        return;
    auto& values = static_cast<Pool<ScriptComponent>&>(*scripts->second).values;
    for (auto& [id, script] : values) {
        for (auto& [name, value] : script.fields) {
            auto* reference = std::get_if<ScriptEntityReference>(&value);
            if (reference && reference->identity)
                if (const auto resolved = ResolveScriptEntityReference(*reference))
                    reference->id = resolved;
        }
    }
}

std::weak_ptr<int> Scene::Lifetime() const {
    return lifetime_->observer;
}

void Scene::RequireAlive(uint32 id) const {
    if (!IsAlive(id))
        throw std::out_of_range("Entity is not alive");
}

Scene::PoolBase::~PoolBase() = default;
} // namespace LuxEngine

namespace LuxEngine {
const std::vector<Collision3DEvent>& Scene::GetCollisionEvents3D() const {
    return collisionEvents3D_;
}
} // namespace LuxEngine
