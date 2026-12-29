#pragma once

#include <LuxEngine/Core/Core.hpp>
#include <LuxEngine/Core/Math.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace LuxEngine {

struct ModelTransform {
    Vec3 position{};
    Vec3 rotation; // Euler XYZ, radians.
    Vec3 scale = {1.0f, 1.0f, 1.0f};
    Mat4 matrix;
};

struct ModelWeight {
    uint32 bone = 0;
    float weight = 0.0f;
};

struct ModelVertex {
    Vec3 position{};
    Vec3 normal{};
    Vec2 texCoords{};
    std::vector<ModelWeight> weights{};
};

struct ModelBone {
    std::string name{};
    uint32 node = 0;
    // Maps this submesh's node-local vertices into the bone's bind space.
    Mat4 inverseBind;
};

struct ModelNode {
    std::string name{};
    int32 parent = -1;
    ModelTransform localTransform;
    Mat4 worldTransform;
    std::vector<uint32> submeshes{};
    bool bone = false;
};

struct ModelSubmesh {
    std::string name{};
    uint32 node = 0;
    int32 material = -1;
    // Geometry transforms are baked in: vertices are in the owning node's local space.
    std::vector<ModelVertex> vertices{};
    std::vector<uint32> indices{};
    std::vector<ModelBone> bones{};
    Vec3 boundsMin{};
    Vec3 boundsMax{};
    bool hasTexCoords = false;
    bool skinned = false;
    bool morphTargets = false;
};

struct ModelTexture {
    std::string name{};
    std::string path{};
    std::string relativePath{};
    std::vector<uint8> embedded{};
};

enum class ModelAlphaMode { Opaque, Mask, Blend };

inline constexpr double MaxEmissiveRadiance = 65504;

struct ModelMaterial {
    std::string name{};
    Vec4 baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
    Vec3 emissive{};
    float metallic = 0.0f;
    float roughness = 1.0f;
    int32 baseColorTexture = -1;
    int32 normalTexture = -1;
    int32 metallicTexture = -1;
    int32 roughnessTexture = -1;
    int32 emissiveTexture = -1;
    int32 occlusionTexture = -1;
    bool doubleSided = false;
    ModelAlphaMode alphaMode = ModelAlphaMode::Opaque;
    float alphaCutoff = .5f;
    float normalScale = 1.f;
    float occlusionStrength = 1.f;
};

struct ModelAnimation {
    std::string name{};
    double start = 0.0;
    double duration = 0.0;
};

struct ModelPose {
    std::vector<ModelTransform> nodeLocalTransforms{};
    std::vector<Mat4> nodeWorldTransforms{};
    // Parallel to ModelAsset::submeshes. CPU-deformed vertices remain node-local.
    std::vector<std::vector<ModelVertex>> submeshes{};
    // Node-local morph coordinates before skinning, retained for stable skeleton-space mixing.
    std::vector<std::vector<Vec3>> deformationPositions{};
};

struct ModelSkinPalette {
    std::vector<Mat4> matrices;
    Vec3 minimum, maximum;
    size_t vertexCount = 0;
};

struct ModelSkinningPose {
    static constexpr size_t MaxFrameSamples = 256;
    std::vector<ModelTransform> nodeLocalTransforms;
    std::vector<Mat4> nodeWorldTransforms;
    std::vector<std::vector<Vec3>> positions, normals;
    std::vector<ModelSkinPalette> palettes;
    size_t bytes = 0;
};

struct ModelPoseOverride {
    uint32 node = 0;
    std::optional<Vec3> position, rotation, scale;
};

struct ModelPoseLayer {
    const ModelPose* pose = nullptr;
    double weight = 1;
    size_t layer = 0;
    bool additive = false;
    std::vector<std::string> mask{};
};

class LUX_API ModelAsset {
public:
    static bool IsGltfPath(const std::string& filepath);
    static Ref<ModelAsset> Load(const std::string& filepath, std::string& error);
    static Ref<ModelAsset> LoadFbx(const std::string& filepath, std::string& error);
    // Load a clip-only FBX as an animation source. A normal FBX model may also supply clips.
    static Ref<ModelAsset> LoadFbxAnimation(const std::string& filepath, std::string& error);
    static Ref<ModelAsset> ReloadFbx(const std::string& filepath, std::string& error,
                                     int32 requiredSubmesh = -1, bool requireUv = false);
    ~ModelAsset();

    // Seconds are clip-relative and clamped. clip == -1 evaluates the default/rest scene.
    // CPU evaluation includes node animation, skinning and morph targets; no GPU is required.
    bool Evaluate(double seconds, int32 clip, ModelPose& output, std::string& error) const;
    Ref<const ModelPose> EvaluateShared(double seconds, int32 clip, std::string& error) const;

    // Apply a skeletal stack from a separate FBX exported from the same rig. Bone paths must
    // match uniquely, including parents. External morph tracks and rig retargeting are unsupported.
    bool EvaluateAnimation(const ModelAsset& source, double seconds, int32 clip, ModelPose& output,
                           std::string& error) const;

    bool MixPoses(const std::vector<ModelPoseLayer>& layers, ModelPose& output, std::string& error,
                  const std::vector<ModelPoseOverride>& overrides = {}) const;

    std::string sourcePath{};
    std::vector<std::string> sourceDependencies{};
    double sourceUnitMeters = 1.0;
    double framesPerSecond = 30.0;
    std::vector<ModelNode> nodes{};
    std::vector<ModelSubmesh> submeshes{};
    std::vector<ModelMaterial> materials{};
    std::vector<ModelTexture> textures{};
    std::vector<ModelAnimation> animations{};
    std::vector<std::string> warnings{};

private:
    friend class Scene;
    friend class Renderer3D;
    static ModelSkinPalette ValidateSkin(const ModelSubmesh& part, const std::vector<Mat4>& worlds,
                                         const std::vector<ModelVertex>& source,
                                         const std::vector<Vec3>* positions);
    size_t FbxPoseBytes() const noexcept;
    size_t SkinJobBytes() const noexcept;
    size_t PendingSkinVertices(double time, int32 clip, bool includeNormals) const;
    Ref<ModelSkinningPose> ComputeSkinningPose(double time, int32 clip, bool includeNormals) const;
    Ref<const ModelSkinningPose> EvaluateSkinningPose(double seconds, int32 clip,
                                                      bool includeNormals, std::string& error,
                                                      Ref<ModelSkinningPose> prepared = {}) const;
    bool NodeMatchesMask(size_t node, const std::vector<std::string>& mask) const;
    static Ref<ModelAsset> ReadFbx(const std::string& filepath, std::string& error, bool reload,
                                   int32 requiredSubmesh, bool requireUv,
                                   bool allowAnimationOnly = false);
    static Ref<ModelAsset> ReadGltf(const std::string& filepath, std::string& error);
    struct Impl;
    ModelAsset();
    std::shared_ptr<Impl> impl_;
    bool staticGltf_ = false;
};

} // namespace LuxEngine
