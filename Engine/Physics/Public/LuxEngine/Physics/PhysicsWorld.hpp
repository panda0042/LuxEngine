#pragma once

#include <LuxEngine/Physics/PhysicsEngine.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace LuxEngine {

struct PhysicsBodyDescription {
    uint32 entity = 0;
    BodyType type = BodyType::Static;
    Vec3 position;
    Vec3 rotation;
    Vec3 size{1, 1, 1};
    Vec3 offset;
    Vec3 velocity;
    float mass = 1;
    float gravityScale = 1;
    bool trigger = false;
    ColliderShape3D shape = ColliderShape3D::Box;
    double radius = 0.5;
    double halfHeight = 0.5;
    std::shared_ptr<const TriangleMeshCollider3DData> mesh;
};

struct PhysicsBodyState {
    Vec3 position;
    Vec3 rotation;
    Vec3 velocity;
    bool grounded = false;
};

struct CharacterController3DState {
    Vec3 position;
    Vec3 velocity;
    Vec3 groundNormal;
    bool grounded = false;
};

struct RaycastHit3D {
    uint32 entityId = 0;
    Vec3 point{};
    Vec3 normal{};
    float distance = 0;
};

enum class PhysicsQueryTargets : uint32 { All, Bodies, Characters };

struct OverlapShape3D {
    enum class Type : uint32 { Sphere, Box, Capsule };
    Type type = Type::Sphere;
    Vec3 dimensions;
    Vec3 rotation;

    static constexpr OverlapShape3D Sphere(double radius) {
        return {Type::Sphere, {radius, 0, 0}, {}};
    }

    static constexpr OverlapShape3D Box(Vec3 size, Vec3 rotation = {}) {
        return {Type::Box, size, rotation};
    }

    static constexpr OverlapShape3D Capsule(double radius, double halfHeight, Vec3 rotation = {}) {
        return {Type::Capsule, {radius, halfHeight, 0}, rotation};
    }

    LUX_API bool IsValid(Vec3 center) const;
};

struct Collision3DEvent {
    uint32 entityA = 0;
    uint32 entityB = 0;
    Vec3 normal;
    Vec3 point;
    bool isTrigger = false;
};

// Scene-independent Jolt world. Planar worlds constrain motion to XY and rotation to Z.
class LUX_API PhysicsWorld final {
public:
    static constexpr size_t MaxBodies = 16384;
    static constexpr double MinBodyExtent = 1e-6;
    static constexpr float MaxLinearVelocity = 200000.f;
    static constexpr size_t MaxTriangleMeshVertices = 65536;
    static constexpr size_t MaxTriangleMeshIndices = 393216;
    static bool ValidTriangleMesh(const TriangleMeshCollider3DData& mesh);
    explicit PhysicsWorld(bool planar = false);
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;
    bool PrepareTriangleMeshes(std::span<const PhysicsBodyDescription> bodies, uint32 workers = 1);
    size_t PreparedTriangleMeshCount() const;
    // Descriptors are a complete world snapshot. Missing/invalid bodies are removed;
    // valid descriptors still synchronize, and false reports any invalid input.
    bool Synchronize(std::span<const PhysicsBodyDescription> bodies);
    const std::string& GetLastError() const;
    void Remove(uint32 entity);
    void Step(double dt, Vec3 gravity);
    void ConfigureSimulation(uint32 workers, bool sleeping);
    bool MoveCharacter(uint32 entity, const CharacterController3DComponent& settings, Vec3 position,
                       Vec3 horizontalVelocity, double jumpSpeed, double dt, Vec3 gravity,
                       CharacterController3DState& state);
    void RemoveCharacter(uint32 entity);
    std::optional<PhysicsBodyState> GetState(uint32 entity) const;
    const std::vector<Collision3DEvent>& Contacts() const;
    const std::vector<Collision3DEvent>& BeganContacts() const;
    size_t BodyCount() const;
    bool Overlap3D(Vec3 center, const OverlapShape3D& shape, std::vector<uint32>& results,
                   uint32 ignoreEntity = 0, bool includeTriggers = false,
                   PhysicsQueryTargets targets = PhysicsQueryTargets::All) const;
    bool Raycast(Vec3 origin, Vec3 direction, float maxDistance, RaycastHit3D& hit,
                 uint32 ignoreEntity = 0, bool includeTriggers = false,
                 PhysicsQueryTargets targets = PhysicsQueryTargets::All) const;

private:
    friend class ScenePhysicsWorld;
    static const char* BodyValidationError(const PhysicsBodyDescription& body);
    static const char* CharacterValidationError(const CharacterController3DComponent& settings,
                                                Vec3 position);
    bool Synchronize(std::span<const PhysicsBodyDescription> bodies, double step);
    void Step(double dt, Vec3 gravity, bool keepKinematicTargetVelocity);
    void RestoreKinematicVelocities();
    bool PrepareCharacter(uint32 entity, const CharacterController3DComponent& settings,
                          Vec3 position, Vec3 horizontalVelocity, double jumpSpeed, double dt,
                          Vec3 gravity, bool preserveVerticalVelocity);
    CharacterController3DState
    AdvanceCharacter(uint32 entity, Vec3 horizontalVelocity, double jumpSpeed, double dt,
                     Vec3 gravity,
                     const std::function<Vec3(uint32, const Vec3&)>& supportMotionFilter);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace LuxEngine
