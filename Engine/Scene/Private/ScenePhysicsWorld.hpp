#pragma once

#include <LuxEngine/ECS/ECS.hpp>
#include <LuxEngine/Physics/PhysicsWorld.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <optional>
#include <span>
#include <unordered_map>

namespace LuxEngine {
class ScenePhysicsWorld final {
public:
    explicit ScenePhysicsWorld(bool planar);
    static const char* ValidateAuthoredBody(const Scene& scene, Scene::WorldMatrices& transforms,
                                            uint32 id, bool planar);
    void Step(Scene& scene, std::span<const uint32> entities, double dt, uint32 index, uint32 count,
              const std::unordered_map<uint32, Vec3>& rootMotion,
              std::span<const uint32> characters = {});
    void Remove(uint32 entity);
    void RememberKinematicLocalPoses(const Scene& scene);
    using Poses = std::unordered_map<uint32, TransformComponent>;
    const Poses& GetWorldPoses(const Scene& scene, std::span<const uint32> characters = {});
    const std::vector<Collision3DEvent>& BeganContacts() const;
    const std::string& GetLastError() const;
    void SetPoseError(uint32 entity);
    bool IsGrounded(uint32 entity) const;
    bool Overlap3D(Vec3 center, const OverlapShape3D& shape, std::vector<uint32>& results,
                   uint32 ignoreEntity, bool includeTriggers, PhysicsQueryTargets targets) const;
    bool Raycast(Vec3 origin, Vec3 direction, float maxDistance, RaycastHit3D& hit,
                 uint32 ignoreEntity, bool includeTriggers, PhysicsQueryTargets targets) const;

private:
    static const char* DescribeCharacter(const Scene& scene, Scene::WorldMatrices& transforms,
                                         uint32 id, const TransformComponent* local, uint32 parent,
                                         CharacterController3DComponent& settings, Vec3& position);
    static const char* DescribeBody(const Scene& scene, Scene::WorldMatrices& transforms, uint32 id,
                                    bool planar, PhysicsBodyDescription& body,
                                    TransformComponent& transform);
    void StepCharacters(Scene& scene, std::span<const uint32> characters, double dt, uint32 index,
                        uint32 count, const std::unordered_map<uint32, Vec3>& rootMotion,
                        const Vec3& gravity);
    bool planar_;
    bool capacityExceeded_ = false;
    PhysicsWorld world_;

    struct PreparedCharacter {
        uint32 id;
        Vec3 position;
        Vec3 velocity;
        double jump;
    };

    std::vector<PreparedCharacter> preparedCharacters_;
    std::vector<PhysicsBodyDescription> descriptions_;
    std::vector<uint32> active_;
    std::vector<uint32> worldPoseBodies_;
    Poses poses_;
    std::unordered_map<uint32, TransformComponent> kinematicTargets_;

    struct LocalPose {
        uint32 parent;
        Vec3 position;
        Vec3 rotation;
        Mat4 parentWorld;
    };

    struct LocalKinematicMotion {
        Vec3 startPosition;
        Vec3 targetPosition;
        Vec3 startRotation;
        Vec3 targetRotation;
        Mat4 parentWorld;
        Mat4 inverseParentWorld;

        Vec3 StepVelocity(const Vec3& worldPoint, double dt, uint32 index, uint32 count) const;
    };

    struct InheritedKinematicMotion {
        uint32 parent;
        std::optional<LocalKinematicMotion> localMotion;
    };

    std::unordered_map<uint32, LocalPose> previousKinematicLocals_;
    std::unordered_map<uint32, InheritedKinematicMotion> inheritedKinematicMotion_;
    std::string error_;
    std::string lastError_;
    std::string poseError_;
};
} // namespace LuxEngine
