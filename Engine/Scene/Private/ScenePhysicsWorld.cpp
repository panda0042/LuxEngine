#include "ScenePhysicsWorld.hpp"
#include <LuxEngine/Core/Log.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace LuxEngine {
namespace {
bool FiniteMatrix(const Mat4& matrix) {
    return std::all_of(std::begin(matrix.elements), std::end(matrix.elements),
                       [](double value) { return std::isfinite(value); });
}

bool OrthogonalPhysicsAxes(const Mat4& matrix, int count) {
    const auto* m = matrix.elements;
    const Vec3 axes[] = {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}};
    const double lengths[] = {std::hypot(m[0], m[1], m[2]), std::hypot(m[4], m[5], m[6]),
                              std::hypot(m[8], m[9], m[10])};
    for (int axis = 0; axis < count; ++axis)
        if (!std::isfinite(lengths[axis]) || lengths[axis] <= 0)
            return false;
    for (int a = 0; a < count; ++a)
        for (int b = a + 1; b < count; ++b) {
            const double dot = (axes[a].x / lengths[a]) * (axes[b].x / lengths[b]) +
                               (axes[a].y / lengths[a]) * (axes[b].y / lengths[b]) +
                               (axes[a].z / lengths[a]) * (axes[b].z / lengths[b]);
            if (std::abs(dot) > 1e-4)
                return false;
        }
    return true;
}

bool UniformScale(const Vec3& scale) {
    const auto [minimum, maximum] =
        std::minmax({std::abs(scale.x), std::abs(scale.y), std::abs(scale.z)});
    return minimum > 0 && maximum - minimum <= maximum * 1e-6;
}

bool SameCoordinates(const Vec3& a, const Vec3& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
} // namespace

ScenePhysicsWorld::ScenePhysicsWorld(bool planar) : planar_(planar), world_(planar) {}

Vec3 ScenePhysicsWorld::LocalKinematicMotion::StepVelocity(const Vec3& worldPoint, double dt,
                                                           uint32 index, uint32 count) const {
    const auto travel = targetPosition - startPosition;
    const double fraction = 1.0 / count;
    auto displacement = travel * fraction;
    if (!SameCoordinates(startRotation, targetRotation)) {
        const double start = index * fraction;
        TransformComponent before, after;
        before.rotation = SlerpRotation(startRotation, targetRotation, start);
        after.rotation = SlerpRotation(startRotation, targetRotation, (index + 1) * fraction);
        const auto localPoint =
            inverseParentWorld.TransformDirection(worldPoint - parentWorld.TransformPoint({}));
        const auto offset = localPoint - (startPosition + travel * start);
        const auto localRotation = after.GetTransform() * before.GetTransform().InverseAffine();
        displacement += localRotation.TransformDirection(offset) - offset;
    }
    return parentWorld.TransformDirection(displacement) * (1.0 / dt);
}

void ScenePhysicsWorld::Remove(uint32 entity) {
    world_.Remove(entity);
    if (!planar_)
        world_.RemoveCharacter(entity);
    kinematicTargets_.erase(entity);
    previousKinematicLocals_.erase(entity);
    inheritedKinematicMotion_.erase(entity);
}

void ScenePhysicsWorld::RememberKinematicLocalPoses(const Scene& scene) {
    previousKinematicLocals_.clear();
    for (const auto id : active_) {
        const auto* rigid = scene.TryGetComponent<Rigidbody3DComponent>(id);
        const auto parent = scene.GetParent(id);
        if (rigid && rigid->type == BodyType::Kinematic && parent) {
            const auto& local = scene.GetComponent<TransformComponent>(id);
            previousKinematicLocals_.emplace(id, LocalPose{parent, local.position, local.rotation,
                                                           scene.GetWorldMatrix(parent)});
        }
    }
}

const char* ScenePhysicsWorld::DescribeBody(const Scene& scene, Scene::WorldMatrices& transforms,
                                            uint32 id, bool planar, PhysicsBodyDescription& body,
                                            TransformComponent& transform) {
    const auto* capsule = planar ? nullptr : scene.TryGetComponent<CapsuleCollider3DComponent>(id);
    const auto* box = planar ? nullptr : scene.TryGetComponent<BoxCollider3DComponent>(id);
    const auto* mesh =
        planar ? nullptr : scene.TryGetComponent<TriangleMeshCollider3DComponent>(id);
    const auto* rigid3D = planar ? nullptr : scene.TryGetComponent<Rigidbody3DComponent>(id);
    const auto* rigid2D = planar ? scene.TryGetComponent<Rigidbody2DComponent>(id) : nullptr;
    if ((capsule && box) || (mesh && (box || capsule)))
        return mesh ? "Triangle mesh and another 3D collider cannot coexist"
                    : "Box and Capsule colliders cannot coexist";
    if (mesh && rigid3D && rigid3D->type != BodyType::Static)
        return "Triangle mesh requires a static body";
    const auto* local = scene.TryGetComponent<TransformComponent>(id);
    if (!local)
        return "missing collider transform";
    const bool parented = scene.GetParent(id) != 0;
    const auto matrix = parented ? transforms.World(id) : local->GetTransform();
    if (!FiniteMatrix(matrix))
        return "non-finite world transform";
    if (!OrthogonalPhysicsAxes(matrix, planar ? 2 : 3))
        return "degenerate or sheared collider transform is unsupported";
    try {
        transform = parented ? transforms.Transform(id, matrix) : *local;
    } catch (const std::logic_error&) {
        return "invalid world transform";
    }
    body.entity = id;
    body.position = transform.position;
    body.rotation = transform.rotation;
    if (planar) {
        const auto& collider = scene.GetComponent<BoxCollider2DComponent>(id);
        body.size = {collider.size.x * std::abs(transform.scale.x),
                     collider.size.y * std::abs(transform.scale.y), .2f};
        body.offset = {collider.offset.x * transform.scale.x, collider.offset.y * transform.scale.y,
                       0};
        body.trigger = collider.isTrigger;
        if (rigid2D) {
            body.type = rigid2D->type;
            body.velocity = {rigid2D->velocity.x, rigid2D->velocity.y, 0};
            body.gravityScale = rigid2D->gravityScale;
            body.mass = rigid2D->mass;
        }
    } else {
        if (mesh) {
            body.shape = ColliderShape3D::TriangleMesh;
            body.size = transform.scale;
            body.mesh = mesh->mesh;
        } else {
            const Vec3 scale{std::abs(transform.scale.x), std::abs(transform.scale.y),
                             std::abs(transform.scale.z)};
            if (capsule) {
                if (!UniformScale(scale))
                    return "Capsule requires uniform world scale";
                body.shape = ColliderShape3D::Capsule;
                body.radius = capsule->radius * scale.y;
                body.halfHeight = capsule->halfHeight * scale.y;
            } else
                body.size = {box->size.x * scale.x, box->size.y * scale.y, box->size.z * scale.z};
            const auto& offset = capsule ? capsule->offset : box->offset;
            body.offset = {offset.x * transform.scale.x, offset.y * transform.scale.y,
                           offset.z * transform.scale.z};
            body.trigger = capsule ? capsule->isTrigger : box->isTrigger;
        }
        if (rigid3D) {
            body.type = rigid3D->type;
            body.velocity = rigid3D->velocity;
            body.gravityScale = rigid3D->gravityScale;
            body.mass = rigid3D->mass;
        }
    }
    return nullptr;
}

const char* ScenePhysicsWorld::DescribeCharacter(const Scene& scene,
                                                 Scene::WorldMatrices& transforms, uint32 id,
                                                 const TransformComponent* local, uint32 parent,
                                                 CharacterController3DComponent& settings,
                                                 Vec3& position) {
    if (!local)
        return "requires a Transform component";
    TransformComponent pose = *local;
    if (parent) {
        try {
            const auto matrix = transforms.World(id);
            if (!FiniteMatrix(matrix) || !OrthogonalPhysicsAxes(matrix, 3))
                return "non-finite, degenerate or sheared world transform";
            pose = transforms.Transform(id, matrix);
        } catch (const std::logic_error&) {
            return "invalid world transform";
        }
    } else if (!std::isfinite(pose.rotation.x) || !std::isfinite(pose.rotation.y) ||
               !std::isfinite(pose.rotation.z) || !std::isfinite(pose.scale.x) ||
               !std::isfinite(pose.scale.y) || !std::isfinite(pose.scale.z)) {
        return "non-finite world transform";
    }
    if (!UniformScale(pose.scale))
        return "requires uniform world scale";
    position = pose.position;
    const double scale = std::abs(pose.scale.y);
    settings = scene.GetComponent<CharacterController3DComponent>(id);
    settings.radius *= scale;
    settings.halfHeight *= scale;
    settings.stepHeight *= scale;
    return nullptr;
}

const char* ScenePhysicsWorld::ValidateAuthoredBody(const Scene& scene,
                                                    Scene::WorldMatrices& transforms, uint32 id,
                                                    bool planar) {
    if (scene.HasComponent<CharacterController3DComponent>(id)) {
        CharacterController3DComponent settings;
        Vec3 position;
        if (const auto* error = DescribeCharacter(scene, transforms, id,
                                                  scene.TryGetComponent<TransformComponent>(id),
                                                  scene.GetParent(id), settings, position))
            return error;
        return PhysicsWorld::CharacterValidationError(settings, position);
    }
    PhysicsBodyDescription body;
    TransformComponent transform;
    if (const auto* error = DescribeBody(scene, transforms, id, planar, body, transform))
        return error;
    return PhysicsWorld::BodyValidationError(body);
}

void ScenePhysicsWorld::Step(Scene& scene, std::span<const uint32> entities, double dt,
                             uint32 index, uint32 count,
                             const std::unordered_map<uint32, Vec3>& rootMotion,
                             std::span<const uint32> characters) {
    if (index == 0) {
        kinematicTargets_.clear();
        inheritedKinematicMotion_.clear();
        if (characters.empty())
            previousKinematicLocals_.clear();
    }
    error_.clear();
    const auto& settings = scene.GetSettings();
    world_.ConfigureSimulation(settings.physicsWorkers, settings.physicsSleeping);
    const auto gravity2D =
        settings.overrideGravity ? settings.gravity : PhysicsEngine::GetGravity2D();
    const auto gravity = planar_                    ? Vec3{gravity2D.x, gravity2D.y, 0}
                         : settings.overrideGravity ? settings.gravity3D
                                                    : PhysicsEngine::GetGravity3D();
    descriptions_.clear();
    descriptions_.reserve(entities.size());

    struct AppliedMotion {
        Vec3 drive;
        Vec3 expectedVelocity;
    };

    std::unordered_map<uint32, AppliedMotion> animationVelocities;
    active_.clear();
    worldPoseBodies_.clear();
    Scene::WorldMatrices transforms(scene);
    for (const auto id : entities) {
        auto* rigid2D = planar_ ? scene.TryGetComponent<Rigidbody2DComponent>(id) : nullptr;
        if (rigid2D)
            rigid2D->isGrounded = false;
        if (!scene.HasComponent<TransformComponent>(id))
            continue;
        const bool parented = scene.GetParent(id) != 0;
        TransformComponent transform;
        PhysicsBodyDescription body;
        if (const auto* error = DescribeBody(scene, transforms, id, planar_, body, transform)) {
            if (error_.empty())
                error_ = "Jolt physics entity #" + std::to_string(id) + ": " + error;
            continue;
        }
        if (index == 0 && !characters.empty() && body.type == BodyType::Kinematic) {
            const auto previous = previousKinematicLocals_.find(id);
            if (previous != previousKinematicLocals_.end() &&
                previous->second.parent == scene.GetParent(id)) {
                const auto parent = previous->second.parent;
                const auto& local = scene.GetComponent<TransformComponent>(id);
                if (SameCoordinates(local.position, previous->second.position) &&
                    SameCoordinates(local.rotation, previous->second.rotation)) {
                    inheritedKinematicMotion_.emplace(id, InheritedKinematicMotion{parent, {}});
                } else {
                    bool authoredHierarchy = true;
                    for (auto ancestor = parent; ancestor && authoredHierarchy;
                         ancestor = scene.GetParent(ancestor))
                        authoredHierarchy =
                            scene.GetPhysicsCollider(ancestor) == Scene::PhysicsCollider::None;
                    const auto parentWorld = transforms.World(parent);
                    if (authoredHierarchy && FiniteMatrix(parentWorld) &&
                        !std::ranges::equal(parentWorld.elements,
                                            previous->second.parentWorld.elements)) {
                        try {
                            inheritedKinematicMotion_.emplace(
                                id, InheritedKinematicMotion{
                                        parent, LocalKinematicMotion{
                                                    previous->second.position, local.position,
                                                    previous->second.rotation, local.rotation,
                                                    parentWorld, parentWorld.InverseAffine()}});
                        } catch (const std::invalid_argument&) {
                        }
                    }
                }
            }
        }
        if (body.type == BodyType::Kinematic && count > 1) {
            if (const auto previous = world_.GetState(id)) {
                const auto positionChange = body.position - previous->position;
                const auto rotationChange = body.rotation - previous->rotation;
                if (index == 0 && (positionChange.Dot(positionChange) > 0 ||
                                   rotationChange.Dot(rotationChange) > 0))
                    kinematicTargets_.emplace(id, transform);
                if (const auto target = kinematicTargets_.find(id);
                    target != kinematicTargets_.end()) {
                    const double fraction = 1.0 / (count - index);
                    body.position = previous->position +
                                    (target->second.position - previous->position) * fraction;
                    body.rotation =
                        SlerpRotation(previous->rotation, target->second.rotation, fraction);
                }
            }
        }
        if (const auto motion = rootMotion.find(id);
            body.type == BodyType::Dynamic && motion != rootMotion.end()) {
            auto velocity = motion->second * (1 / (dt * count));
            if (planar_)
                velocity.z = 0;
            body.velocity += velocity;
            animationVelocities.emplace(
                id, AppliedMotion{velocity, body.velocity + gravity * (body.gravityScale * dt)});
        }
        if (body.type != BodyType::Static || parented)
            worldPoseBodies_.push_back(id);
        descriptions_.push_back(std::move(body));
        active_.push_back(id);
    }
    capacityExceeded_ = descriptions_.size() > PhysicsWorld::MaxBodies;
    if (capacityExceeded_) {
        error_ = "Jolt body limit exceeded (" + std::to_string(descriptions_.size()) + "/" +
                 std::to_string(PhysicsWorld::MaxBodies) + "), simulation paused";
        if (error_ != lastError_)
            Log::Warn(error_);
        lastError_ = error_;
        return;
    }
    if (!world_.Synchronize(descriptions_, dt) && error_.empty())
        error_ = world_.GetLastError();
    world_.Step(dt, gravity, !characters.empty());
    if (error_.empty())
        error_ = world_.GetLastError();
    if (!characters.empty()) {
        try {
            StepCharacters(scene, characters, dt, index, count, rootMotion, gravity);
        } catch (...) {
            world_.RestoreKinematicVelocities();
            throw;
        }
        world_.RestoreKinematicVelocities();
    }
    if (!error_.empty() && error_ != lastError_)
        Log::Warn(error_);
    lastError_ = error_;
    if (!animationVelocities.empty()) {
        const auto constrain = [&](uint32 entity, Vec3 towardContact) {
            const auto motion = animationVelocities.find(entity);
            if (motion == animationVelocities.end())
                return;
            auto& applied = motion->second;
            const double toward = applied.drive.Dot(towardContact);
            if (const auto state = world_.GetState(entity); toward > 0 && state) {
                const double stopped = std::clamp(
                    (applied.expectedVelocity - state->velocity).Dot(towardContact), 0.0, toward);
                applied.drive = applied.drive - towardContact * stopped;
                applied.expectedVelocity = applied.expectedVelocity - towardContact * stopped;
            }
        };
        for (const auto& contact : world_.Contacts()) {
            if (contact.isTrigger)
                continue;
            constrain(contact.entityA, contact.normal);
            constrain(contact.entityB, contact.normal * -1);
        }
    }
    for (const auto id : active_) {
        const auto state = world_.GetState(id);
        if (!state)
            continue;
        auto velocity = state->velocity;
        if (const auto motion = animationVelocities.find(id); motion != animationVelocities.end()) {
            const auto& applied = motion->second;
            const double lengthSquared = applied.drive.Dot(applied.drive);
            if (lengthSquared > 0) {
                const auto undrivenVelocity = applied.expectedVelocity - applied.drive;
                const double remaining = std::clamp(
                    (velocity - undrivenVelocity).Dot(applied.drive) / lengthSquared, 0.0, 1.0);
                velocity = velocity - applied.drive * remaining;
            }
        }
        if (planar_) {
            if (auto* rigid = scene.TryGetComponent<Rigidbody2DComponent>(id)) {
                rigid->velocity = {velocity.x, velocity.y};
                rigid->isGrounded = state->grounded;
            }
        } else if (auto* rigid = scene.TryGetComponent<Rigidbody3DComponent>(id))
            rigid->velocity = velocity;
    }
}

void ScenePhysicsWorld::StepCharacters(Scene& scene, std::span<const uint32> characters, double dt,
                                       uint32 index, uint32 count,
                                       const std::unordered_map<uint32, Vec3>& rootMotion,
                                       const Vec3& gravity) {
    Scene::WorldMatrices transforms(scene);
    preparedCharacters_.clear();
    preparedCharacters_.reserve(characters.size());
    for (const auto id : characters) {
        auto& motion = scene.characterMotions_[id];
        const double jump = std::exchange(motion.jumpSpeed, 0.0);
        motion.state.reset();
        const auto reject = [&](std::string_view reason) {
            motion.lastLocalPosition.reset();
            world_.RemoveCharacter(id);
            if (error_.empty())
                error_ = "Jolt character #" + std::to_string(id) + ": " + std::string(reason);
        };
        if (scene.GetPhysicsCollider(id) != Scene::PhysicsCollider::Character) {
            reject("cannot coexist with a rigid body or collider");
            continue;
        }
        const auto* local = scene.TryGetComponent<TransformComponent>(id);
        const auto directParent = scene.GetParent(id);
        CharacterController3DComponent settings;
        Vec3 position;
        if (const auto* error =
                DescribeCharacter(scene, transforms, id, local, directParent, settings, position)) {
            reject(error);
            continue;
        }
        auto velocity = motion.horizontalVelocity;
        if (const auto animated = rootMotion.find(id); animated != rootMotion.end()) {
            velocity.x += animated->second.x / (dt * count);
            velocity.z += animated->second.z / (dt * count);
        }
        const auto& last = motion.lastLocalPosition;
        const bool preserveVerticalVelocity = directParent && directParent == motion.lastParent &&
                                              last && SameCoordinates(local->position, *last);
        if (world_.PrepareCharacter(id, settings, position, velocity, jump, dt, gravity,
                                    preserveVerticalVelocity)) {
            preparedCharacters_.push_back({id, position, velocity, jump});
        } else {
            motion.lastLocalPosition.reset();
            if (error_.empty())
                error_ = world_.GetLastError();
            world_.RemoveCharacter(id);
        }
    }

    std::vector<uint32> ancestors;
    for (const auto& actor : preparedCharacters_) {
        ancestors.clear();
        for (auto parent = scene.GetParent(actor.id); parent; parent = scene.GetParent(parent))
            ancestors.push_back(parent);
        if (ancestors.empty() && inheritedKinematicMotion_.empty()) {
            scene.characterMotions_.at(actor.id).state =
                world_.AdvanceCharacter(actor.id, actor.velocity, actor.jump, dt, gravity, {});
            continue;
        }
        const auto supportMotionFilter = [this, &ancestors, &actor, dt, index,
                                          count](uint32 platform, const Vec3& velocity) {
            if (std::ranges::find(ancestors, platform) != ancestors.end())
                return Vec3{};
            const auto inherited = inheritedKinematicMotion_.find(platform);
            if (inherited == inheritedKinematicMotion_.end() ||
                std::ranges::find(ancestors, inherited->second.parent) == ancestors.end())
                return velocity;
            const auto& localMotion = inherited->second.localMotion;
            if (!localMotion)
                return Vec3{};
            const auto localVelocity = localMotion->StepVelocity(actor.position, dt, index, count);
            return std::hypot(localVelocity.x, localVelocity.y, localVelocity.z) <=
                           PhysicsWorld::MaxLinearVelocity
                       ? localVelocity
                       : velocity;
        };
        scene.characterMotions_.at(actor.id).state = world_.AdvanceCharacter(
            actor.id, actor.velocity, actor.jump, dt, gravity, supportMotionFilter);
    }
}

const ScenePhysicsWorld::Poses&
ScenePhysicsWorld::GetWorldPoses(const Scene& scene, std::span<const uint32> characters) {
    auto& poses = poses_;
    poses.clear();
    if (capacityExceeded_)
        return poses;
    const auto count = worldPoseBodies_.size() + characters.size();
    if (poses.bucket_count() < count)
        poses.reserve(count);
    Scene::WorldMatrices transforms(scene);
    for (const auto id : worldPoseBodies_) {
        const auto state = world_.GetState(id);
        const auto* local = scene.TryGetComponent<TransformComponent>(id);
        if (!state || !local)
            continue;
        auto transform =
            scene.GetParent(id) ? transforms.Transform(id, transforms.World(id)) : *local;
        if (planar_) {
            transform.position.x = state->position.x;
            transform.position.y = state->position.y;
            transform.rotation.z = state->rotation.z;
        } else {
            transform.position = state->position;
            transform.rotation = state->rotation;
        }
        poses.emplace(id, transform);
    }
    for (const auto id : characters) {
        CharacterController3DState state;
        if (scene.GetCharacterState3D(id, state)) {
            auto transform = scene.GetParent(id) ? transforms.Transform(id, transforms.World(id))
                                                 : scene.GetWorldTransform(id);
            transform.position = state.position;
            poses.emplace(id, transform);
        }
    }
    return poses;
}

const std::vector<Collision3DEvent>& ScenePhysicsWorld::BeganContacts() const {
    static const std::vector<Collision3DEvent> empty;
    return capacityExceeded_ ? empty : world_.BeganContacts();
}

const std::string& ScenePhysicsWorld::GetLastError() const {
    return error_.empty() ? poseError_ : error_;
}

void ScenePhysicsWorld::SetPoseError(uint32 entity) {
    std::string next;
    if (entity) {
        next = "Jolt physics entity #" + std::to_string(entity) +
               ": simulated pose cannot be applied to the scene hierarchy";
        if (next != poseError_)
            Log::Warn(next);
    }
    poseError_ = std::move(next);
}

bool ScenePhysicsWorld::IsGrounded(uint32 entity) const {
    const auto state = world_.GetState(entity);
    return state && state->grounded;
}

bool ScenePhysicsWorld::Overlap3D(Vec3 center, const OverlapShape3D& shape,
                                  std::vector<uint32>& results, uint32 ignoreEntity,
                                  bool includeTriggers, PhysicsQueryTargets targets) const {
    return world_.Overlap3D(center, shape, results, ignoreEntity, includeTriggers, targets);
}

bool ScenePhysicsWorld::Raycast(Vec3 origin, Vec3 direction, float maxDistance, RaycastHit3D& hit,
                                uint32 ignoreEntity, bool includeTriggers,
                                PhysicsQueryTargets targets) const {
    return world_.Raycast(origin, direction, maxDistance, hit, ignoreEntity, includeTriggers,
                          targets);
}

} // namespace LuxEngine
