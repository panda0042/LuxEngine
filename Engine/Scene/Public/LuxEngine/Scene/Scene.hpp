#pragma once
#include <LuxEngine/Animation/AnimationEngine.hpp>
#include <LuxEngine/Animation/Animator.hpp>
#include <LuxEngine/Core/Core.hpp>
#include <LuxEngine/ECS/ECS.hpp>
#include <LuxEngine/Physics/PhysicsWorld.hpp>
#include <LuxEngine/Renderer/Renderer3D/Render3DSettings.hpp>
#include <algorithm>
#include <iosfwd>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace LuxEngine {
template <class T> inline constexpr bool RuntimeOnlyComponent = false;

class Entity;
class ScenePhysicsWorld;
class SceneManager;
class ModelAsset;
struct PreparedRenderAssets;
struct ModelSkinningPose;
class PerspectiveCamera;
struct SceneRenderView;

enum class SceneSaveMode { Authored, RequireLoadable };

struct SceneSettings {
    Vec4 clearColor{.12f, .14f, .16f, 1};
    float exposure = 1;
    Render3DSettings render3D;
    Vec2 gravity{0, -9.81f};
    Vec3 gravity3D{0, -9.81f, 0};
    // Existing framework applications can continue setting PhysicsEngine's global gravity.
    bool overrideGravity = false;
    float fixedStep = 1.0f / 60.0f;
    uint32 physicsSubsteps = 1;
    uint32 physicsWorkers = 0;
    bool physicsSleeping = false;
    std::string renderLayer;
};

class LUX_API Scene {
public:
    Scene();
    ~Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) = delete;
    Scene& operator=(Scene&&) = delete;
    std::vector<Entity> GetEntities();
    bool Raycast3D(Vec3 origin, Vec3 direction, float maxDistance, RaycastHit3D& hit,
                   uint32 ignoreEntity = 0, bool includeTriggers = false,
                   PhysicsQueryTargets targets = PhysicsQueryTargets::All) const;
    bool Overlap3D(Vec3 center, const OverlapShape3D& shape, std::vector<uint32>& results,
                   uint32 ignoreEntity = 0, bool includeTriggers = false,
                   PhysicsQueryTargets targets = PhysicsQueryTargets::All) const;
    bool GetVelocity3D(uint32 entity, Vec3& velocity) const;
    bool SetVelocity3D(uint32 entity, Vec3 velocity);
    bool AddImpulse3D(uint32 entity, Vec3 impulse);
    bool IsGrounded3D(uint32 entity) const;
    bool SetCharacterMotion3D(uint32 entity, Vec3 horizontalVelocity, double jumpSpeed = 0);
    bool GetCharacterState3D(uint32 entity, CharacterController3DState& state) const;
    const std::string& GetLastPhysicsError2D() const;
    const std::string& GetLastPhysicsError3D() const;
    std::vector<Entity> GetEntitiesInHierarchyOrder();
    // Stable ascending Z order within each 2D pass: tilemaps, then sprites.
    std::vector<Entity> GetEntitiesIn2DLayerOrder();
    Entity CreateEntity(const std::string& name = "Entity");
    void DestroyEntity(Entity entity);
    void DestroyEntities(const std::vector<uint32>& roots);
    using ChildIndex = std::unordered_map<uint32, std::vector<uint32>>;
    ChildIndex BuildChildIndex() const;

    class LUX_API WorldMatrices {
    public:
        explicit WorldMatrices(const Scene& scene);
        Mat4 World(uint32 id);
        TransformComponent Transform(uint32 id, const Mat4& world) const;

    private:
        const Scene& scene_;
        std::vector<uint32> chain_;
        std::unordered_map<uint32, Mat4> parents_;
    };

    struct MeshPass {
        struct Asset {
            Ref<ModelAsset> model;
            std::string error;
        };

        std::unordered_map<std::string, Asset> models;
    };

    Material3D ResolveMaterial(uint32 id) const;
    std::vector<PointLight> ResolvePointLights(Vec3 observer) const;
    // 3D settings with asset paths resolved, exposure and the point lights chosen for the camera.
    SceneRenderView MakeRenderView(const PerspectiveCamera& camera) const;
    void SubmitMesh(MeshPass& pass, uint32 id, const Mat4& world, const Material3D& material) const;
    bool SetParent(uint32 child, uint32 parent = 0, bool keepWorld = true);
    uint32 GetParent(uint32 child) const;
    std::vector<uint32> GetChildren(uint32 parent) const;
    Mat4 GetWorldMatrix(uint32 id) const;
    uint64 GetRenderInstanceId(uint32 id) const;
    TransformComponent GetWorldTransform(uint32 id) const;
    bool SetWorldTransform(uint32 id, const TransformComponent& value);
    bool ValidateHierarchy() const;
    std::unordered_map<uint32, uint32> ImportEntities(const Scene& source,
                                                      const std::vector<uint32>& roots = {},
                                                      uint32 parent = 0, bool preserveIds = false);
    // Replace built-in authored data while preserving the destination's hierarchy/provenance.
    bool CopyEntityComponents(const Scene& source, uint32 sourceId, uint32 targetId);
    // Commit validated authored data while retaining unchanged native physics bodies/runtime.
    // Both scenes' previously obtained entity handles are invalidated; the target origin stays.
    bool ApplyState(Scene& prepared);

    const SceneSettings& GetSettings() const noexcept;

    bool SetSettings(const SceneSettings& settings);

    const std::string& GetSourcePath() const noexcept;

    void SetSourcePath(std::string path);

    void OnUpdate(double dt);
    bool PrepareAnimationAssets(std::string& error);
    void UpdateAnimations(double dt, bool emitEvents = true);
    void ApplyAnimationFrame(uint32 owner, const AnimationFrame& frame, double dt,
                             bool rootMotion = false);
    void OnRender();
    void OnRender3D();
    void OnRender3D(MeshPass& pass);
    std::string ResolveAssetPath(const std::string& path) const;

    // BeginContact events from the most recent 2D physics step, including sensors.
    const std::vector<Collision2DEvent>& GetCollisionEvents2D() const;
    const std::vector<Collision3DEvent>& GetCollisionEvents3D() const;
    static std::string GetLastSaveError();
    const std::string& GetLastSerializationError() const noexcept;

    bool Serialize(const std::string& filepath);
    bool Serialize(const std::string& filepath, std::string* writtenData);
    bool Serialize(const std::string& filepath, std::string* writtenData, SceneSaveMode mode);
    bool Deserialize(const std::string& filepath);
    bool SerializeToString(std::string& out);
    bool DeserializeFromString(const std::string& data);

    uint32 GetEntityCount() const;

    bool IsAlive(uint32 id) const;
    uint32 ResolveScriptEntityReference(const ScriptEntityReference& reference) const;

    std::weak_ptr<int> Lifetime() const;

    template <class T, class... Args> T& AddComponent(uint32 id, Args&&... args);

    template <class T> T& GetComponent(uint32 id);

    template <class T> const T& GetComponent(uint32 id) const;

    template <class T> T* TryGetComponent(uint32 id);

    template <class T> const T* TryGetComponent(uint32 id) const;

    template <class T> bool HasComponent(uint32 id) const;

    // Query a component pool directly without allocating/sorting every entity in the scene.
    template <class T> std::vector<uint32> GetComponentEntityIds() const;
    template <class T, class F> void ForEachComponent(F&& visit) const;

    template <class T> void RemoveComponent(uint32 id);

private:
    friend class Entity;
    friend class PrefabLibrary;
    friend class SceneManager;
    friend class ScriptRuntime;
    class AnimationBindings;
    using RootMotionDeltas = std::unordered_map<uint32, Vec3>;

    struct FrameModel {
        Ref<ModelAsset> asset;
        std::vector<Ref<const ModelPose>> poses;
        std::vector<Ref<const ModelSkinningPose>> skinningPoses;
    };

    using FrameModels = std::unordered_map<std::string, FrameModel>;
    void UpdateAnimations(double dt, bool emitEvents, RootMotionDeltas* physicsMotion,
                          FrameModels& models);
    void UpdateModelAnimations(double dt, FrameModels& models);
    void RetainModels(FrameModels& models);
    void PrepareRenderAssets();
    void ApplyAnimationTracks(uint32 owner, const AnimationFrame& frame, bool rootMotion,
                              AnimationBindings& bindings);
    bool ApplyAnimationFrame(uint32 owner, const AnimationFrame& frame, double dt, bool rootMotion,
                             AnimationBindings& bindings, RootMotionDeltas* physicsMotion);
    void ResetPhysicsTiming();
    bool SetWorldTransform(uint32 id, const TransformComponent& value, bool planar);

    struct PoolBase {
        LUX_API virtual ~PoolBase();
        virtual void Erase(uint32 id) = 0;
        virtual bool Empty() const = 0;
        virtual bool RuntimeOnly() const = 0;
        virtual bool Contains(uint32 id) const = 0;
    };

    template <class T> struct Pool final : PoolBase {
        std::unordered_map<uint32, T> values;

        void Erase(uint32 id) override;

        bool Empty() const override;
        bool RuntimeOnly() const override;

        bool Contains(uint32 id) const override;
    };

    template <class T> Pool<T>& GetPool();

    void RequireAlive(uint32 id) const;
    void BeginImportedGeneration();
    bool ApplyState(Scene& prepared, bool preserveScriptRuntime);
    bool CopyEntityComponents(const Scene& source, uint32 sourceId, uint32 targetId,
                              bool preservePlayback);
    static uint64 NewReferenceIdentity();
    bool SetReferenceIdentity(uint32 id, uint64 identity);
    void EraseReferenceIdentity(uint32 id);
    void RefreshScriptReferenceIds();
    std::unordered_map<uint32, uint32> ImportEntitiesInternal(const Scene& source,
                                                              const std::vector<uint32>& roots,
                                                              uint32 parent, bool preserveIds,
                                                              bool restoreLocal);

    bool DeserializeWithSource(const std::string& data, const std::string& source,
                               const std::string& assetRoot);
    bool DeserializeStream(std::istream& in, const std::string& source,
                           const std::string& assetRoot);
    bool DeserializeJson(const std::string& data);
    bool ValidateForSerialization();
    static const std::unordered_set<std::type_index>& SceneComponentTypes();
    void AdoptLoadedScene(Scene& parsed);
    void StageRegion(Scene& staged, const std::vector<uint32>& roots,
                     std::unordered_set<uint32>& anchors) const;

    struct RegionReferences {
        std::unordered_map<uint32, uint64> identities;
        std::unordered_map<uint64, uint32> entitiesByIdentity;
        std::vector<std::pair<ScriptEntityReference*, ScriptEntityReference>> fields;
    };

    RegionReferences PrepareRegionReferences(Scene& staged,
                                             const std::unordered_set<uint32>& affected);
    bool CommitRegion(Scene& staged, const std::unordered_set<uint32>& anchors,
                      const std::unordered_set<uint32>& affected, RegionReferences& references);
    void DestroySubtrees(const std::vector<uint32>& roots);
    std::unique_ptr<Scene> CloneRuntimeState();
    void RepairReferenceLinks();
    friend class ScenePhysicsWorld;
    enum class PhysicsCollider {
        None,
        PlanarBox,
        SpatialBox,
        Capsule,
        TriangleMesh,
        Character,
        ConflictingSpatial,
        ConflictingCharacter
    };
    PhysicsCollider GetPhysicsCollider(uint32 id) const;
    bool CanKeepPhysicsBody(const Scene& replacement, uint32 id) const;
    void RemovePhysicsBody(uint32 id);

    struct CharacterMotion {
        Vec3 horizontalVelocity{};
        double jumpSpeed = 0;
        std::optional<CharacterController3DState> state;
        std::optional<Vec3> lastLocalPosition;
        uint32 lastParent = 0;
    };

    uint32 nextEntityId_ = 1;
    uint32 renderInstanceScope_;

    struct Generation {
        std::shared_ptr<int> observer = std::make_shared<int>(0);
    };

    std::shared_ptr<Generation> lifetime_ = std::make_shared<Generation>();
    std::shared_ptr<uint64> scriptLifetime_ = std::make_shared<uint64>(0);
    std::unordered_set<uint32> entities_;
    std::unordered_map<uint32, uint64> referenceIdentities_;
    std::unordered_map<uint64, uint32> entitiesByReferenceIdentity_;
    std::unordered_map<std::type_index, std::unique_ptr<PoolBase>> pools_;
    std::unique_ptr<ScenePhysicsWorld> physics2D_;
    std::unique_ptr<ScenePhysicsWorld> physics3D_;
    std::unordered_map<uint32, CharacterMotion> characterMotions_;
    std::vector<Collision3DEvent> collisionEvents3D_;
    std::vector<Collision2DEvent> collisionEvents2D_;
    std::string serializationError_;
    FrameModels modelAssets_;
    std::unordered_map<uint32, Ref<PreparedRenderAssets>> preparedAssets_;
    SceneSettings settings_;
    std::string sourcePath_;
    double physicsAccumulator_ = 0;
    RootMotionDeltas pendingPhysicsMotion_;
};
} // namespace LuxEngine

#include <LuxEngine/Scene/Scene.inl>
